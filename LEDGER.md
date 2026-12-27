# Optimization Story & Canonical Benchmark Ledger

This is the complete record of how `blood-algos` evolved—from naive initial ports to compiler-tuned, safe Blood code that matches or beats C and Rust on multiple real workloads.

Part 1 tells the chronological story of every major optimization we kept and every dead end we reverted. Part 2 contains the full canonical **Apple M2 Max (`blood 0.0.25`)** benchmark tables backed by the 6 green-canary JSON receipts in [`bench/results/`](bench/results/). For the 6-CPU ARM64 + `x86_64` sweep, see [CROSS_CPU_BENCHMARKS.md](CROSS_CPU_BENCHMARKS.md).

---

## Part 1: How the Hillclimb Unfolded

### Act I — Algorithms & Memory Layout (The Big Multipliers)

Before touching compiler hints, we fixed the algorithms and data layout—and mirrored every winning algorithm into our C and Rust peers so comparisons stayed apples-to-apples.

| Step | What We Changed | Measured Impact |
|---|---|---|
| **32-bit Skilling Hilbert** | Replaced 8-bit Hilbert LUT + fallback with unconditional 32-bit Hilbert packing in `FlatRTree` | Cut `line-1M` candidate groups `1,673 → 19.3` (`-86.5×`); `line kNN1` **`32.9×` faster**, `line kNN100` **`22.9×` faster** for `+5–12%` build time |
| **Dual-heap bounded kNN** | Split `k > 32` kNN into an internal-nodes min-heap + bounded max-heap + `dx²` early reject | `-10.7%` to `-20.3%` across all `k=100` distributions at `alloc=0` |
| **4-ary branchless heap** | Replaced binary heap with 4-ary branchless SoA `NumericMinHeap` + single-pass `replace_top` + `push_finite` | `-15.1%` time, `-19.3%` cycles (`IPC 2.27 → 2.63`), then another `-20.5%` time on `knn100_line_100k` |
| **SoA R-Tree columns** | Split AoS bounding boxes into 4 contiguous `bx0`/`by0`/`bx1`/`by1` columns + node-indexed `level_bounds` | `-9.8% / -13.2%` build, `-26.5%` `clustered k=100`, `-8.9%` build instructions |
| **1-pass `RadixHeap` + pow2 A*** | Tracked per-bucket mins (`bucket_min[33]`) for 1-pass `pull()` + power-of-2 grid strides | `-9.1%` on `astar-radix`, `-14.0%` on `hex-weighted` |
| **Addressable `RadixHeap64` Dijkstra** | Replaced 4-ary heap with doubly-linked 65-bucket `RadixHeap64` keyed by `std.f64.to_bits(d)` (`O(1)` decrease-key) | `-21.6%` vs. 4-ary heap at `alloc=0` and `0` bounds traps |
| **256-bucket MSB Filter-Kruskal** | Pre-sized `Vec.with_capacity(m)` + range-shifted 256-bucket Filter-Kruskal + early exit (`uf.count == 1`) | Cut allocations `1,125 → 15` (`-98.7%`) and sped up 50K/250K MST by `~2.2×` |

### Act II — Learning to Speak Blood's Compiler Language

Once the algorithms matched C and Rust, profiling with `blood profile --prove` and `--asm` unlocked a second wave of pure-Blood wins (see [COMPILER_NOTES.md](COMPILER_NOTES.md) for the disassembly deep-dives):

