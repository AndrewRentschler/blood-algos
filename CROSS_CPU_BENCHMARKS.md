# Cross-CPU & Cross-ISA Benchmarks (`blood 0.0.25`)

Benchmarking a compiler on a single Apple Silicon laptop only tells half the story. Apple's huge 16 MiB L2 cache, ARM64 instruction set, unified memory, and Apple Clang 21 behave very differently from Intel desktop, mobile hybrid, and dual-socket Xeon server CPUs running Linux `x86_64`.

To see how **`blood 0.0.25`** (`#e480e909`) holds up in the real world, we ran our entire 51-round interleaved suite—unchanged, 100% safe Blood (`0` `std.Unsafe`)—across **6 distinct CPUs spanning 2 ISAs (ARM64 and x86_64) and 4 microarchitecture generations**.

All **38 raw JSON receipts** (`6` canonical M2 Max receipts in [`bench/results/`](bench/results/) and `32` cross-CPU receipts in [`bench/results/xcpu/`](bench/results/xcpu/)) are checked in verbatim so every number below is independently verifiable.

---

## What Changed When We Left Apple Silicon (4 Big Findings)

### 1. Bit-Exact Determinism Across ARM64 and x86_64
Every single 64-bit FNV-1a full-slice output checksum—**30/30 workloads** across R-Tree, search, graph, grid, and Delaunay suites, plus **9/9 `bun:ffi` exports** and `_setjmp` trap code `9` recovery—is **bit-for-bit identical across all 6 CPUs** and across Blood, C, Rust, and `flatbush@4.9.0`.

### 2. ARM64 Loves `--lto full`; Intel `x86_64` Loves `--pgo`
Running the exact same 4-profile LTO/PGO matrix on every CPU turned up our most surprising compiler result:

- On **Apple Silicon ARM64** (`M2 Max`, `M3 Max`), switching from `--lto thin` to `--lto full` alone makes `build-uniform-1M` **`15%–25%` faster** (`25.36 → 20.27 ms` on M2 Max; `20.68 → 18.02 ms` on M3 Max). Adding PGO on top moves the needle by `0%–1%`.
- On **all four Intel `x86_64` CPUs** (Broadwell, Kaby Lake, Alder Lake-P, Alder Lake-HX), `--lto full` yields **`1.00×` (`0%`)**, while **2-stage `--pgo` unlocks `+16%–22%` on `build-uniform-1M` AND `+4%–7%` on `knn-into-line-1M-k100`**.

Unlike `blood 0.0.20` (where mixed PGO regressed `build-uniform-1M` by `6%–8%`), `blood 0.0.25 --lto full --pgo` wins cleanly on every single CPU we tested.

### 3. Strong Linux `x86_64` Wins—and an Honest Allocator Caveat
Without any extra `--cpu` flag, `blood 0.0.25 build --release --lto thin` automatically emits **`1,189` native AVX2/FMA (`ymm`) instructions** in `bench_rtree` (`clang 18 -march=native`: `228–269`; `rustc -C target-cpu=native`: `1,199–1,709`). Its Linux ELF binaries are also **`5.4×` smaller than Rust** (`402.3 KiB` vs. `2.18 MiB` for `bench_rtree`, and `214.1 KiB` for `libblood_algos_ffi.so`).

On all four Linux `x86_64` hosts, safe Blood beats unchecked Rust on `build-uniform-1M` (`1.15×–1.19×`), `build-line-1M` (`1.15×–1.26×`), `knn-into-uniform-1M-k1` (`1.02×–1.18×`), `knn-into-uniform-1M-k20` (`1.05×–1.15×`), `tarjan-scc` (`1.06×–1.14×`), and `kruskal` (`1.24×–1.27×`). It also beats `clang 18` on `tarjan-scc` (`1.09×–1.15×`), `kruskal` (`1.06×–1.14×`), and `build-1M` on 3 of 4 x86_64 CPUs (`1.01×–1.16×`, and `1.12×` on Broadwell with PGO).

> [!IMPORTANT]
> **Linux peer fairness caveat:** On Ubuntu 24.04, C peers compile with distro `clang 18.1.3` linked against `glibc 2.39 malloc` (and Broadwell ran `rustc 1.84.1`), whereas macOS uses `Apple clang 21.0.0`. Blood's bundled allocator and newer LLVM backend contribute materially to its Linux build/graph wins over `clang 18`. Always read Linux `Blood / C` ratios with that toolchain gap in mind.

### 4. Hybrid Alder Lake Cores Split Parallel Scaling Two Ways
Our parallel 1M R-Tree builder (`spatial_par`, `std.tasks`) uses barrier-synchronized histogram and scatter stages, which makes it sensitive to straggler threads:

- On **`i9-12950HX` (`8P+8E`, 24 threads)**, pinning to **P-cores only (`0-15`)** beats running on all 24 threads (**`18.84 ms`** vs. `19.75 ms`) because the slower E-cores become barrier stragglers.
- On **`i9-12900H` (`6P+8E`, 20 threads)**, 6 P-cores alone leave DRAM bandwidth on the table, so **all 20 threads win** (**`21.50 ms`** vs. `22.84 ms`).

---

## Hardware Profiles, Peer Compilers & Canary Health

Every receipt runs a pre/post host canary (`|drift| <= 5%` required for `canary_ok: true`). All three non-green cross-CPU receipts are kept in the repository and flagged honestly below.

| Hardware Profile | CPU, Cache & Pinning | OS & Peer Compilers (`Blood 0.0.25` all hosts) | Verification & Canary Status |
|---|---|---|---|
| **Apple M2 Max** ([`bench/results/`](bench/results/)) | `8P+4E` (12c), 32 GiB RAM, 16 MiB L2 | macOS 27.3 · Apple clang 21.0.0 · rustc 1.88.0 · Bun 1.4.6 | `52/52` all 4 sanitizers + TSan · **6/6 green** (`-1.92%` to `+4.81%`) |
| **Apple M3 Max** ([`xcpu/m3max/`](bench/results/xcpu/m3max/)) | `12P+4E` (16c), 64 GiB RAM | macOS 27.2.1 · Apple clang 21.0.0 · rustc 1.99.0 · Bun 1.4.2 | `52/52` all 4 sanitizers · **6/6 green** (`-3.00%` to `+0.84%`) |
| **Intel Core i9-12900H** ([`xcpu/i9-12900h/`](bench/results/xcpu/i9-12900h/)) | Alder Lake-P `6P+8E` (20t), 24 MiB L3; 1T pinned to P-cores (`0-11`) | Ubuntu 24.04.5 container · clang 18.1.3 · rustc 1.101.0 · Bun 1.5.0 | `52/52` SCRUB/guard/ubsan* · **6/7 green** (`rtree` `-10.38%` FAIL — turbo cool-down) |
| **Intel Core i9-12950HX** ([`xcpu/i9-12950hx/`](bench/results/xcpu/i9-12950hx/)) | Alder Lake-HX `8P+8E` (24t), 30 MiB L3; 1T pinned to P-cores (`0-15`); **shared host (load ~4.1)** | Ubuntu 24.04.5 container · clang 18.1.3 · rustc 1.101.0 · Bun 1.5.0 | `52/52` SCRUB/guard/ubsan* · **6/7 green** (`rtree-par` all-core `-13.98%` FAIL; `par-pcores` `+0.08%` ok) |
| **Intel Core i5-7500** ([`xcpu/i5-7500/`](bench/results/xcpu/i5-7500/)) | Kaby Lake `4c/4t` (3.4–3.8 GHz), 6 MiB L3, dedicated idle host | Ubuntu 24.04.1 · clang 18.1.3 · rustc 1.101.0 · Bun 1.5.0 | `52/52` all 4 sanitizers (full LSan) · **6/6 green** (`-1.18%` to `+0.17%`) |
| **2× Xeon E5-2697 v4** ([`xcpu/broadwell/`](bench/results/xcpu/broadwell/)) | Broadwell-EP `18c/36t`/socket, 45 MiB L3/socket; pinned to Socket 1 (`numactl`), `schedutil` | Ubuntu 24.04.1 · clang 18.1.3 · **rustc 1.84.1** · Bun 1.5.0 | `52/52` all 4 sanitizers (full LSan) · **5/6 green** (`rtree-par` `-9.85%` FAIL — `schedutil` ring ramp) |

*\*Unprivileged containerd seccomp blocks `SYS_PTRACE` required by Linux LeakSanitizer under `--asan`. Full unsuppressed Linux `--asan` + LSan passed `52/52` on both bare-metal Ubuntu 24.04 hosts (`i5-7500`, `Xeon E5-2697 v4`) and GitHub Actions CI.*

> [!NOTE]
> **Reading `i9-12950HX` & M2 Max refresh:** Because the `i9-12950HX` host ran concurrent background services (`load_before ≈ 4.1`), its raw single-thread latencies are slower than the quieter `i9-12900H` (`load ≈ 1.7`). Interleaved peer ratios (`Blood / C`, `Blood / Rust`) remain valid because peers alternate every round. Separately, the M2 Max receipts in [`bench/results/`](bench/results/) include the latest Act IV inline stack-queue, zero-spill kernel split, and matched O(1) best-child kNN updates (`goal-bounds-bake64` improved `0.59× → 0.79×` C, `search-into-uniform-100K` `1.05×` C, `spatial_par` `9.85 ms`); the other five hosts in [`bench/results/xcpu/`](bench/results/xcpu/) hold the prior synchronized 6-CPU sweep snapshot.

