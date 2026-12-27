# Optimization & Experiment Ledger

Chronological record of every algorithmic, data-layout, compiler-guided, parallel, and FFI experiment in `blood-algos`—keeping both wins and honest negative/reverted results.

All primary measurements use pinned deterministic seeds (`BASELINE.md`), **100% `EXACT` true full-slice 64-bit FNV-1a checksum parity**, and 51-round interleaved execution with 2,000-resample bootstrap 95% CIs on **Apple M2 Max (`arm64-apple-darwin27.3.0`, `blood 0.0.25`)**. **All 6 canonical receipts in `bench/results/` pass `canary_ok: true` (`|drift| <= 5%`).** For the 6-CPU ARM64 + x86_64 sweep, see [CROSS_CPU_BENCHMARKS.md](CROSS_CPU_BENCHMARKS.md).

> **Overflow disclosure:** Blood hot loops use `@overflow(wrap)` for wraparound index/bit arithmetic. Primary Rust comparisons are against unchecked `rustc -O -C panic=abort` (`rust`); checked `rustc -O -C overflow-checks=yes` (`rust-chk`) is reported secondarily. Overlapping 95% CIs are strictly labeled `tie`.

---

## 1. Current Canonical Benchmark Standings (`bench/results/*.json`, `blood 0.0.25`, 6/6 `canary_ok: true`)

### 1.1 Spatial R-Tree (`bench/results/rtree-paired.json` — `canary +1.48%, ok=true`, `16/16 EXACT`)

*Persistent FTL-warmed `flatbush@4.9.0` peer (5 warmups + 51 interleaved rounds), hoisted Rust peers, Apple `CLOCK_UPTIME_RAW` C timer.*

| Scenario | Blood `310 KiB` | C SoA4 `33 KiB` | Rust `473 KiB` | Rust-chk `474 KiB` | `flatbush@4.9.0` | Blood / C | Blood / Rust | Blood / Peer |
|---|---:|---:|---:|---:|---:|---:|---:|---:|
| `build-uniform-1M` | **24.45 ms** `[24.26..24.78]` | 18.24 ms | 24.61 ms | 24.68 ms | 34.30 ms | 0.75× | 1.01× *(tie)* | **1.40×** FB |
| `build-line-1M` | **24.93 ms** `[24.62..25.09]` | 18.56 ms | 24.48 ms | 24.87 ms | 34.12 ms | 0.74× | 0.98× *(tie)* | **1.37×** FB |
| `search-into-uniform-100K` | **2.05 ms** `[2.01..2.11]` | 2.09 ms | 2.13 ms | 2.17 ms | — | 1.02× *(tie)* | 1.04× *(tie)* | **1.06×** chk |
| `search-into-line-100K` | 2.36 ms `[2.33..2.41]` | 2.18 ms | 2.30 ms | 2.32 ms | — | 0.93× | 0.97× | 0.98× *(tie)* |
| `knn-into-uniform-1M-k1` | 1.95 ms `[1.93..1.96]` | 1.92 ms | 1.85 ms | 1.88 ms | — | 0.99× *(tie)* | 0.95× | 0.97× chk |
| `knn-into-clustered-1M-k1` | 4.44 ms `[4.39..4.56]` | 4.23 ms | 4.11 ms | 4.11 ms | — | 0.95× | 0.93× | 0.93× chk |
| `knn-into-line-1M-k1` | 6.37 ms `[6.32..6.63]` | 6.24 ms | 5.55 ms | 5.75 ms | — | 0.98× *(tie)* | 0.87× | 0.90× chk |
| `knn-into-grid-1M-k1` | 1.69 ms `[1.67..1.70]` | 1.62 ms | 1.59 ms | 1.58 ms | — | 0.96× | 0.94× | 0.94× chk |
| `knn-into-uniform-1M-k20` | 5.16 ms `[5.10..5.32]` | 4.99 ms | 4.78 ms | 5.26 ms | — | 0.97× *(tie)* | 0.93× | 1.02× *(tie)* |
| `knn-into-line-1M-k20` | 17.38 ms `[17.29..17.54]` | 16.47 ms | 15.48 ms | 15.89 ms | — | 0.95× | 0.89× | 0.91× chk |
| `knn-into-uniform-1M-k100` | 14.23 ms `[14.07..14.36]` | 12.99 ms | 13.77 ms | 13.78 ms | — | 0.91× | 0.97× | 0.97× chk |
| `knn-into-clustered-1M-k100` | 16.22 ms `[16.19..16.31]` | 14.75 ms | 15.75 ms | 15.68 ms | — | 0.91× | 0.97× | 0.97× chk |
| `knn-into-line-1M-k100` | 32.82 ms `[32.48..32.97]` | 30.33 ms | 31.43 ms | 31.43 ms | — | 0.92× | 0.96× | 0.96× chk |
| `search-alloc-line-100K` | **10.81 ms** `[10.71..10.98]` | — | — | — | 48.83 ms | — | — | **4.52×** FB |
| `knn-alloc-line-1M-k100` | **32.78 ms** `[32.60..32.88]` | — | — | — | 51.54 ms | — | — | **1.57×** FB |
| `knn-alloc-uniform-1M-k100` | **14.19 ms** `[14.14..14.25]` | — | — | — | 19.71 ms | — | — | **1.39×** FB |