| Step | What We Changed | Measured Impact |
|---|---|---|
| **Hoisted slice views & bounds** | Hoisted `.view_of_mut()` / `.slice_mut(0u64, n)` and sibling length guards out of hot loops across all 7 library packages | `-30.6% / -19.0%` on 1M build; `-15.6%` to `-26.9%` on `k=20`; raised `--prove` loop elimination to **`73.2%–97.4%`**; shrunk `dijkstra_run_into_m` `4.6 → 1.8 KiB` (`31 → 0` traps) |
| **Fast/slow path splitting** | Added `@cold grow`, `@inline(never) pull`, `@inline(always)` hot paths, and 2-compare axial hex expansion | Flipped `astar-radix` to **beat `clang -O3` (`1.08×` M2 Max, `1.03×` M3 Max) and Rust (`1.09×` / `1.15×`)** at `alloc=0` |
| **Eliminating redundant COW checks** | Hoisted `u.parent.view_of_mut()` once in `UnionFind.union` + `@inline(always)` `find_in_slice` | Removed 2M redundant `buf_cow` checks; flipped `union-find` from `0.83×` C / `0.92×` Rust to **`0.98×` C (tie) and `1.09×` Rust (`1.15×` Rust-chk)** |

### Act III — Parallelism, Zero-Copy FFI & Upgrading to `blood 0.0.25`

| Step | What We Changed | Measured Impact |
|---|---|---|
| **Opt-in parallel builder (`spatial_par`)** | 4-stage `std.tasks` pipeline (`caps: [.Scheduler]`, `0 std.Unsafe`): parallel bbox, fused 16-way Hilbert binning, parallel 28-bit LSD + SoA gather, `move` transfer | **`2.46×`** seq Blood (`1.83×` 1T C) on M2 Max, **`2.74×`** on M3 Max, **`3.40×`** on 18-core Broadwell; `97.4%` loop-proved |
| **Zero-copy SoA `bun:ffi`** | Added caller-owned prebuilt SoA exports (`ba_rtree_soa_layout`, `ba_rtree_build_soa`, `ba_rtree_knn_soa`) + strict validation + `out_status` | Eliminated per-call rebuilds across FFI: **`1.48×–1.84×`** faster than `flatbush@4.9.0` on batched `knn2048-line-1M-k100` across all 6 CPUs (`9/9 EXACT`) |
| **Upgrade `0.0.20 → 0.0.25`** | Zero-touch upgrade + 6-CPU ARM64/`x86_64` sweep | Fixed Linux `std.rt` LSan leak, fixed `0.0.20` PGO build regression (`full_pgo` now **`+15%–25%`** on all 6 CPUs), dropped traps `-26` to `-193` across all 4 release binaries |

### Act IV — Inline Stack Queues, Zero-Spill Kernel Splits & TSan Hardening

| Step | What We Changed | Measured Impact |
|---|---|---|
| **Zero-COW inline stack queues (`FlatRTree`)** | Added inline stack arrays (`[u64; 256]` for `search_into`/`collides`; `[u64; 104]`/`[f64; 104]`/`[u8; 104]` for `k=1` kNN; `[u64; 128]`/`[f64; 32]` for `k<=32`) with `@cold` heap fallbacks, O(1) single-pass `best_idx` child tracking, and `d2 == 0.0` early leaf exit (back-ported O(1) `best_idx` + `d2 == 0.0` to C and Rust peers too) | `FlatRTree.search_into` dropped to `frame=0B / 0 spills` and flipped to **beat `clang -O3` (`1.05×`, `2.15` vs. `2.26 ms`)**; `knn-into-uniform-1M-k1` dropped `1.95 → 1.89 ms`; `knn-into-line-1M-k20` dropped `17.38 → 16.32 ms` |
| **Zero-spill kernel splits (`GoalBoundsSWAR`, `HexFlowField`)** | Extracted dedicated `@inline(never)` slice kernels (`swar_bfs_grid4`/`8`/`hex6`, `hex_bfs_kernel`) with `@inline(always)` relax helpers, `[i16; 32]` stack bounds, and hoisted loop invariants | `swar_bfs_grid4` dropped `5,568 B / 60 spills → 1,088 B / 0 spills`, cutting **`goal-bounds-bake64` `+33%` (`53.61 → 40.21 ms`, allocs `14 → 10`, `0.59× → 0.79×` C, `1.00×` tie w/ `rust-chk`)**; `hex_bfs_kernel` shrank `1,632 B / 16 spills → 688 B / 0 spills` |
| **Stack histograms + TSan (`spatial_par`)** | Replaced 48 per-bucket heap `Vec<u32>` histograms with stack `[u32; 1024]` / `[u32; 512]` arrays and added `blood test --release --tsan spatial_par` to `scripts/verify_all.sh` | Cut parallel 1M R-Tree build below `10 ms` (**`9.85 ms`**, `2.43×` seq Blood, `1.85×` 1T C) and verified data-race-freedom under ThreadSanitizer on both `0.0.20` and `0.0.25` |

