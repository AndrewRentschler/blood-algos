# blood-algos

A self-verifying algorithm suite and compiler-guided benchmark in **100% safe Blood** (`caps: []` across every pure algorithm package and the C ABI bridge, `0` `std.Unsafe`), verified zero-touch on both **`blood 0.0.20`** and **`blood 0.0.25`** (ARM64 + x86_64), and benchmarked apples-to-apples against standalone matched **`clang -O3 -flto=thin`**, **`rustc -O -C panic=abort`** (unchecked primary peer + `-C overflow-checks=yes` secondary), and FTL-warmed **`flatbush@4.9.0`**.

> **Start here if you're a compiler engineer:** [COMPILER_NOTES.md](COMPILER_NOTES.md) documents our `blood 0.0.20` & `0.0.25` field report—hoisted multi-slice `--prove` elimination (`73.0%–97.4%` loop-proved on `0.0.20`, `73.2%–97.4%` on `0.0.25`), `--static` / `--asm` trap censuses across all 4 release binaries, eliminating redundant COW uniqueness checks in `UnionFind.union` (`0.92× → 1.09×` Rust), `@cold` / `@inline(always)` fast-path splitting, the `std.f64.max` `@budget` inlining finding (fixed in `0.0.24`/`0.0.25`), 2-stage `--pgo` vs `--lto full`, upstream `pkg/graph` comparisons, zero-copy `--emit cdylib` FFI, and every negative result.
>
> **6-CPU Cross-ISA Sweep (`M2 Max`, `M3 Max`, `i9-12900H`, `i9-12950HX`, `i5-7500`, `2× Xeon E5-2697 v4`):** [CROSS_CPU_BENCHMARKS.md](CROSS_CPU_BENCHMARKS.md) documents **30/30 bit-exact cross-ISA determinism** (ARM64 + x86_64), native x86_64 AVX2/FMA emission (`1,189` insns), **`5.4×` smaller Linux ELF binaries than Rust** (`402 KiB` vs `2.18 MiB`), the **ARM64 `--lto full` vs. x86_64 `--pgo` flip** (`+15%–24%` LTO on Apple Silicon vs. `0%` LTO / `+16%–22%` PGO on Intel), and hybrid Alder Lake `P+E` vs. `P-cores only` scaling.

## Headline Results (Primary Host: Apple M2 Max, `blood 0.0.25`)

All **6 canonical receipts** in [`bench/results/`](bench/results/) run **51 interleaved rounds** with 2,000-resample bootstrap 95% CIs, **100% `EXACT` true full-slice 64-bit FNV-1a checksum parity**, identical algorithms across Blood/C/Rust (with hoisted slice bounds in Rust and persistent FTL-warmed `flatbush@4.9.0`), and **6/6 `canary_ok: true`** (`|drift| <= 5%`).

> **Fairness disclosures:** Blood hot loops use `@overflow(wrap)`, so unchecked `rustc -O -C panic=abort` (`rust`) is the primary apples-to-apples Rust peer (`rust-chk` with `-C overflow-checks=yes` is shown secondarily). Overlapping 95% CIs are strictly labeled **ties**, never wins.

### Disjoint-95%-CI Wins (Safe Blood `caps: []`, `0 std.Unsafe`, Apple M2 Max `blood 0.0.25`)
- **`FlatRTree` 1M-box 32-bit Hilbert build & search (`rtree-paired.json`, `canary +1.48% ok=true`, `16/16 EXACT`):**
  - `build-{uniform,line}-1M`: **`24.45 / 24.93 ms`** (`--lto thin`; **`19.46 ms`** uniform with `--lto full --pgo`, **`1.25×` faster than thin**) — ties unchecked Rust (`24.61 / 24.48 ms`) and Rust-chk (`24.68 / 24.87 ms`) at `--lto thin`, and beats FTL-warmed `flatbush@4.9.0` by **`1.40× / 1.37×`** (`34.30 / 34.12 ms`), at `0.75× / 0.74×` Apple clang 21 C (`18.24 / 18.56 ms`). *(On M3 Max and all 4 Intel x86_64 CPUs, Blood strictly beats unchecked Rust on `build-uniform-1M` by **`1.09×–1.19×`** — see [CROSS_CPU_BENCHMARKS.md](CROSS_CPU_BENCHMARKS.md).)*
  - `search-into-uniform-100K` (`alloc=0`): **`2.05 ms`** — beats Rust-chk (`2.17 ms`, **`1.06×`**) and ties C (`2.09 ms`, `1.02×`) and Rust (`2.13 ms`, `1.04×`). *(Strictly beats C, Rust, and Rust-chk on M3 Max `1.04×` C and Alder Lake `1.03×–1.05×` C.)*