*(With `--lto full --pgo` in §1.6, Blood `build-uniform-1M` drops from `24.28 ms` to **`19.46 ms`** (`1.25×` faster than thin).)*

### 1.2 Parallel R-Tree Build (`bench/results/rtree-par-paired.json` — `canary +4.06%, ok=true`, `2/2 EXACT`)

*`blood-par-mt` uses multi-threaded `std.tasks` (`caps: [.Scheduler]`, `0 std.Unsafe`) with full leaf-column validation inside `FlatRTree.build_from_sorted_soa`; `blood-seq-1t` and `c-soa4-1t` are single-threaded baselines (no OpenMP/pthreads C peer built).*

- `build-uniform-1M`: `blood-par-mt` **`10.17 ms [10.02..10.60]`** (`p99: 12.47 ms`) vs `blood-seq-1t` `25.00 ms [24.68..25.41]` (**`2.46×`**) and `c-soa4-1t` `18.58 ms [18.33..19.59]` (**`1.83×`**).
- `build-line-1M`: `blood-par-mt` **`15.31 ms [15.18..15.47]`** (`p99: 17.99 ms`) vs `blood-seq-1t` `24.95 ms [24.77..25.44]` (**`1.63×`**) and `c-soa4-1t` `19.00 ms [18.75..19.20]` (**`1.24×`**).

### 1.3 Search & Graph (`bench/results/algos-paired.json` — `canary -0.88%, ok=true`, `8/8 EXACT`, `copy=0`)

*Identical algorithms across all 4 engines (1-pass `bucket_min[33]` `RadixHeap` with cold/out-of-line `grow`/`pull`, 2-compare axial hex expansion, 65-bucket `RadixHeap64` Dijkstra, 256-bucket MSB Filter-Kruskal returning full `edge_indices`, symmetric scratch-free timing on `tarjan-scc`, full 200K canonical partition hash for Union-Find).*

| Workload | Blood `245 KiB` | C `-O3 -flto` `33 KiB` | Rust `455 KiB` | Rust-chk `456 KiB` | Blood / C | Blood / Rust | Blood / Rust-chk | Allocs |
|---|---:|---:|---:|---:|---:|---:|---:|---:|
| `astar-radix` (`256×256` maze) | **0.42 ms** `[0.42..0.43]` | 0.46 ms | 0.46 ms | 0.48 ms | **1.08×** | **1.09×** | **1.15×** | `0` |
| `astar-heap` (4-ary heap) | **1.18 ms** `[1.17..1.20]` | 1.09 ms | 1.22 ms | 1.20 ms | 0.92× | **1.03×** | 1.02× *(tie)* | `0` |
| `hex-bfs` (`r=128`, 49.5K cells) | 0.25 ms `[0.24..0.25]` | 0.15 ms | 0.21 ms | 0.21 ms | 0.62× | 0.85× | 0.84× | `0` |
| `hex-weighted` (`RadixHeap`) | 1.35 ms `[1.33..1.37]` | 0.90 ms | 1.04 ms | 1.04 ms | 0.67× | 0.77× | 0.77× | `0` |
| `union-find` (200K V, 500K ops) | **3.32 ms** `[3.30..3.35]` | 3.27 ms | 3.63 ms | 3.83 ms | 0.98× *(tie)* | **1.09×** | **1.15×** | `0` |
| `tarjan-scc` (50K V, 250K E)* | 1.98 ms `[1.96..2.00]` | 1.66 ms | 1.83 ms | 1.84 ms | 0.83× | 0.92× | 0.93× | `7` |
| `dijkstra` (50K V, 250K E)* | 3.80 ms `[3.77..3.82]` | 3.51 ms | 3.48 ms | 3.39 ms | 0.93× | 0.92× | 0.89× | `0` |
| `kruskal` (50K V, 250K E) | **2.69 ms** `[2.67..2.71]` | 2.18 ms | 2.74 ms | 2.87 ms | 0.81× | **1.02×** | **1.07×** | `15` |