### Dead Ends We Tested and Reverted

Keeping failed experiments prevents future regressions and documents real hardware and compiler limits:

| Reverted Idea | Why It Lost |
|---|---|
| **Explicit `std.simd.f64x2` & `f64x4` `.bitmask()` in `FlatRTree`** | `f64x2` added `+3.90%` retired instructions and `+21.2%` `line k=100` `p99`; `f64x4` `.bitmask()` regressed NEON box search by `-26%` (`7.67 → 9.68 ms`) and `k=1` kNN by `-19%` (`1.51 → 1.80 ms`) (no native NEON `vmovmskpd` + per-load slice checks). |
| **Full 16-child insertion sort in `FlatRTree` kNN** | `+33%` slower on `100K` uniform `k=1` (`1.51 → 2.01 ms`) because upper levels prune 13+ children after the first leaf; O(1) `best_idx` tracking won on both uniform and clustered inputs. |
| **Bit-packed `[u32; 128]` queue in `FlatRTree.search_into`** | Slower (`8.46` vs. `6.90–7.67 ms`) than plain `[u64; 256]` stack arrays due to shift/mask overhead. |
| **Sequential 1024-bucket MSB Hilbert sort** | `+12.4% / +13.1%` slower (`18.65M → 40.84M` instructions from histogram clears). |
| **Quantized `f32` internal R-Tree bounds** | `+20.9% / +19.9%` slower builds; 1M internal nodes already fit M2 Max's 16 MiB L2. |
| **Rem's single-array Union-Find** | `+46.9%` slower (`3.99 → 5.86 ms`) than two-array path-halving + rank. |
| **Dropping 1-byte `on_stack` in `TarjanRunner`** | Eliminated 7 allocs but slowed dense back-edge reads vs. L1-resident `on_stack`. |
| **`UnionFind.find` explicit loop guards** | `+11.6%` slower (`4.13 → 4.61 ms`); explicit branches hurt tiny single-slice chases. |
| **`std.f64.max` in `FlatRTree.axis_d`** | `+48%` retired instructions on `0.0.20` (`@budget` blocked inlining; fixed upstream in `0.0.24`/`0.0.25`). |

---

## Part 2: Canonical M2 Max Benchmark Tables (`blood 0.0.25`)

All 6 receipts below ran **51 interleaved rounds** on **Apple M2 Max (`arm64-apple-darwin27.3.0`)** with 2,000-resample bootstrap 95% CIs, **100% `EXACT` full-slice FNV-1a checksum parity**, and **6/6 `canary_ok: true`** (`|drift| <= 5%`). Overlapping 95% CIs are strictly labeled *(tie)*. Primary Rust comparisons use unchecked `rustc -O -C panic=abort` (matching `@overflow(wrap)` hot loops); `rust-chk` (`-C overflow-checks=yes`) is shown secondarily.

### 2.1 Spatial R-Tree ([`rtree-paired.json`](bench/results/rtree-paired.json) — `canary +4.81%, ok=true`, `16/16 EXACT`)

*Persistent FTL-warmed `flatbush@4.9.0` peer (5 warmups + 51 rounds), hoisted Rust slices, matched O(1) best-child kNN in C & Rust, `CLOCK_UPTIME_RAW` C timer.*