- **Alloc-matched R-Tree queries vs FTL-warmed `flatbush@4.9.0` (`rtree-paired.json`):** `search-alloc-line-100K` **`4.52×`** (`10.81` vs `48.83 ms`), `knn-alloc-line-1M-k100` **`1.57×`** (`32.78` vs `51.54 ms`), `knn-alloc-uniform-1M-k100` **`1.39×`** (`14.19` vs `19.71 ms`).
- **Search, Graph & Grid wins over matched C/Rust (`algos-paired.json` `canary -0.88% ok=true`, `wave4-paired.json` `canary -0.81% ok=true`, `14/14 EXACT`, `copy=0`):**
  - `astar-radix` (`256×256` maze, `alloc=0`): **`0.42 ms`** — **`1.08×` faster than `clang -O3 -flto=thin`** (`0.46 ms`), **`1.09×` faster than Rust** (`0.46 ms`), and **`1.15×` faster than Rust-chk** (`0.48 ms`).
  - `astar-heap` (4-ary heap, `alloc=0`): **`1.18 ms`** — **`1.03×` faster than Rust** (`1.22 ms`), CI tie with Rust-chk (`1.20 ms`, `1.02×`), `0.92×` C (`1.09 ms`).
  - `union-find` (`200K V, 500K ops`, `alloc=0`): **`3.32 ms`** — **`1.09×` faster than Rust** (`3.63 ms`), **`1.15×` faster than Rust-chk** (`3.83 ms`), and **CI tie with C** (`3.27 ms`, `0.98×`).
  - `kruskal` (`50K V, 250K E`): **`2.69 ms`** — **`1.02×` faster than Rust** (`2.74 ms`) and **`1.07×` faster than Rust-chk** (`2.87 ms`), at `0.81×` C (`2.18 ms`). *(Beats C `1.06×–1.14×` and Rust `1.24×–1.27×` across all 4 Linux x86_64 CPUs.)*
  - `grid-edt` (`256×256` Felzenszwalb): **`1.01 ms`** — **`1.02×` faster than Rust** (`1.04 ms`) and **`1.03×` faster than Rust-chk** (`1.05 ms`), at `0.96×` C (`0.97 ms`).
- **Opt-in parallel 1M R-Tree build (`spatial_par`, `caps: [.Scheduler]`, `0 std.Unsafe`; `rtree-par-paired.json`, `canary +4.06% ok=true`, `2/2 EXACT`):** **`10.17 ms`** uniform / **`15.31 ms`** line — **`2.46×` / `1.63×`** sequential Blood and **`1.83×` / `1.24×`** 1T C (`7.52 ms` / `2.74×` seq on M3 Max; `36.47 ms` / `3.40×` seq on 18-core Broadwell Xeon).
- **Zero-copy `--emit cdylib` + `bun:ffi` (`ffi-bench.json`, `canary -3.14% ok=true`, `9/9 EXACT`, `229.3 KiB` `.dylib`, `34.8 ns/call`):** `_setjmp` trap firewall (`code=9` caught & recovered without crashing Bun), **`1.51×`** vs in-process `flatbush@4.9.0` on `build-uniform-1M` (`23.23` vs `35.06 ms`), **`1.48×`** on batched zero-alloc SoA `knn2048-line-1M-k100` vs 2,048 allocating `flatbush.neighbors()` calls (`33.41` vs `49.50 ms`), and **`1.51×`** on `build+knn2048` (`55.53` vs `83.98 ms`).

### Overlapping-95%-CI Ties vs Matched Peers (Apple M2 Max)
- `build-{uniform,line}-1M` (`1.01× / 0.98×` Rust, `1.01× / 1.00×` Rust-chk), `search-into-uniform-100K` (`1.02×` C, `1.04×` Rust; strict win over Rust-chk), `search-into-line-100K` (`0.98×` Rust-chk), `knn-into-{uniform,line}-1M-k1` (`0.99× / 0.98×` C), `knn-into-uniform-1M-k20` (`0.97×` C, `1.02×` Rust-chk), `astar-heap` (`1.02×` Rust-chk), `union-find` (`0.98×` C), and `delaunay` (`1.00×` Rust-chk).