---

## Reference Tables

### 1. Single-Thread Latency & Peer Speedups (`--lto thin`, `>1.00×` = Blood Faster)

| Benchmark | M2 Max | M3 Max | i9-12900H | i9-12950HX *(shared)* | i5-7500 | Xeon E5-2697 v4 |
|---|---|---|---|---|---|---|
| **`build-uniform-1M`** | `24.98 ms` (`0.74×` C / `0.98×` R / `1.37×` FB) | `20.78 ms` (`0.77×` C / **`1.09×` R** / `1.39×` FB) | `36.75 ms`† (**`1.05×` C** / **`1.18×` R** / `1.84×` FB) | `40.80 ms` (**`1.01×` C** / **`1.15×` R** / `1.80×` FB) | `67.28 ms` (**`1.13×` C** / **`1.17×` R** / `2.01×` FB) | `123.37 ms` (`0.96×` C / **`1.19×` R** / `1.56×` FB) |
| **`build-line-1M`** | `25.74 ms` (`0.77×` C / `0.99×` R) | `21.26 ms` (`0.77×` C / **`1.10×` R**) | `36.25 ms`† (**`1.05×` C** / **`1.18×` R**) | `40.02 ms` (**`1.03×` C** / **`1.15×` R**) | `52.86 ms` (**`1.16×` C** / **`1.22×` R**) | `96.77 ms` (`0.96×` C / **`1.26×` R**) |
| **`search-into-uniform-100K`** | `2.15 ms` (**`1.05×` C** / `1.02×` R) | `1.74 ms` (**`1.04×` C** / **`1.06×` R**) | `1.85 ms`† (**`1.05×` C** / **`1.04×` R**) | `2.30 ms` (**`1.03×` C** / **`1.03×` R**) | `3.37 ms` (`0.86×` C / `0.97×` R) | `4.94 ms` (`0.94×` C / `0.98×` R) |
| **`knn-into-uniform-1M-k1`** | `1.89 ms` (`0.90×` C / `0.88×` R) | `1.65 ms` (`0.90×` C / `0.91×` R) | `1.64 ms`† (`0.98×` C / **`1.18×` R**) | `2.09 ms` (`0.96×` C / **`1.17×` R**) | `3.11 ms` (`0.93×` C / **`1.03×` R**) | `4.14 ms` (`0.92×` C / **`1.02×` R**) |
| **`knn-into-uniform-1M-k20`** | `5.29 ms` (`0.91×` C / `0.86×` R) | `4.32 ms` (`0.93×` C / `0.96×` R) | `5.55 ms`† (`0.93×` C / **`1.10×` R**) | `5.28 ms` (`0.96×` C / **`1.15×` R**) | `7.72 ms` (`0.92×` C / **`1.09×` R**) | `10.22 ms` (`0.94×` C / **`1.05×` R**) |
| **`knn-into-line-1M-k100`** | `33.02 ms` (`0.92×` C / `0.96×` R) | `27.84 ms` (`0.95×` C / `0.99×` R) | `30.62 ms`† (`0.94×` C / `1.01×` R) | `35.50 ms` (`0.92×` C / **`1.03×` R**) | `46.09 ms` (`0.89×` C / `1.00×` R) | `69.58 ms` (`0.88×` C / **`1.02×` R**) |
| **`astar-radix`** | `0.42 ms` (**`1.08×` C** / **`1.09×` R**) | `0.36 ms` (**`1.03×` C** / **`1.15×` R**) | `0.36 ms` (`0.97×` C / `0.93×` R) | `0.94 ms` (`0.98×` C / `0.94×` R) | `0.87 ms` (`0.82×` C / `0.84×` R) | `1.16 ms` (`0.92×` C / `0.90×` R) |
| **`astar-heap`** | `1.18 ms` (`0.94×` C / **`1.03×` R**) | `0.98 ms` (`0.93×` C / **`1.02×` R**) | `1.04 ms` (`0.96×` C / **`1.06×` R**) | `2.51 ms` (`0.91×` C / `0.94×` R) | `1.99 ms` (`0.94×` C / **`1.04×` R**) | `3.10 ms` (`0.88×` C / **`1.02×` R**) |
| **`union-find`** | `3.50 ms` (`0.97×` C / **`1.08×` R**) | `3.17 ms` (`0.93×` C / `1.00×` R) | `3.16 ms` (`0.89×` C / `0.99×` R / **`1.17×` Rchk**) | `3.99 ms` (`0.89×` C / `0.99×` R / **`1.16×` Rchk**) | `6.25 ms` (`0.82×` C / `0.94×` R / **`1.11×` Rchk**) | `10.15 ms` (`0.84×` C / **`1.15×` R**) |
| **`tarjan-scc`** | `2.05 ms` (`0.84×` C / `0.92×` R) | `1.99 ms` (`0.96×` C / `0.94×` R) | `2.18 ms` (**`1.10×` C** / **`1.06×` R**) | `2.73 ms` (**`1.15×` C** / **`1.10×` R**) | `3.71 ms` (**`1.09×` C** / **`1.10×` R**) | `6.13 ms` (**`1.09×` C** / **`1.14×` R**) |
| **`dijkstra`** | `3.99 ms` (`0.90×` C / `0.92×` R) | `3.79 ms` (`0.91×` C / `0.89×` R) | `4.28 ms` (`0.87×` C / `0.89×` R) | `5.34 ms` (`0.87×` C / `0.89×` R) | `7.05 ms` (`0.89×` C / `0.94×` R) | `13.23 ms` (`0.88×` C / `0.91×` R) |
| **`kruskal`** | `2.72 ms` (`0.81×` C / `1.02×` R) | `2.53 ms` (`0.80×` C / `0.99×` R) | `2.89 ms` (**`1.14×` C** / **`1.27×` R**) | `3.58 ms` (**`1.10×` C** / **`1.25×` R**) | `5.24 ms` (**`1.06×` C** / **`1.26×` R**) | `8.12 ms` (**`1.06×` C** / **`1.24×` R**) |
| **`grid-edt`** | `1.00 ms` (`0.95×` C / `1.01×` R) | `0.84 ms` (`0.91×` C / **`1.02×` R**) | `0.98 ms` (`0.99×` C / `0.86×` R) | `2.40 ms` (**`1.07×` C** / `0.86×` R) | `1.47 ms` (`0.92×` C / `0.92×` R) | `2.02 ms` (`0.98×` C / `0.96×` R) |
| **`delaunay`** | `12.24 ms` (`0.85×` C / `0.89×` R / `1.00×` Rchk) | `9.97 ms` (`0.87×` C / `0.92×` R / **`1.03×` Rchk**) | `13.35 ms` (`0.81×` C / `0.96×` R / **`1.10×` Rchk**) | `16.04 ms` (`0.83×` C / `0.96×` R / **`1.10×` Rchk**) | `23.12 ms` (`0.75×` C / `0.86×` R) | `37.58 ms` (`0.80×` C / `0.89×` R) |
| **`hex-bfs` / `goal-bounds-bake64`** *(losses)* | `0.60×` / `0.79×` C | `0.64×` / `0.65×` C | `0.60×` / `0.72×` C | `0.61×` / `0.74×` C | `0.66×` / `0.65×` C | `0.56×` / `0.75×` C |