| Scenario | Blood `326 KiB` | C SoA4 `33 KiB` | Rust `473 KiB` | Rust-chk `474 KiB` | `flatbush@4.9.0` | Blood / C | Blood / Rust | Blood / Peer |
|---|---:|---:|---:|---:|---:|---:|---:|---:|
| `build-uniform-1M` | **24.98 ms** `[24.79..25.51]` | 18.60 ms | 24.37 ms | 24.60 ms | 34.21 ms | 0.74× | 0.98× | **1.37×** FB |
| `build-line-1M` | **25.74 ms** `[25.56..26.02]` | 19.80 ms | 25.60 ms | 25.73 ms | 33.55 ms | 0.77× | 0.99× *(tie)* | **1.30×** FB |
| `search-into-uniform-100K` | **2.15 ms** `[2.08..2.21]` | 2.26 ms | 2.18 ms | 2.22 ms | — | **1.05×** | 1.02× *(tie)* | 1.03× *(tie)* chk |
| `search-into-line-100K` | 2.41 ms `[2.37..2.43]` | 2.21 ms | 2.29 ms | 2.29 ms | — | 0.92× | 0.95× | 0.95× chk |
| `knn-into-uniform-1M-k1` | 1.89 ms `[1.88..1.91]` | 1.70 ms | 1.67 ms | 1.68 ms | — | 0.90× | 0.88× | 0.89× chk |
| `knn-into-clustered-1M-k1` | 4.16 ms `[4.10..4.21]` | 3.76 ms | 3.66 ms | 3.70 ms | — | 0.90× | 0.88× | 0.89× chk |
| `knn-into-line-1M-k1` | 6.30 ms `[6.18..6.72]` | 5.85 ms | 5.47 ms | 5.31 ms | — | 0.93× | 0.87× | 0.84× chk |
| `knn-into-grid-1M-k1` | 1.70 ms `[1.64..1.84]` | 1.47 ms | 1.47 ms | 1.49 ms | — | 0.86× | 0.86× | 0.87× chk |
| `knn-into-uniform-1M-k20` | 5.29 ms `[5.07..5.43]` | 4.80 ms | 4.58 ms | 5.19 ms | — | 0.91× | 0.86× | 0.98× *(tie)* chk |
| `knn-into-line-1M-k20` | 16.32 ms `[16.21..16.45]` | 15.11 ms | 14.14 ms | 14.72 ms | — | 0.93× | 0.87× | 0.90× chk |
| `knn-into-uniform-1M-k100` | 14.03 ms `[13.92..14.08]` | 12.86 ms | 13.61 ms | 13.77 ms | — | 0.92× | 0.97× | 0.98× chk |
| `knn-into-clustered-1M-k100` | 16.10 ms `[16.02..16.15]` | 14.56 ms | 15.47 ms | 15.66 ms | — | 0.90× | 0.96× | 0.97× chk |
| `knn-into-line-1M-k100` | 33.02 ms `[32.61..34.15]` | 30.49 ms | 31.59 ms | 31.38 ms | — | 0.92× | 0.96× *(tie)* | 0.95× chk |
| `search-alloc-line-100K` | **10.75 ms** `[10.61..10.85]` | — | — | — | 50.99 ms | — | — | **4.74×** FB |
| `knn-alloc-line-1M-k100` | **34.35 ms** `[33.42..34.80]` | — | — | — | 54.14 ms | — | — | **1.58×** FB |
| `knn-alloc-uniform-1M-k100` | **14.90 ms** `[14.69..15.09]` | — | — | — | 20.78 ms | — | — | **1.39×** FB |