*\*Blood `dijkstra` and `tarjan-scc` validate CSR monotonicity (and per-edge `!is_finite(w) || w < 0.0` + path-sum overflow in Dijkstra) inside the timed library call.*

### 1.4 Grids, JPS+, SWAR, Louvain & Delaunay (`bench/results/wave4-paired.json` — `canary -0.81%, ok=true`, `6/6 EXACT`, `copy=0`)

*`jps-plus-*` batched `1,000×` per sample (local non-volatile accumulator in Blood/C; `std::hint::black_box` per call in Rust); hoisted Rust `JpsCtx` slices; full 2K `communities` hash on `louvain`; symmetric untimed warmup checksum + outside-timer output buffer drop/free on `delaunay` across Blood, C, and Rust.*

| Workload | Blood `261 KiB` | C `-O3 -flto` `50 KiB` | Rust `503 KiB` | Rust-chk `520 KiB` | Blood / C | Blood / Rust | Blood / Rust-chk | Allocs |
|---|---:|---:|---:|---:|---:|---:|---:|---:|
| `grid-edt` (`256×256`) | **1.01 ms** `[1.01..1.03]` | 0.97 ms | 1.04 ms | 1.05 ms | 0.96× | **1.02×** | **1.03×** | `5` |
| `jps-plus-open` (`256×256`) | 42.4 ns `[40.7..45.0]` | 31.2 ns | 36.8 ns | 36.4 ns | 0.74× | 0.87× | 0.86× | `0` |
| `jps-plus-maze` (`256×256`) | 268.5 ns `[265.5..276.0]` | 237.3 ns | 222.5 ns | 237.3 ns | 0.88× | 0.83× | 0.88× | `0` |
| `goal-bounds-bake64` (`64×64`) | 53.61 ms `[53.36..53.85]` | 31.68 ms | 38.81 ms | 39.96 ms | 0.59× | 0.72× | 0.75× | `14` |
| `louvain` (`2K V, ~25K E`) | 1.35 ms `[1.33..1.36]` | 1.20 ms | 1.26 ms | 1.27 ms | 0.89× | 0.94× | 0.94× | `28` |
| `delaunay` (`50K` pts)* | 12.29 ms `[12.24..12.39]` | 10.42 ms | 10.87 ms | 12.26 ms | 0.85× | 0.88× | 1.00× *(tie)* | `13` |

*\*Exact predicate fallback uses `std.bigint.BigInt` in Blood vs Shewchuk floating-point expansions in C/Rust.*

### 1.5 Zero-Copy Safe Blood `--emit cdylib` + `bun:ffi` (`bench/results/ffi-bench.json` — `canary -3.14%, ok=true`, `9/9 EXACT`)

- **Shared library:** `ffi_spike/libblood_algos_ffi.dylib` (`234,773 B` / `229.3 KiB`, `caps: []`, `0` `std.Unsafe`, explicit `out_status` across all build/query exports, trap code `9` recovery verified, 5× warmup passes + `Bun.gc(true)` + explicit `sink` before 51 interleaved rounds, `34.8 ns/call` noop slice boundary).
- **`build-uniform-1M`:** `blood-ffi` **`23.23 ms [23.05..23.51]`** vs in-process `flatbush@4.9.0` `35.06 ms [34.66..35.88]` (**`1.51×`**).
- **`knn2048-line-1M-k100-qonly`:** `blood-ffi-soa-batched-qonly` **`33.41 ms [33.06..33.57]`** (1 batched zero-alloc SoA call into preallocated `Int32Array`, `O(total_nodes)` SoA validation amortized across 2,048 queries) vs `flatbush-qonly-alloc` `49.50 ms [49.11..49.85]` (2,048 per-query allocating `neighbors()` JS calls) (**`1.48×`**).
- **`build+knn2048-line-1M-k100`:** `blood-ffi-build+knn-batched` **`55.53 ms [55.31..55.82]`** vs `flatbush-build+knn-alloc` `83.98 ms [83.68..84.33]` (**`1.51×`**).
- **`hex-bfs-r128` / `hex-weighted-r128`:** `0.39 ms` / `1.40 ms`.