*†`rtree-i9-12900h.json` recorded `-10.38%` canary drift (`canary_ok: false`, Intel turbo cool-down); all other 5 R-Tree receipts passed `canary_ok: true`.*

### 2. LTO and 2-Stage PGO Matrix (`6/6` Green Canaries)

| Host (ISA) | `build-uniform-1M`: `thin` | `--lto full` | `--lto thin --pgo` | `--lto full --pgo` | `knn-into-line-1M-k100`: `thin` → `full_pgo` |
|---|---:|---:|---:|---:|---|
| **M2 Max** (`arm64`) | `25.36 ms` | **`20.27 ms` (`1.25×`)** | `22.30 ms` (`1.14×`) | **`20.59 ms` (`1.23×`)** | `34.62 → 34.21 ms` (`1.01×`; `thin_pgo` **`32.64 ms`, `1.06×`**) |
| **M3 Max** (`arm64`) | `20.68 ms` | **`18.02 ms` (`1.15×`)** | `20.71 ms` (`1.00×`) | **`17.97 ms` (`1.15×`)** | `27.83 → 27.59 ms` (`1.01×`; `thin_pgo` `27.17 ms`, `1.02×`) |
| **i9-12950HX** (`x86_64`) | `41.12 ms` | `41.24 ms` (`1.00×`) | **`33.94 ms` (`1.21×`)** | **`33.70 ms` (`1.22×`)** | `37.30 → 35.70 ms` (**`1.04×`**) |
| **i9-12900H** (`x86_64`) | `37.00 ms` | `37.17 ms` (`1.00×`) | **`31.55 ms` (`1.17×`)** | **`31.45 ms` (`1.18×`)** | `29.91 → 28.53 ms` (**`1.05×`**) |
| **i5-7500** (`x86_64`) | `67.37 ms` | `67.25 ms` (`1.00×`) | **`58.10 ms` (`1.16×`)** | **`58.07 ms` (`1.16×`)** | `46.09 → 43.58 ms` (**`1.06×`**) |
| **Xeon E5-2697 v4** (`x86_64`) | `124.81 ms` | `124.97 ms` (`1.00×`) | **`106.24 ms` (`1.17×`)** | **`106.12 ms` (`1.18×`)** | `69.69 → 65.08 ms` (**`1.07×`**) |