*With `--lto full` ([COMPILER_NOTES.md](COMPILER_NOTES.md#4-lto-and-2-stage-pgo-benchresultstoolchain-pgojson)), Blood `build-uniform-1M` drops from `25.36 ms` to **`20.27 ms`** (`1.25×` faster than `--lto thin`), and `--lto thin --pgo` cuts `knn-into-line-1M-k100` to **`32.64 ms`** (`1.06×`).*

### 2.2 Parallel R-Tree Build ([`rtree-par-paired.json`](bench/results/rtree-par-paired.json) — `canary -0.92%, ok=true`, `2/2 EXACT`)

*Multi-threaded `blood-par-mt` (`spatial_par`, `caps: [.Scheduler]`, `0 std.Unsafe`, TSan-verified) vs. single-threaded `blood-seq-1t` and `c-soa4-1t` (no OpenMP/pthreads C peer built).*

- **`build-uniform-1M`:** `blood-par-mt` **`9.85 ms [9.77..9.92]`** (`p99: 12.52 ms`) vs. `blood-seq-1t` `23.89 ms [23.71..24.28]` (**`2.43×`**) and `c-soa4-1t` `18.23 ms [17.97..18.60]` (**`1.85×`**).
- **`build-line-1M`:** `blood-par-mt` **`16.39 ms [16.05..16.99]`** (`p99: 33.48 ms`) vs. `blood-seq-1t` `26.88 ms [26.29..27.14]` (**`1.64×`**) and `c-soa4-1t` `20.37 ms [19.92..20.69]` (**`1.24×`**).

### 2.3 Search & Graph ([`algos-paired.json`](bench/results/algos-paired.json) — `canary +1.10%, ok=true`, `8/8 EXACT`, `copy=0`)

| Workload | Blood `245 KiB` | C `-O3 -flto` `33 KiB` | Rust `455 KiB` | Rust-chk `456 KiB` | Blood / C | Blood / Rust | Blood / Rust-chk | Allocs |
|---|---:|---:|---:|---:|---:|---:|---:|---:|
| `astar-radix` (`256×256` maze) | **0.42 ms** `[0.42..0.42]` | 0.45 ms | 0.46 ms | 0.49 ms | **1.08×** | **1.09×** | **1.16×** | `0` |
| `astar-heap` (4-ary heap) | **1.18 ms** `[1.17..1.20]` | 1.11 ms | 1.22 ms | 1.21 ms | 0.94× | **1.03×** | **1.02×** | `0` |
| `hex-bfs` (`r=128`, 49.5K cells) | 0.25 ms `[0.25..0.26]` | 0.15 ms | 0.21 ms | 0.21 ms | 0.60× | 0.82× | 0.84× | `0` |
| `hex-weighted` (`RadixHeap`) | 1.35 ms `[1.33..1.36]` | 0.91 ms | 1.04 ms | 1.06 ms | 0.68× | 0.77× | 0.78× | `0` |
| `union-find` (200K V, 500K ops) | **3.50 ms** `[3.43..3.57]` | 3.40 ms | 3.80 ms | 4.06 ms | 0.97× *(tie)* | **1.08×** | **1.16×** | `0` |
| `tarjan-scc` (50K V, 250K E)* | 2.05 ms `[2.01..2.10]` | 1.71 ms | 1.89 ms | 1.91 ms | 0.84× | 0.92× | 0.93× | `7` |
| `dijkstra` (50K V, 250K E)* | 3.99 ms `[3.90..4.23]` | 3.61 ms | 3.66 ms | 3.58 ms | 0.90× | 0.92× | 0.90× | `0` |
| `kruskal` (50K V, 250K E) | **2.72 ms** `[2.67..2.76]` | 2.20 ms | 2.77 ms | 2.88 ms | 0.81× | 1.02× *(tie)* | **1.06×** | `15` |

*\*Blood `dijkstra` and `tarjan-scc` validate CSR monotonicity (and per-edge `!is_finite(w) || w < 0.0` + path-sum overflow in Dijkstra) inside the timed library call.*

### 2.4 Grids, JPS+, SWAR, Louvain & Delaunay ([`wave4-paired.json`](bench/results/wave4-paired.json) — `canary +0.63%, ok=true`, `6/6 EXACT`, `copy=0`)

| Workload | Blood `261 KiB` | C `-O3 -flto` `50 KiB` | Rust `503 KiB` | Rust-chk `520 KiB` | Blood / C | Blood / Rust | Blood / Rust-chk | Allocs |
|---|---:|---:|---:|---:|---:|---:|---:|---:|
| `grid-edt` (`256×256`) | **1.00 ms** `[0.99..1.02]` | 0.96 ms | 1.02 ms | 1.03 ms | 0.95× | 1.01× *(tie)* | **1.03×** | `5` |
| `jps-plus-open` (`256×256`) | 40.5 ns `[40.5..40.6]` | 31.1 ns | 36.8 ns | 37.3 ns | 0.77× | 0.91× | 0.92× | `0` |
| `jps-plus-maze` (`256×256`) | 268.2 ns `[263.6..273.7]` | 235.3 ns | 223.3 ns | 238.5 ns | 0.88× | 0.83× | 0.89× | `0` |
| `goal-bounds-bake64` (`64×64`) | **40.21 ms** `[40.01..40.35]` | 31.83 ms | 38.96 ms | 40.13 ms | 0.79× | 0.97× | 1.00× *(tie)* | `10` |
| `louvain` (`2K V, ~25K E`) | 1.36 ms `[1.34..1.37]` | 1.20 ms | 1.27 ms | 1.26 ms | 0.89× | 0.93× | 0.93× | `28` |
| `delaunay` (`50K` pts)* | 12.24 ms `[12.16..12.29]` | 10.43 ms | 10.86 ms | 12.21 ms | 0.85× | 0.89× | 1.00× *(tie)* | `13` |

*\*Blood uses `std.bigint.BigInt` on the rare exact-predicate fallback branch; C and Rust peers use Shewchuk floating-point expansions.*

### 2.5 Zero-Copy Safe Blood `--emit cdylib` + `bun:ffi` ([`ffi-bench.json`](bench/results/ffi-bench.json) — `canary +3.99%, ok=true`, `9/9 EXACT`)

- **Shared library:** `ffi_spike/libblood_algos_ffi.dylib` (`234,773 B` / `229.3 KiB`, `caps: []`, `0 std.Unsafe`, explicit `out_status`, `_setjmp` trap code `9` recovery verified, `35.1 ns/call` noop slice boundary).
- **`build-uniform-1M`:** `blood-ffi` **`23.29 ms [22.82..23.63]`** vs. `flatbush@4.9.0` `33.27 ms [32.82..33.69]` (**`1.43×`**).
- **`knn2048-line-1M-k100-qonly`:** `blood-ffi-soa-batched-qonly` **`35.55 ms [35.07..36.21]`** (1 zero-alloc batched SoA call) vs. `flatbush-qonly-alloc` `52.53 ms [52.15..53.42]` (2,048 allocating `neighbors()` calls) (**`1.48×`**).
- **`build+knn2048-line-1M-k100`:** `blood-ffi-build+knn-batched` **`58.11 ms [57.01..59.06]`** vs. `flatbush-build+knn-alloc` `85.62 ms [84.65..87.18]` (**`1.47×`**).
- **`hex-bfs-r128` / `hex-weighted-r128`:** `0.38 ms` / `1.41 ms`.

### 2.6 Binary Sizes (`blood 0.0.25 --release --lto thin`, exact `stat`)

| Benchmark Suite | Blood macOS arm64 | Blood Linux `x86_64` | C (`-O3 -flto=thin`) | Rust (`-O -C panic=abort`) |
|---|---:|---:|---:|---:|
| R-Tree (`bench_rtree`) | **325.9 KiB** (`293.8 KiB` `full_pgo`) | **402.3 KiB** | 33.5 KiB (mac) / 32.6–36.6 KiB (lin) | 473.1 KiB (mac) / **2,178.9 KiB** (lin) |
| Search & Graph (`bench_algos`) | **245.2 KiB** (`213.1 KiB` `full_pgo`) | **314.3 KiB** | 33.3 KiB (mac) | 454.9 KiB (mac) |
| Grids / JPS+ / SWAR / Louvain / Delaunay (`bench_wave4`) | **261.3 KiB** | **334.3 KiB** | 49.9 KiB (mac) | 502.9 KiB (mac) |
| Parallel R-Tree (`bench_rtree_par`, `caps: [.Scheduler]`) | **440.5 KiB** | **570.4 KiB** | — | — |
| C ABI FFI (`libblood_algos_ffi.{dylib,so}`) | **229.3 KiB** | **214.1 KiB** | — | — |