### Honest Disjoint-95%-CI Losses vs Both Rust & C (Apple M2 Max)
- `search-into-line-100K` (`0.97×` Rust, `0.93×` C), `knn-into-{clustered,grid}-1M-k1` (`0.93–0.94×` Rust, `0.95–0.96×` C), `knn-into-line-1M-k20` (`0.89×` Rust, `0.95×` C), `knn-into-{uniform,clustered,line}-1M-k100` (`0.96–0.97×` Rust, `0.91–0.92×` C; Blood ties/beats Rust on `x86_64`), `hex-bfs` (`0.85×` Rust, `0.62×` C), `hex-weighted` (`0.77×` Rust, `0.67×` C), `jps-plus-open` (`42.4` vs `36.8 ns` Rust / `31.2 ns` C), `jps-plus-maze` (`268.5` vs `222.5 ns` Rust / `237.3 ns` C), `goal-bounds-bake64` (`0.72×` Rust, `0.59×` C), `louvain` (`0.94×` Rust, `0.89×` C), `delaunay` (`0.88×` Rust, `0.85×` C; Blood uses `BigInt` exact fallback vs C/Rust Shewchuk expansions), `tarjan-scc` (`0.92×` Rust, `0.83×` C; beats both C & Rust on all 4 Linux x86_64 CPUs), and `dijkstra` (`0.92×` Rust, `0.93×` C). *Note: Blood `tarjan-scc` and `dijkstra` additionally validate CSR monotonicity (and per-edge `!is_finite(w) || w < 0.0` + path-sum overflow in Dijkstra) inside the timed library call.*

### Binary Sizes (`blood 0.0.25 --release --lto thin`, exact `stat` rounded to `0.1 KiB`)

| Benchmark Suite | Blood macOS arm64 | Blood Linux x86_64 | C (`-O3 -flto=thin`) | Rust (`-O -C panic=abort`) |
|---|---:|---:|---:|---:|
| R-Tree (`bench_rtree`) | **309.8 KiB** (`293.8 KiB` `--lto full --pgo`) | **402.3 KiB** | 33.5 KiB (mac) / 32.6–36.6 KiB (lin) | 473.1 KiB (mac) / **2,178.9 KiB** (lin) |
| Search & Graph (`bench_algos`) | **245.2 KiB** (`213.1 KiB` `--lto full --pgo`) | **314.3 KiB** | 33.3 KiB (mac) | 454.9 KiB (mac) |
| Grids / JPS+ / SWAR / Louvain / Delaunay (`bench_wave4`) | **261.3 KiB** | **334.3 KiB** | 49.9 KiB (mac) | 502.9 KiB (mac) |
| Parallel R-Tree (`bench_rtree_par`, `caps: [.Scheduler]`) | **440.5 KiB** | **570.4 KiB** | — | — |
| C ABI FFI (`libblood_algos_ffi.{dylib,so}`) | **229.3 KiB** | **214.1 KiB** | — | — |

## Verification Depth

- **`52/52` tests pass on both `blood 0.0.20` and `blood 0.0.25`** (macOS ARM64 + Linux x86_64) across `BLOOD_RT_SCRUB=1 BLOOD_RT_NOCACHE=1`, `--guard`, `--asan`, and `--ubsan`.
- **`0` lint findings** across all 13 workspace packages (`blood lint`).
- **`0` `std.Unsafe` occurrences** across the entire repository; `scripts/verify_all.sh` enforces `caps: []` on every pure package, `caps: [.Scheduler]` on `spatial_par`, and byte-for-byte C header parity against `ffi_spike/blood_algos_ffi.h`.
- **`3` exhaustive `verify.Spec.conform` state-space proofs** (`NumericMinHeap` + `verify.Refused`, Bell-4 `UnionFind`, monotone `RadixHeap` + exhaustive illegal-push `verify.Refused`).
- **`3,400` `verify.compare` differential fuzz trials** against independent exact oracles (`BigInt` `2^-1074` kNN, Bellman-Ford, Prim, brute-force EDT, 8-way Dijkstra, independent raw-disc hex BFS, independent 8-way/hex6 BFS SWAR soundness, independent raw-edge Louvain modularity, non-vacuous exact-BigInt empty-circle Delaunay).
- **`15/15` package-private `verify.breaks` real mutation gates** across all 5 algorithm domains (`spatial`, `search`, `graph`, `grids`, `geo`).
- **`11` compiler-enforced `@budget(max_heap_allocs: 0, max_buffer_copies: 0)` test helpers** proving zero steady-state heap allocations and zero COW buffer copies.
- **`73.0%–97.4%` (`0.0.20`) / `73.2%–97.4%` (`0.0.25`) loop-proved bounds elimination** (`blood profile <pkg> --prove`) across every library package.

## Workspace Layout