### 3. Parallel 1M R-Tree Build (`spatial_par`, `caps: [.Scheduler]`, `0 std.Unsafe`)

| Host | Topology | `blood-par-mt` (all cores) | `blood-par-mt` (P-cores only) | `blood-seq-1t` | `c-soa4-1t` | Canary |
|---|---|---:|---:|---:|---:|---|
| **M3 Max** | `12P+4E` | **`7.52 ms` (`2.74×` seq / `2.11×` C)** | — | `20.61 ms` | `15.86 ms` | `-0.89%` (`ok`) |
| **M2 Max** | `8P+4E` | **`9.85 ms` (`2.43×` seq / `1.85×` C)** | — | `23.89 ms` | `18.23 ms` | `-0.92%` (`ok`) |
| **i9-12950HX** | `8P+8E` (24t) | `19.75 ms` (`2.11×` seq) | **`18.84 ms` (`2.21×` seq)** | `41.67 ms` | `42.02 ms` | all `-13.98%` FAIL / **P-cores `+0.08%` (`ok`)** |
| **i9-12900H** | `6P+8E` (20t) | **`21.50 ms` (`1.73×` seq / `1.80×` C)** | `22.84 ms` (`1.63×` seq) | `37.12 ms` | `38.76 ms` | all `+1.62%` (`ok`) / P-cores `-2.61%` (`ok`) |
| **i5-7500** | `4c/4t` | **`30.13 ms` (`2.24×` seq / `2.54×` C)** | — | `67.42 ms` | `76.46 ms` | `-0.15%` (`ok`) |
| **Xeon E5-2697 v4** | `18c/36t` (1 socket) | **`36.47 ms` (`3.40×` seq / `3.27×` C)** | — | `124.14 ms` | `119.35 ms` | `-9.85%` FAIL (`schedutil` ring ramp) |

### 4. Zero-Unsafe `bun:ffi` Bridge (`9/9 EXACT` + Trap Code `9` Everywhere, `6/6` Green Canaries)

| Host | Shared Lib Size | Noop Slice Call | Batched SoA `knn2048` vs `flatbush` | `build+knn2048` vs `flatbush` | Canary |
|---|---:|---:|---:|---:|---|
| **M2 Max** | `229.3 KiB` (`.dylib`) | **`35.1 ns`** | `35.55` vs `52.53 ms` (**`1.48×`**) | `58.11` vs `85.62 ms` (**`1.47×`**) | `+3.99%` (`ok`) |
| **M3 Max** | `229.3 KiB` (`.dylib`) | `41.6 ns` | `29.80` vs `46.51 ms` (**`1.56×`**) | `49.30` vs `75.56 ms` (**`1.53×`**) | `-0.59%` (`ok`) |
| **i9-12900H** | `214.1 KiB` (`.so`) | `40.7 ns` | `34.92` vs `64.23 ms` (**`1.84×`**) | `86.38` vs `135.03 ms` (**`1.56×`**) | `-0.89%` (`ok`) |
| **i9-12950HX** | `214.1 KiB` (`.so`) | `48.7 ns` | `38.91` vs `71.09 ms` (**`1.83×`**) | `91.76` vs `144.71 ms` (**`1.58×`**) | `+3.27%` (`ok`) |
| **i5-7500** | `214.1 KiB` (`.so`) | `74.1 ns` | `50.87` vs `92.33 ms` (**`1.81×`**) | `119.30` vs `210.77 ms` (**`1.77×`**) | `+0.11%` (`ok`) |
| **Xeon E5-2697 v4** | `214.1 KiB` (`.so`) | `122.3 ns` | `73.81` vs `125.12 ms` (**`1.70×`**) | `188.86` vs `288.18 ms` (**`1.53×`**) | `-4.56%` (`ok`) |
