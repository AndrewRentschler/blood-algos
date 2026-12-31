# blood-algos

**Can a brand-new, 100% safe systems language keep up with hand-tuned C and Rust on real algorithms—without a single `Unsafe` escape hatch?**

`blood-algos` is an open, reproducible answer to that question for [**Blood**](https://github.com/anomalyco/blood), the self-hosting, memory-safe systems language from Anomaly.

Instead of running synthetic microbenchmarks like Fibonacci or n-body loops, we built **14 classical spatial, graph, pathfinding, grid, and computational-geometry algorithms** from scratch in safe Blood, verified them with formal state-space proofs, differential fuzzing, and mutation testing, and then systematically hillclimbed them against **matched C, Rust, and TypeScript (`flatbush`) implementations** across **6 CPUs spanning ARM64 and x86_64**.

Every win, tie, loss, reverted experiment, and raw JSON receipt is checked into this repository.

---

## What We Built and Why

Blood makes a bold bet: memory safety without garbage collection and without Rust-style lifetime annotations, paired with compile-time capability sandboxing (`caps: []` means a package literally cannot touch the filesystem, network, clock, or FFI) and a built-in zero-SMT bounds prover (`blood profile --prove`).

Those ideas sound great on paper. We wanted to know what happens when you put them under real algorithmic pressure:

- **Zero escape hatches.** Every pure algorithm package and our C ABI bridge declares `caps: []` and contains **zero** `std.Unsafe`. Even our opt-in multi-threaded R-Tree builder (`spatial_par`) stays 100% safe behind a single declared `caps: [.Scheduler]` capability.
- **No strawman peers.** Whenever we discovered a faster algorithm or memory layout in Blood—like 32-bit Hilbert packing, Structure-of-Arrays (SoA) R-Tree columns, a 4-ary branchless heap, 256-bucket Filter-Kruskal, or an addressable 65-bucket `RadixHeap64` for float Dijkstra—we **back-ported the exact same algorithm** into the C and Rust peers. The ratios measure compiler and runtime codegen, not algorithmic mismatches.
- **Prove first, then optimize.** Every workload hashes its entire output slice with 64-bit FNV-1a and must match bit-for-bit across Blood, C, Rust, TypeScript, ARM64, and x86_64.

```mermaid
flowchart LR
    Pure["7 Pure Packages (caps: [], 0 Unsafe)"]
    Par["Parallel R-Tree (caps: [.Scheduler])"]
    FFI["C ABI Bridge (--emit cdylib, _setjmp firewall)"]
    Verify["Verification (52 tests x 4 sanitizers + TSan, 3 Specs, 3,400 fuzz, 15 mutants)"]
    Bench["Benchmarks (51 interleaved rounds vs C/Rust/flatbush on 6 CPUs)"]

    Pure --> Par
    Pure --> FFI
    Pure --> Verify
    Par --> Verify
    FFI --> Verify
    Pure --> Bench
    Par --> Bench
    FFI --> Bench
```

---

## Five Things That Surprised Us

1. **Safe Blood regularly matches or beats Rust—and beats `clang -O3` on multiple real kernels.**
   On Apple M2 Max (`blood 0.0.25`), safe Blood beats `clang -O3` and unchecked `rustc -O` on `astar-radix` (`1.08×` C, `1.09×` Rust), beats `clang -O3` (`1.05×`) and ties Rust on `search-into-uniform-100K`, beats Rust and ties C on `union-find` (`1.08×` Rust, `0.97×` C tie), and beats Rust on `astar-heap` (`1.03×`). Across all four Linux `x86_64` CPUs, Blood also beats `clang 18` and Rust on `tarjan-scc`, `kruskal`, and 1M-box R-Tree builds (with an important allocator/LLVM-version caveat documented in [CROSS_CPU_BENCHMARKS.md](CROSS_CPU_BENCHMARKS.md)).

2. **How you write Blood matters—a lot—and the profiler tells you why.**
   Early builds trailed C and Rust heavily until we read `blood profile --prove`, `--static`, and `--asm`. Four idioms changed everything: hoisting sibling slice lengths before multi-array loops (`DijkstraRunner` dropped from `4.6 KiB / 31 traps` to `1.8 KiB / 0 traps`), hoisting a single `view_of_mut()` in `UnionFind.union` (eliminating **2 million redundant copy-on-write checks**), replacing per-query heap scratch buffers with **inline stack arrays (`[u64; 256]`)** (`FlatRTree.search_into` dropped to `frame=0B, 0 spills` and flipped ahead of `clang -O3`), and splitting multi-array BFS loops into dedicated `@inline(never)` kernels (`GoalBoundsSWAR` dropped from **`60` spills to `0`** and jumped from `0.59×` C to **`0.79×` C / `1.00×` checked Rust**).

3. **LTO and PGO behave completely oppositely on ARM64 vs. x86_64.**
   Running the same `blood 0.0.25` compiler across 6 CPUs exposed a clean split: Apple Silicon (`M2 Max`, `M3 Max`) gets **`+15%–25%`** on 1M R-Tree builds from `--lto full` alone (while `--lto off` even ties `--lto thin` on `build-uniform-1M` and `hex-bfs`), whereas **all four Intel `x86_64` CPUs** get **`0%`** from `--lto full` and **`+16%–22%`** from 2-stage `--pgo`.

4. **Small binaries and effortless native-to-JS FFI without crashes.**
   `blood build --emit cdylib` compiles our safe `FlatRTree` into a `229 KiB` `.dylib` (`214 KiB` `.so`) with an auto-generated C header and a `_setjmp` trap firewall—so assertion failures or null slices return an error code (`code=9`) instead of crashing Bun. From TypeScript via `bun:ffi`, Blood beats in-process `flatbush@4.9.0` by **`1.48×–1.84×`** across all 6 CPUs. On Linux `x86_64`, standalone Blood executables (`402 KiB`) are **`5.4×` smaller** than the equivalent Rust binaries (`2.18 MiB`) while emitting `1,189` native AVX2/FMA instructions automatically.

5. **Where Blood still loses is clear and reproducible.**
   Tight integer grid loops (`hex-bfs` at `0.60×` C on M2 Max, `0.56×–0.66×` C cross-CPU), explicit SIMD (`std.simd.f64x2` hurt `p99` by `+21%` and `std.simd.f64x4` `.bitmask()` regressed NEON by `-19%` to `-26%`—both reverted), and `BigInt`-backed exact Delaunay fallbacks (`0.85×` C / `0.89×` Rust on M2 Max) remain honest gaps. We keep every loss and every reverted experiment on the record.

---

## At-a-Glance Scoreboard (Apple M2 Max, `blood 0.0.25`)

![Safe Blood 0.0.25 vs. Matched C and Rust on Apple M2 Max](assets/speed.svg)

Every measurement uses **51 interleaved rounds**, 2,000-resample bootstrap 95% confidence intervals, full-slice FNV-1a checksum parity (`EXACT`), and a host-drift canary gate (`|drift| <= 5%`, `6/6` green on M2 Max). Overlapping 95% CIs are marked **tie**.

> [!NOTE]
> **Fairness note:** Blood hot loops use explicit `@overflow(wrap)` on validated index arithmetic, so **unchecked `rustc -O -C panic=abort`** is our primary Rust peer (`rust-chk` with `-C overflow-checks=yes` is reported alongside it in [LEDGER.md](LEDGER.md)).

| Workload | Blood `0.0.25` | vs. `clang -O3` | vs. `rustc -O` | Outcome (M2 Max) |
|---|---:|---:|---:|---|
| `astar-radix` (`256×256` maze, `alloc=0`) | **0.42 ms** | **1.08×** | **1.09×** | Beats both C & Rust |
| `search-into-uniform-100K` (`FlatRTree`, `alloc=0`) | **2.15 ms** | **1.05×** | 1.02× *(tie)* | Beats C, ties Rust |
| `union-find` (`200K` nodes, `500K` ops, `alloc=0`) | **3.50 ms** | 0.97× *(tie)* | **1.08×** | Beats Rust, ties C |
| `astar-heap` (`256×256` maze, 4-ary heap, `alloc=0`) | **1.18 ms** | 0.94× | **1.03×** | Beats Rust |
| `grid-edt` (`256×256` exact squared EDT) | **1.00 ms** | 0.95× | 1.01× *(tie)* | Ties Rust, beats Rust-chk `1.03×` |
| `kruskal` (`50K V, 250K E`, Filter-Kruskal) | **2.72 ms** | 0.81× | 1.02× *(tie)* | Ties Rust, beats Rust-chk `1.06×` *(beats C on Linux x86_64)* |
| `build-uniform-1M` (`FlatRTree`, 1T `--lto thin`) | 24.98 ms | 0.74× | 0.98× | **1.37×** `flatbush` *(20.27 ms w/ `--lto full`)* |
| `build-uniform-1M` (`spatial_par`, MT `std.tasks`) | **9.85 ms** | — | — | **2.43×** seq Blood · **1.85×** 1T C (`7.52 ms` on M3 Max) |
| `knn-into-uniform-1M-k100` (`FlatRTree`, 2,048 queries) | 14.03 ms | 0.92× | 0.97× | Close loss (**1.39×** `flatbush` alloc-matched) |
| `knn-into-line-1M-k100` (`FlatRTree`, 2,048 queries) | 33.02 ms | 0.92× | 0.96× *(tie)* | Ties Rust (**1.58×** `flatbush` alloc-matched) |
| `dijkstra` (`50K V, 250K E`, `RadixHeap64`) | 3.99 ms | 0.90× | 0.92× | Close loss *(includes CSR + negative-weight checks; 3.57 ms w/ `--lto full`)* |
| `tarjan-scc` (`50K V, 250K E`) | 2.05 ms | 0.84× | 0.92× | Loss on macOS *(beats C `1.09×–1.15×` on Linux x86_64)* |
| `delaunay` (`50K` pts, exact `BigInt` fallback) | 12.24 ms | 0.85× | 0.89× | Loss *(ties Rust-chk `1.00×`)* |
| `goal-bounds-bake64` (`64×64` SWAR bake) | **40.21 ms** | 0.79× | 0.97× | Zero-spill split cut `53.61 → 40.21 ms`; ties Rust-chk `1.00×` |
| `hex-bfs` (`r=128`, 49.5K cells) | 0.25 ms | 0.60× | 0.82× | Honest loss (tight integer grid loop) |
| `bun:ffi` batched `knn2048-line-1M-k100` | **35.55 ms** | — | — | **1.48×** vs. in-process `flatbush@4.9.0` (`35.1 ns/call`) |

*Full 30-workload tables with 95% CIs and p99 tails live in [LEDGER.md](LEDGER.md); all 6 CPUs (M2 Max, M3 Max, i9-12900H, i9-12950HX, i5-7500, 2× Xeon E5-2697 v4) live in [CROSS_CPU_BENCHMARKS.md](CROSS_CPU_BENCHMARKS.md).*

---

## How We Verify Correctness

Fast code with subtle bugs is worthless. Every commit must pass `./scripts/verify_all.sh` zero-touch on **both `blood 0.0.20` and `blood 0.0.25`** in CI:

- **Five runtime sanitizers:** All **52 tests** pass under memory scrubbing (`BLOOD_RT_SCRUB=1 BLOOD_RT_NOCACHE=1`), guard pages (`--guard`), AddressSanitizer/LeakSanitizer (`--asan`), and UndefinedBehaviorSanitizer (`--ubsan`), plus **ThreadSanitizer (`--tsan`) on `spatial_par`**, with **0 lint findings** across all 13 packages.
- **Exhaustive state-space proofs (`verify.Spec.conform`):** Proves every reachable state and illegal-operation refusal for our 4-ary `NumericMinHeap`, Bell-4 `UnionFind`, and monotone `RadixHeap`.
- **3,400 differential fuzz trials (`verify.compare`):** Compares optimized kernels against slow, obviously-correct oracles—including an arbitrary-precision `BigInt` (`2^-1074`) kNN oracle and an exact-`BigInt` Delaunay empty-circle verifier.
- **15 real mutation gates (`verify.breaks`):** Injects real bugs into internal branches across all 5 algorithm domains to verify our test suite actually catches regressions.
- **11 compiler-enforced `@budget(max_heap_allocs: 0, max_buffer_copies: 0)` tests:** Proves zero steady-state allocations and zero COW buffer copies in hot query paths.
- **30/30 bit-exact cross-ISA determinism:** Every output checksum matches bit-for-bit across ARM64 (Apple Silicon) and x86_64 (Intel Broadwell, Kaby Lake, and Alder Lake).

---

## Workspace Layout

<!-- workspace packages and capabilities matching workspace.blood and */package.blood -->

| Package (`--path`) | Package Name (`version: "0.1.0"`) | Capabilities | What Lives Here |
|---|---|---|---|
| [`core/`](core/) | `blood_algos.core` | `caps: []` | Deterministic `Prng` (`xoshiro128**`), 64-bit FNV-1a, 32-bit Skilling Hilbert & Morton encoding, LSD radix permutations (`u16`/`u32`/`f64`), 4-ary branchless `NumericMinHeap` |
| [`grids/`](grids/) | `blood_algos.grids` | `caps: []` | Exact Felzenszwalb–Huttenlocher `O(W·H)` 2D Euclidean Distance Transform, obstacle inflation, 4/8-way connected regions |
| [`spatial/`](spatial/) | `blood_algos.spatial` | `caps: []` | SoA `FlatRTree` (dual-heap kNN, subnormal/extreme IEEE-754 exact fallback, zero-copy slice queries), `BigInt` kNN oracle, 6 mutation gates |
| [`spatial_par/`](spatial_par/) | `blood_algos.spatial_par` | `caps: [.Scheduler]` | Opt-in 4-stage parallel `FlatRTree` builder using `std.tasks` (`97.4%` loop-proved pure stages) |
| [`search/`](search/) | `blood_algos.search` | `caps: []` | 1-pass `RadixHeap`, zero-alloc `GridAStar`, `HexFlowField` (BFS + weighted Dijkstra), Rabin `JpsPlusPathfinder`, SWAR goal-bounding bakers |
| [`graph/`](graph/) | `blood_algos.graph` | `caps: []` | `UnionFind`, iterative CSR `tarjan_scc_csr`, addressable `RadixHeap64` `DijkstraRunner`, 256-bucket Filter-Kruskal, Kahn topological sort, multi-level `louvain_communities` |
| [`geo/`](geo/) | `blood_algos.geo` | `caps: []` | Adaptive Shewchuk + `BigInt` `orient2d` / `in_circle2d`, sweephull `delaunay_triangulate`, Voronoi circumcenters, exact mesh verifier |
| [`ffi_spike/`](ffi_spike/) | `blood_algos.ffi` | `caps: []` | `--emit cdylib` C ABI bridge (`blood_algos_ffi.h`), zero-copy SoA exports, trap-firewall + `bun:ffi` harness |
| [`verify_suite/`](verify_suite/) | `verify_suite` | `caps: []` | Cross-package `verify.compare` differential fuzz suites (`pkg/verify` pinned in `package.lock`) |
| `bench_*` & [`bench/`](bench/) | `bench_*` | `[.Env, .Stdio, .Clock]` *(+ `.Scheduler` for `bench_rtree_par`)* | 4 Blood harnesses (`bench_rtree`, `bench_rtree_par`, `bench_algos`, `bench_wave4`), standalone matched C/Rust/`flatbush` peers, 6 interleaved runners, and all 38 JSON receipts |

---

## Use in Your Own Project

Every library package is namespaced under `blood_algos.*` (avoiding Blood's reserved `core` root and official `pkg/graph` collision) so external Blood projects can fetch only the domains they need directly from GitHub tags—sibling dependencies (`blood_algos.core`, `blood_algos.spatial`) follow automatically inside `package.lock`:

```sh
# Add any pure caps: [] package from a tagged release
blood pkg add github:AndrewRentschler/blood-algos@v0.1.0 --name blood_algos.spatial --path spatial
blood pkg add github:AndrewRentschler/blood-algos@v0.1.0 --name blood_algos.graph --path graph

# Opt-in multi-threaded R-Tree builder (requires .Scheduler in your package caps)
blood pkg add github:AndrewRentschler/blood-algos@v0.1.0 --name blood_algos.spatial_par --path spatial_par --caps=.Scheduler

blood pkg lock
```

Then call them directly via their `blood_algos.*` namespaces:

```blood
let tree = blood_algos.spatial.FlatRTree.build_from_flat(boxes.view_of(), n, 16u64)?
let mst = blood_algos.graph.kruskal_mst(v, src, dst, weights)?
```

**Using from Bun / C / Python via `cdylib`:** Tagged releases (`v*`) attach prebuilt `libblood_algos_ffi-{darwin-arm64.dylib,linux-x86_64.so,linux-arm64.so}` shared libraries, `blood_algos_ffi.h`, and `SHA256SUMS.txt` on the [Releases](https://github.com/AndrewRentschler/blood-algos/releases) page (see [`ffi_spike/bun_ffi_test.ts`](ffi_spike/bun_ffi_test.ts) for the `bun:ffi` binding).

---

## Quick Start

Requires `blood` (`0.0.25` or `0.0.20`), `bun` (`>= 1.1`), and optionally `clang` and `rustc` to build the C and Rust peers.

<!-- quick-start verification, build, and benchmark commands matching scripts/ and bench/ -->

```sh
# 1. Install the standalone flatbush@4.9.0 peer for spatial & FFI benchmarks
bun install --frozen-lockfile --cwd bench/ts

# 2. Run the full verification suite (check, 0-finding lint, safe-tier scan,
#    52/52 tests under SCRUB/guard/asan/ubsan + --tsan blood_algos.spatial_par,
#    cdylib header diff, 9/9 bun:ffi gate, external blood pkg lock/test smoke check)
./scripts/verify_all.sh

# 3. Build all release (--lto thin) Blood, C, Rust, and cdylib binaries
./scripts/build_all.sh

# 4. Run any of the 6 interleaved 51-round benchmark suites
bun bench/run_paired.ts my-rtree
bun bench/run_par_paired.ts my-par
bun bench/run_algos_paired.ts my-algos --rounds 51
bun bench/run_wave4_paired.ts my-wave4
bun ffi_spike/bun_ffi_test.ts --save my-ffi
bun bench/run_pgo_matrix.ts my-pgo --rounds 51

# 5. Regenerate assets/speed.svg directly from bench/results/*.json
bun scripts/gen_chart.ts
```

---

## Where to Read Next

Pick the document that matches what you're curious about:

- **Compiler & systems engineers** → [COMPILER_NOTES.md](COMPILER_NOTES.md) — The detective story behind our codegen findings (COW hoisting, multi-slice register spills, `@budget` inlining, `--prove` / `--static` censuses, `0.0.20 → 0.0.25` changes, failed bets, and a concrete compiler wishlist).
- **Hardware & cross-ISA benchmarks** → [CROSS_CPU_BENCHMARKS.md](CROSS_CPU_BENCHMARKS.md) — What happened when we ran the exact same code on Apple M2 Max, M3 Max, Intel i9-12900H, i9-12950HX, i5-7500, and 2× Xeon E5-2697 v4 (backed by 38 raw JSON receipts).
- **The full hillclimb story & raw numbers** → [LEDGER.md](LEDGER.md) — Chronological narrative of every optimization we kept or reverted, followed by the complete canonical M2 Max benchmark tables.
- **Methodology & fairness rules** → [BASELINE.md](BASELINE.md) — Deterministic seeds, extreme IEEE-754 invariants, timed-work disclosures, and statistical gates.
- **License** → [LICENSE](LICENSE) (MIT).