### 1.6 Toolchain LTO/PGO Matrix (`bench/results/toolchain-pgo.json` — `canary -0.79%, ok=true`, `7/7 EXACT`)

See [COMPILER_NOTES.md](COMPILER_NOTES.md#3---lto-thin-vs---lto-full-vs-2-stage---pgo-benchresultstoolchain-pgojson) for the complete 4-profile table (`thin`, `full`, `thin_pgo`, `full_pgo`), binary-size reductions (`-16.0 KiB` / `-32.1 KiB`), the `+24%–25%` M2 Max `build-uniform-1M` win on `0.0.25`, and the ARM64-vs-x86_64 LTO/PGO split in [CROSS_CPU_BENCHMARKS.md](CROSS_CPU_BENCHMARKS.md#4-lto--2-stage-pgo-across-arm64-vs-x86_64-66-green-canaries).

---

## 2. Chronological Optimization History (Kept Wins & Reverted Experiments)

| Milestone | Hypothesis | Verdict | Measured Impact |
|---|---|---|---|
| **H1** | Always 32-bit Skilling Hilbert packing (drop 8-bit LUT + >50% fallback) | **KEPT** | Cut line-1M candidate groups `1,673 → 19.3` (`-86.5×`), cutting line kNN1 by `32.9×` and line kNN100 by `22.9×` for `+5–12%` build cost. |
| **H2** | Dual-heap bounded kNN (`k > 32`): internal-nodes min-heap + bounded max-heap + `dx2` early reject | **KEPT** | `-10.7%` to `-20.3%` across all `k=100` distributions; `alloc=0`. |
| **H3** | `NumericMinHeap.push_finite` + single-pass `replace_top` + hoisted `view_of_mut()` + `@overflow(wrap)` | **KEPT** | Cut COW slice overhead out of inner loops; `-7.8%` on `line k=100`. |
| **H4** | Hoist slice views out of 1M scatter loop + `requires` length contracts on `compute_hilbert32_perm` | **KEPT** | `-30.6% / -19.0%` on 1M `build`; `compute_hilbert32_perm` hit `100%` loop-proved bounds elimination. |
| **H5** | Hoist slice views across `build_levels`/`search_into`/`run_knn*` + `--release --lto thin` | **KEPT** | `-15.6%` to `-26.9%` on `k=20`; reduced `--lto thin` binary size substantially vs un-LTO debug/default builds. |
| **H6** | 4-ary branchless SoA `NumericMinHeap` | **KEPT** | `-15.1%` time, `-19.3%` cycles (`IPC 2.27 → 2.63`) on `knn100_line_100k`. |
| **H7a** | Replace `pop_key()+push()` in main `run_knn_heap` loop with `replace_top()+push_finite()` | **KEPT** | `-20.5%` time, `-8.4%` instructions on `knn100_line_100k`. |
| **H7b** | SoA box columns (`bx0`, `by0`, `bx1`, `by1`) + node-indexed `level_bounds` | **KEPT** | `-9.8% / -13.2%` build, `-26.5%` `clustered k=100`, `-8.9%` build instructions. |
| **H8** | Explicit NEON `std.simd.f64x2` in `run_knn_heap` | **REVERTED** | `+3.90%` retired instructions and `+21.2%` `line k=100` `p99` regression (`to_array` / per-load bounds checks). |
| **Kruskal** | `Vec.with_capacity(m)` + 256-bucket MSB Filter-Kruskal + early exit (`uf.count == 1`) | **KEPT** | Cut allocations `1,125 → 15` (`-98.7%`) and median time by `~2.2×` on 50K/250K graphs. |
| **L1a** | Sequential 1024-bucket MSB Hilbert sort | **REVERTED** | `+12.4% / +13.1%` slower (`18.65M → 40.84M` instrs from histogram clears). |
| **L1b → Par v2** | Opt-in 4-stage `spatial_par` (`std.tasks`: parallel validate+bbox, fused 16-way Hilbert binning, parallel 28-bit LSD + SoA gather, `move` transfer + leaf validation) | **KEPT** | **`2.46×`** seq Blood (`1.83×` 1T C) on M2 Max, **`2.74×`** on M3 Max, **`3.40×`** on 18-core Broadwell; `spatial_par` `--prove` reached **`97.4%`**. |
| **L3** | 1-pass `RadixHeap.pull()` (`bucket_min[33]`) + pow2 stride `GridAStar` | **KEPT** | `-9.1%` on `astar-radix`, `-14.0%` on `hex-weighted`; back-ported identically to C/Rust peers. |
| **L4** | Quantized `f32` internal R-tree bounds | **REVERTED** | `build` regressed `+20.9% / +19.9%`; `line k=100` unchanged/slower (1M internal nodes already fit 16 MiB L2). |
| **L5** | Addressable 65-bucket `RadixHeap64` float Dijkstra (`std.f64.to_bits`) | **KEPT** | `-21.6%` vs 4-ary heap (`alloc=0`, `0` bounds traps); back-ported identically to C/Rust peers. |
| **L6** | Rem's single-array Union-Find + `TarjanRunner` removing 1B `on_stack` | **REVERTED** | Rem's UF regressed `+46.9%`; removing `on_stack` slowed dense back-edge reads vs 4B `comp_of`. |
| **Bounds Hoist** | Hoisted multi-slice length guards across all 7 library packages + `UnionFind.find` A/B | **KEPT** *(UF guard reverted)* | Raised `--prove` loop elimination to **`73.2%–97.4%`** (`0.0.25`) across all packages; shrunk `dijkstra_run_into_m` `4.6 → 1.8 KiB` (`31 → 0` traps). Reverted `UnionFind.find` extra guards (`+11.6%` regression). |
| **Fast/Slow Split** | `@cold grow` / `@inline(never) pull` + `@inline(always)` fast paths in `RadixHeap`, `NumericMinHeap`, `knn1_slices_m`; 2-compare axial hex | **KEPT** | Flipped `astar-radix` to **beat `clang -O3 -flto=thin` (`1.08×` M2 Max, `1.03×` M3 Max) and Rust (`1.09×` / `1.15×`)** at `alloc=0`; back-ported 2-compare axial hex and Rust `#[cold]`/`#[inline(never)]` `RadixHeap` split to C/Rust peers. |
| **`UnionFind` COW** | Hoist `u.parent.view_of_mut()` once in `UnionFind.union` + `@inline(always)` (`find_in_slice`) | **KEPT** | Eliminated 2M redundant COW checks; flipped `union-find` from `0.83×` C / `0.92×` Rust to **`0.98×` C (tie) and `1.09×` Rust (`1.15×` Rust-chk)**. |
| **`std.f64.max`** | Replace branch `if d0 > d1` in `FlatRTree.axis_d` with `std.f64.max` | **REVERTED** | Regressed `knn1_uniform_100k` `+48%` retired instructions on `blood 0.0.20` (`@budget` blocked inlining; fixed in `0.0.24`/`0.0.25`). |
| **SoA `bun:ffi`** | Caller-owned prebuilt SoA `FlatRTree` exports (`ba_rtree_soa_layout`, `ba_rtree_build_soa`, `ba_rtree_knn_soa`) + strict validation + unified `out_status` | **KEPT** | Eliminated per-call rebuild overhead across `bun:ffi`: **`1.48×–1.84×`** faster than `flatbush@4.9.0` on batched SoA `knn2048-line-1M-k100` across all 6 CPUs (`9/9 EXACT`). |
| **`0.0.20 → 0.0.25`** | Zero-touch upgrade & 6-CPU ARM64/x86_64 verification sweep | **KEPT** | Fixed Linux `std.rt` pool-init LSan leak, fixed `0.0.20` PGO build regression (`full_pgo` now **`+15%–25%`** across all 6 CPUs), dropped traps across all 4 release binaries (`-26` to `-193` traps). |