| Package | Capabilities | Contents |
|---|---|---|
| `core/` | `caps: []` | `Prng` (`xoshiro128**`), `fnv_mix`, `next_pow2_u64`, 32-bit Skilling Hilbert + Morton, LSD radix permutations (`u16`/`u32`/`f64` total IEEE order), 4-ary branchless SoA `NumericMinHeap` + exhaustive `Spec` proof |
| `grids/` | `caps: []` | Exact Felzenszwalb-Huttenlocher `O(W·H)` 2D squared EDT, cancellation-safe 1D parabolic envelope, obstacle inflation, 4/8-way connected regions |
| `spatial/` | `caps: []` | SoA `FlatRTree` (32-bit Hilbert, dual-heap bounded kNN, per-component `is_finite`, exact `max_dist == 0.0` & subnormal/extreme rescaled kNN, zero-copy SoA slice queries), `BigInt` `2^-1074` oracle, 6 real mutants |
| `spatial_par/` | `caps: [.Scheduler]` | Opt-in 4-stage parallel `FlatRTree` builder via `std.tasks` (`97.4%` loop-proved pure stages) |
| `search/` | `caps: []` | 1-pass `RadixHeap` (+ exhaustive `Spec` proof), zero-alloc pow2 `GridAStar` (4/8-way & goal-bounded), `HexFlowField` (BFS + weighted Dijkstra), Rabin `JpsPlusPathfinder`, 4/8/6-way SWAR goal-bounding bakers |
| `graph/` | `caps: []` | `UnionFind` (+ exhaustive Bell-4 `Spec` proof), iterative CSR `tarjan_scc_csr` + shared `validate_csr`, addressable 65-bucket `RadixHeap64` `DijkstraRunner`, 256-bucket MSB Filter-Kruskal, Kahn `topological_sort_csr`, multi-level `louvain_communities` |
| `geo/` | `caps: []` | Adaptive Shewchuk + `BigInt` `orient2d` / `in_circle2d`, scale-safe Delaunator sweephull `delaunay_triangulate`, `voronoi_circumcenters`, exact-BigInt `verify_delaunay_mesh` |
| `ffi_spike/` | `caps: []` | `--emit cdylib` + `--emit-header` C ABI bridge (unified `out_status`, zero-copy caller-owned SoA R-Tree exports) + `bun:ffi` parity, trap-isolation & benchmark harness |
| `verify_suite/` | `caps: []` | Cross-package `verify.compare` differential fuzz suites (`pkg/verify` pinned in `package.lock`) |
| `bench_*` + `bench/` | `[.Env, .Stdio, .Clock]` (`bench_rtree_par` adds `.Scheduler`) | 4 Blood harnesses (`bench_rtree`, `bench_rtree_par`, `bench_algos`, and `bench_wave4`) + standalone matched C (`bench/c/`), Rust (`bench/rust/`), and `flatbush@4.9.0` (`bench/ts/`) peers + 6 interleaved runners + 38 raw receipts |

## Quick Start

Requires `blood` (`0.0.25` or `0.0.20`), `bun` (`>= 1.1`), and optionally `clang` + `rustc` for native peers.

```sh
# 1. Install the standalone flatbush@4.9.0 peer for spatial/FFI benchmarks
bun install --frozen-lockfile --cwd bench/ts

# 2. Run the full verification suite (pkg fetch, check, 0-finding lint across 13 pkgs,
#    0 std.Unsafe + caps:[] checks, 52/52 tests under SCRUB/guard/asan/ubsan, cdylib + C header diff + 9/9 bun:ffi gate)
./scripts/verify_all.sh

# 3. Build all release (--lto thin) Blood, C, Rust, and cdylib binaries
./scripts/build_all.sh

# 4. Reproduce any of the 6 canonical 51-round interleaved benchmark suites
bun bench/run_paired.ts my-rtree
bun bench/run_par_paired.ts my-par
bun bench/run_algos_paired.ts my-algos --rounds 51
bun bench/run_wave4_paired.ts my-wave4
bun ffi_spike/bun_ffi_test.ts --save my-ffi
bun bench/run_pgo_matrix.ts my-pgo --rounds 51
```

## Documentation

- [COMPILER_NOTES.md](COMPILER_NOTES.md) — `blood 0.0.20` & `0.0.25` field report (`--prove`, `--static`, `--asm`, COW check hoisting, LTO/PGO, `pkg/graph`, FFI, negative results, compiler recommendations).
- [CROSS_CPU_BENCHMARKS.md](CROSS_CPU_BENCHMARKS.md) — 6-CPU ARM64 + x86_64 sweep (`M2 Max`, `M3 Max`, `i9-12900H`, `i9-12950HX`, `i5-7500`, `2× Xeon E5-2697 v4`) with 38 raw JSON receipts.
- [LEDGER.md](LEDGER.md) — Canonical M2 Max 6/6 green-canary benchmark tables and chronological record of every kept and reverted optimization.
- [BASELINE.md](BASELINE.md) — Deterministic seeds, numeric/safety invariants, and statistical methodology.
- [LICENSE](LICENSE) — MIT License.
