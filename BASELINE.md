# Methodology, Fairness Rules & Numeric Contracts

Language benchmarks are notoriously easy to rig by accident. A cold JIT warmup, a slightly different heap, a missing bounds check, or a silent floating-point tie-break difference can easily swing numbers by 2× and turn a benchmark into noise.

This document defines the exact ground rules—deterministic inputs, numeric edge-case contracts, peer parity rules, and statistical gates—that keep `blood-algos` reproducible and auditable across languages and CPUs.

---

## 1. Five Guardrails That Keep the Numbers Honest

1. **Same algorithms across every language.**
   Whenever we found a better data structure or layout in Blood (32-bit Hilbert packing, SoA box columns, O(1) single-pass best-child kNN + `d2 == 0.0` early leaf exit, 4-ary branchless heap, 1-pass `RadixHeap`, 256-bucket MSB Filter-Kruskal, addressable `RadixHeap64` Dijkstra), we back-ported the identical algorithm into the C and Rust peers.

2. **Interleaved per-round execution (51 rounds).**
   Every suite alternates engines inside each round rather than running all of Blood back-to-back and then all of C. That cancels out gradual thermal drift and background OS jitter. The `flatbush@4.9.0` peer stays hot inside a persistent `--server` Bun process after 5 warmup passes so it never pays cold-JIT startup during timed rounds.

3. **Strict statistical ties.**
   Every row records median, a 2,000-resample bootstrap 95% confidence interval (`[ci95_lo..ci95_hi]`, fixed seed `0x51a72026`), `p95`, and `p99`. If two engines' 95% confidence intervals overlap, we label the result a **tie**—never a win or a loss.

4. **Full-slice 64-bit FNV-1a checksum parity.**
   Hashing just a count or a first element hides subtle bugs. Every benchmark hashes its **entire output array** (all sorted leaf indices, all kNN IDs, all distance/path slices, the full canonical 200K Union-Find partition, all ~50K MST edges, all 2K Louvain communities, and full Delaunay `triangles` + `hull`). Every peer must match `EXACT` on all 51 rounds, and all 30 workloads match bit-for-bit across ARM64 and x86_64.

5. **Host-drift canary gate.**
   Every benchmark session runs a fixed, unchanged canary workload immediately before and after the timed suite. If host performance drifted by more than `5%` (`|canary_drift_pct| > 5%`), `canary_ok` flips to `false`. All 6 canonical Apple M2 Max receipts pass `canary_ok: true`; the 3 cross-CPU receipts that tripped thermal or governor drift are kept intact and explicitly flagged in [CROSS_CPU_BENCHMARKS.md](CROSS_CPU_BENCHMARKS.md).

---

## 2. Primary Environment & Peer Flags

- **Primary Blood toolchain:** `blood 0.0.25` (`store vintage #e480e909`), built with `blood build --release --lto thin`. Also verified zero-touch against `blood 0.0.20` (`#9858feae`, `store vintage #c0ae8ad1`) in CI.
- **Primary host:** Apple M2 Max (`arm64-apple-darwin27.3.0`, 12 cores, 32 GiB RAM, 128 B cache lines, 16 MiB L2). See [CROSS_CPU_BENCHMARKS.md](CROSS_CPU_BENCHMARKS.md) for all 6 tested CPUs and exact per-host compiler versions.
- **Standalone native peers (primary host):**
  - **C:** `Apple clang 21.0.0` (`-O3 -mcpu=native -flto=thin` on arm64; `-march=native` on x86_64), `restrict` pointers where unaliased, `clock_gettime_nsec_np(CLOCK_UPTIME_RAW)` on macOS and `CLOCK_MONOTONIC` on Linux.
  - **Rust:** `rustc 1.88.0` (`-O -C opt-level=3 -C target-cpu=native -C lto=thin -C codegen-units=1 -C panic=abort`) with hoisted slice bounds across hot kernels. Reported both **unchecked** (primary peer) and with **`-C overflow-checks=yes`** (`rust-chk`, secondary peer).
  - **JavaScript / TypeScript:** `Bun 1.4.6` + `flatbush@4.9.0` (pinned in `bench/ts/package.json`).

---

## 3. Fairness Disclosures (Where Peers Differ Slightly)

Rather than hiding subtle asymmetries in footnotes, we list every known difference upfront:

- **`@overflow(wrap)` vs. Rust overflow checks:** Blood checks integer overflow by default, but our hot inner loops explicitly annotate `@overflow(wrap)` on validated index and bit arithmetic. That is why **unchecked `rustc -O -C panic=abort`** is our primary Rust peer, while `rust-chk` is shown secondarily for reference. All 52 tests still pass under `--ubsan`, `--asan`, `--guard`, `BLOOD_RT_SCRUB=1`, and `--tsan` on `spatial_par`.
- **Extra runtime validation inside Blood graph calls:** `blood_algos.graph.DijkstraRunner.run_into` and `blood_algos.graph.tarjan_scc_csr` validate CSR offset monotonicity (and per-edge finiteness, non-negative weights, and path-sum overflow in Dijkstra) *inside* the timed library call. The C and Rust benchmark harnesses trust benchmark inputs and skip those guards.
- **Buffer allocation & cleanup timing:** For allocating algorithms (`kruskal`, `tarjan-scc`, `louvain`, `delaunay`), internal scratch buffers are allocated and freed *inside* the timed call across all three languages, while returned output buffers are freed/dropped after stopping the timer.
- **Delaunay exact-predicate fallback:** On rare near-degenerate triangles where fast floating-point filters are inconclusive, Blood falls back to `std.bigint.BigInt`, whereas the C and Rust peers use Shewchuk floating-point expansion arithmetic.
- **Parallel R-Tree peer:** `bench/run_par_paired.ts` benchmarks multi-threaded Blood (`spatial_par`, `std.tasks`, verified under `--tsan`) against single-threaded Blood and single-threaded C (`no OpenMP/pthreads C peer built`). It measures self-scaling (`2.43×–3.40×`), not a multi-threaded C/Rust comparison.

---

## 4. Deterministic Workload Generators

All four languages run the exact same deterministic PRNG (`xoshiro128**` seeded via SplitMix32 in `core/prng.blood`, `bench/c/*`, `bench/rust/*`, and `bench/ts/bench_common.ts`):

| Suite | Workloads & Sizes |
|---|---|
| **Spatial R-Tree** | `FlatRTree` (`nodeSize = 16`, 32-bit Skilling Hilbert), `dataSeed = 0x71c9208d`, `querySeed = 0x423af5d1`. `uniform`, `clustered`, `line`, and `grid` distributions (`N = 1,000,000` for build & kNN; `N = 100,000` for box search; `2,048` queries/batch). |
| **Search & Graph** | `256×256` maze A* (`RadixHeap` & 4-ary heap), `r = 128` hex disc (`49,537` cells, BFS & weighted Dijkstra), `200K`-node / `500K`-op Union-Find, `50K`-node / `250K`-edge CSR Tarjan SCC, `RadixHeap64` Dijkstra, and MSB Filter-Kruskal. |
| **Grids, JPS+, SWAR, Louvain & Delaunay** | `256×256` Felzenszwalb–Huttenlocher squared EDT, `256×256` JPS+ open & maze (`1,000×` batched queries/sample), `64×64` 4-way SWAR Goal Bounding bake, `2,000`-node / `~25K`-edge Louvain clustering, and `50,000`-point Delaunay triangulation. |

---

## 5. Safety & Extreme-Precision Contracts

1. **Zero `std.Unsafe` & strict capabilities.**
   All 7 pure algorithm and verification packages (`blood_algos.{core,grids,spatial,search,graph,geo}`, `verify_suite`) and the C ABI bridge (`blood_algos.ffi`) declare `caps: []` with zero `std.Unsafe`. Multi-threaded work-stealing is isolated in `blood_algos.spatial_par` (`caps: [.Scheduler]`, still zero `std.Unsafe`).

2. **Per-component IEEE-754 finiteness.**
   Coordinates `(minX, minY, maxX, maxY)` and query points `(x, y)` are checked individually via `std.f64.is_finite()`, never summed beforehand. Extreme ranges like `(-1e308, 0, 1e308, 1e308)` build and query without overflow, and reversed boxes (`x0 > x1 || y0 > y1`) fail cleanly with `InvalidBox`.

3. **Exact kNN ranking at subnormal and extreme scales.**
   Normal squared-distance math (`dx * dx + dy * dy`) underflows to `0.0` below `~1e-162` and overflows above `~1e154`. Both `FlatRTree.neighbors_into` and `query_knn_soa_batch` solve this with zero fast-path overhead:
   - `max_dist == 0.0` dispatches straight to exact box containment (`search_into`), avoiding underflow even at `1e-310`.
   - Subnormal (`< MIN_NORMAL_F64`), extreme (`> 1e307`), or underflowing distances escalate to `@cold knn_exact_slices`, which ranks distances across three exact 53-bit bands (`2^512`-upscaled `[0, 2^-512)`, unscaled `[2^-512, f64::MAX]`, and quarter-scaled `(f64::MAX, 2√2·f64::MAX]`).
   - An independent arbitrary-precision `std.bigint.BigInt` (`2^-1074`) oracle in `spatial/oracle.blood` verifies kNN exactness under fuzzing.

4. **Exact geometric predicates & cancellation-safe EDT.**
   `geo/delaunay.blood` pairs fast Shewchuk error filters with exact `BigInt` fallbacks for `orient2d` and `in_circle2d`, handling collinear, cocircular, UTM `1e7`-offset, and `1e-200` subnormal point clouds. `grids/grid_edt.blood` preserves exact 1-ULP parabolic lower-envelope intersections near `2^53`.

5. **Zero steady-state heap allocation gates.**
   Eleven compiler-enforced `@budget(max_heap_allocs: 0, max_buffer_copies: 0)` test helpers prove that warmed query paths across `spatial`, `search`, `graph`, and `grids` allocate zero heap memory and trigger zero copy-on-write buffer clones.
