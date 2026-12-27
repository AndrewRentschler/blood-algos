# Cross-CPU & Cross-ISA Benchmarks (`blood 0.0.25`)

Apples-to-apples **51-round interleaved** benchmark sweep of **100% safe Blood (`blood 0.0.25`, store vintage `#e480e909`)** across **6 distinct CPUs spanning 2 ISAs (ARM64 + x86_64) and 4 Intel/Apple microarchitecture generations** against matched **`clang -O3 -flto=thin`**, **`rustc -O -C panic=abort`** (unchecked primary peer + `-C overflow-checks=yes` secondary), and FTL-warmed **`flatbush@4.9.0`**.

All **38 raw JSON receipts** (`6` canonical Apple M2 Max receipts in [`bench/results/`](bench/results/) + `32` additional receipts in [`bench/results/xcpu/`](bench/results/xcpu/)) are included verbatim so every median, 95% bootstrap CI, p99 tail, checksum, and canary drift can be verified programmatically.

---

## 1. Headline Findings Across 6 CPUs

1. **30/30 Bit-Exact Cross-ISA Determinism (ARM64 + x86_64):** Every 64-bit FNV-1a full-slice output checksum (`16/16` R-Tree, `8/8` Search/Graph, `6/6` Grids/JPS+/SWAR/Louvain/Delaunay, plus `9/9` `bun:ffi` + `_setjmp` trap isolation) is **bit-for-bit identical across all 6 CPUs** and across Blood, C, Rust, and `flatbush@4.9.0`.
2. **Inverse LTO vs. PGO Behavior Between ARM64 and x86_64:**
   - On **Apple Silicon ARM64** (`M2 Max`, `M3 Max`), `--lto full` alone unlocks **`+15%–24%`** on `build-uniform-1M` (`24.28 → 19.55 ms`, `20.68 → 18.02 ms`), and adding PGO adds `0%–1%`.
   - On **all 4 Intel `x86_64` CPUs**, `--lto full` yields **`1.00×` (`0%`)**, whereas **2-stage `--pgo` unlocks `+16%–22%` on `build-uniform-1M` AND `+4%–7%` on `knn-into-line-1M-k100`** across every generation (Broadwell, Kaby Lake, Alder Lake-P, Alder Lake-HX).
3. **Native x86_64 AVX2/FMA Emission & `5.4×` Smaller Linux ELF Binaries Than Rust:** Without any extra CPU flag, `blood build --release --lto thin` automatically emits **`1,189` AVX2/FMA/`ymm` instructions** in `bench_rtree` (`clang 18 -march=native`: `228–269`; `rustc -C target-cpu=native`: `1,199–1,709`). On Linux `x86_64`, Blood's `bench_rtree` ELF binary is **`402.3 KiB` (`411,992 B`)** vs. Rust's **`2.18 MiB` (`2,231,248 B`)** (**`5.4×` smaller**), and `libblood_algos_ffi.so` is **`214.1 KiB` (`219,248 B`)**.
4. **Broad Linux `x86_64` Wins Over `clang 18` & Unchecked Rust:** Across all 4 Linux `x86_64` CPUs, safe Blood (`--lto thin`) beats unchecked Rust on **`build-uniform-1M` (`1.15×–1.19×`)**, **`build-line-1M` (`1.15×–1.26×`)**, **`knn-into-uniform-1M-k1` (`1.02×–1.18×`)**, **`knn-into-uniform-1M-k20` (`1.05×–1.15×`)**, **`tarjan-scc` (`1.06×–1.14×`)**, and **`kruskal` (`1.24×–1.27×`)**—and beats `clang 18 -O3 -march=native` on `tarjan-scc` (`1.09×–1.15×`), `kruskal` (`1.06×–1.14×`), and `build-1M` on 3 of 4 x86_64 CPUs (`1.01×–1.16×`, and `1.12×` on Broadwell once PGO is enabled).
   - *Fairness note:* On Linux Ubuntu 24.04, C peers compile with distro `clang 18.1.3` + `glibc 2.39 malloc` (and Broadwell uses `rustc 1.84.1`), whereas macOS uses `Apple clang 21.0.0`. Blood's bundled allocator and newer LLVM backend contribute materially to the Linux allocation/build/graph wins; exact per-host compiler versions are listed below.

---

## 2. Test Hardware, Compiler Versions & Canary Disclosures

| Hardware Profile | CPU / Cache / Pinning | OS & Peer Compilers (`Blood 0.0.25` all hosts) | Test Suite & Canary Health (`|drift| <= 5%`) |
|---|---|---|---|
| **Apple M2 Max** (`bench/results/*.json`) | `8P+4E` (12c), 32 GiB RAM, 16 MiB L2 | macOS 27.3 · Apple clang 21.0.0 · rustc 1.88.0 · Bun 1.4.6 | `52/52` all 4 sanitizers · **6/6 green** (`-3.14%` to `+4.06%`) |
| **Apple M3 Max** (`xcpu/m3max/`) | `12P+4E` (16c), 64 GiB RAM | macOS 27.2.1 · Apple clang 21.0.0 · rustc 1.99.0 · Bun 1.4.2 | `52/52` all 4 sanitizers · **6/6 green** (`-3.00%` to `+0.84%`) |
| **Intel Core i9-12900H** (`xcpu/i9-12900h/`) | Alder Lake-P `6P+8E` (20t), 24 MiB L3; 1T pinned to P-cores (`0-11`) | Ubuntu 24.04.5 container · clang 18.1.3 · rustc 1.101.0 · Bun 1.5.0 | `52/52` SCRUB/guard/ubsan* · **6/7 green** (`rtree` `-10.38%` FAIL — turbo cool-down) |
| **Intel Core i9-12950HX** (`xcpu/i9-12950hx/`) | Alder Lake-HX `8P+8E` (24t), 30 MiB L3; 1T pinned to P-cores (`0-15`); **shared host (load ~4.1)** | Ubuntu 24.04.5 container · clang 18.1.3 · rustc 1.101.0 · Bun 1.5.0 | `52/52` SCRUB/guard/ubsan* · **6/7 green** (`rtree-par` all-core `-13.98%` FAIL; `par-pcores` `+0.08%` ok) |
| **Intel Core i5-7500** (`xcpu/i5-7500/`) | Kaby Lake `4c/4t` (3.4–3.8 GHz), 6 MiB L3, dedicated idle host | Ubuntu 24.04.1 · clang 18.1.3 · rustc 1.101.0 · Bun 1.5.0 | `52/52` all 4 sanitizers (full LSan) · **6/6 green** (`-1.18%` to `+0.17%`) |
| **2× Xeon E5-2697 v4** (`xcpu/broadwell/`) | Broadwell-EP `18c/36t` per socket, 45 MiB L3/socket; pinned `numactl --cpunodebind=1 --membind=1`, `schedutil` | Ubuntu 24.04.1 · clang 18.1.3 · **rustc 1.84.1** · Bun 1.5.0 | `52/52` all 4 sanitizers (full LSan) · **5/6 green** (`rtree-par` `-9.85%` FAIL — `schedutil` ring ramp) |

*\*Unprivileged containerd seccomp blocks `SYS_PTRACE` required by Linux LeakSanitizer under `--asan`; bare-metal Linux `--asan` + unsuppressed LSan passed `52/52` on both Ubuntu 24.04 bare-metal hosts (`i5-7500`, `Xeon E5-2697 v4`) and GitHub Actions CI.*

> **Reading note on `i9-12950HX`:** Because the `i9-12950HX` machine ran concurrent background services (`load_before ≈ 4.1`), its absolute single-thread latencies are slower than the quieter `i9-12900H` (`load ≈ 1.7`). Interleaved peer ratios (`Blood / C`, `Blood / Rust`) remain valid because peers alternate inside each round; absolute single-thread scaling across generations is best read from `M2 Max`, `M3 Max`, `i9-12900H`, `i5-7500`, and `Xeon E5-2697 v4`.

---

## 3. Single-Thread Latency & Peer Speedups (`Blood 0.0.25 --lto thin`, `>1.00×` = Blood Faster)

| Benchmark | M2 Max | M3 Max | i9-12900H | i9-12950HX *(shared)* | i5-7500 | Xeon E5-2697 v4 |
|---|---|---|---|---|---|---|
| **`build-uniform-1M`** | `24.45 ms` (`0.75×` C / `1.01×` R / `1.40×` FB) | `20.78 ms` (`0.77×` C / **`1.09×` R** / `1.39×` FB) | `36.75 ms`† (**`1.05×` C** / **`1.18×` R** / `1.84×` FB) | `40.80 ms` (**`1.01×` C** / **`1.15×` R** / `1.80×` FB) | `67.28 ms` (**`1.13×` C** / **`1.17×` R** / `2.01×` FB) | `123.37 ms` (`0.96×` C / **`1.19×` R** / `1.56×` FB) |
| **`build-line-1M`** | `24.93 ms` (`0.74×` C / `0.98×` R) | `21.26 ms` (`0.77×` C / **`1.10×` R**) | `36.25 ms`† (**`1.05×` C** / **`1.18×` R**) | `40.02 ms` (**`1.03×` C** / **`1.15×` R**) | `52.86 ms` (**`1.16×` C** / **`1.22×` R**) | `96.77 ms` (`0.96×` C / **`1.26×` R**) |
| **`search-into-uniform-100K`** | `2.05 ms` (`1.02×` C / `1.04×` R) | `1.74 ms` (**`1.04×` C** / **`1.06×` R**) | `1.85 ms`† (**`1.05×` C** / **`1.04×` R**) | `2.30 ms` (**`1.03×` C** / **`1.03×` R**) | `3.37 ms` (`0.86×` C / `0.97×` R) | `4.94 ms` (`0.94×` C / `0.98×` R) |
| **`knn-into-uniform-1M-k1`** | `1.95 ms` (`0.99×` C / `0.95×` R) | `1.65 ms` (`0.90×` C / `0.91×` R) | `1.64 ms`† (`0.98×` C / **`1.18×` R**) | `2.09 ms` (`0.96×` C / **`1.17×` R**) | `3.11 ms` (`0.93×` C / **`1.03×` R**) | `4.14 ms` (`0.92×` C / **`1.02×` R**) |
| **`knn-into-uniform-1M-k20`** | `5.16 ms` (`0.97×` C / `0.93×` R) | `4.32 ms` (`0.93×` C / `0.96×` R) | `5.55 ms`† (`0.93×` C / **`1.10×` R**) | `5.28 ms` (`0.96×` C / **`1.15×` R**) | `7.72 ms` (`0.92×` C / **`1.09×` R**) | `10.22 ms` (`0.94×` C / **`1.05×` R**) |
| **`knn-into-line-1M-k100`** | `32.82 ms` (`0.92×` C / `0.96×` R) | `27.84 ms` (`0.95×` C / `0.99×` R) | `30.62 ms`† (`0.94×` C / `1.01×` R) | `35.50 ms` (`0.92×` C / **`1.03×` R**) | `46.09 ms` (`0.89×` C / `1.00×` R) | `69.58 ms` (`0.88×` C / **`1.02×` R**) |
| **`astar-radix`** | `0.42 ms` (**`1.08×` C** / **`1.09×` R**) | `0.36 ms` (**`1.03×` C** / **`1.15×` R**) | `0.36 ms` (`0.97×` C / `0.93×` R) | `0.94 ms` (`0.98×` C / `0.94×` R) | `0.87 ms` (`0.82×` C / `0.84×` R) | `1.16 ms` (`0.92×` C / `0.90×` R) |
| **`astar-heap`** | `1.18 ms` (`0.92×` C / **`1.03×` R**) | `0.98 ms` (`0.93×` C / **`1.02×` R**) | `1.04 ms` (`0.96×` C / **`1.06×` R**) | `2.51 ms` (`0.91×` C / `0.94×` R) | `1.99 ms` (`0.94×` C / **`1.04×` R**) | `3.10 ms` (`0.88×` C / **`1.02×` R**) |
| **`union-find`** | `3.32 ms` (`0.98×` C / **`1.09×` R**) | `3.17 ms` (`0.93×` C / `1.00×` R) | `3.16 ms` (`0.89×` C / `0.99×` R / **`1.17×` Rchk**) | `3.99 ms` (`0.89×` C / `0.99×` R / **`1.16×` Rchk**) | `6.25 ms` (`0.82×` C / `0.94×` R / **`1.11×` Rchk**) | `10.15 ms` (`0.84×` C / **`1.15×` R**) |
| **`tarjan-scc`** | `1.98 ms` (`0.83×` C / `0.92×` R) | `1.99 ms` (`0.96×` C / `0.94×` R) | `2.18 ms` (**`1.10×` C** / **`1.06×` R**) | `2.73 ms` (**`1.15×` C** / **`1.10×` R**) | `3.71 ms` (**`1.09×` C** / **`1.10×` R**) | `6.13 ms` (**`1.09×` C** / **`1.14×` R**) |
| **`dijkstra`** | `3.80 ms` (`0.93×` C / `0.92×` R) | `3.79 ms` (`0.91×` C / `0.89×` R) | `4.28 ms` (`0.87×` C / `0.89×` R) | `5.34 ms` (`0.87×` C / `0.89×` R) | `7.05 ms` (`0.89×` C / `0.94×` R) | `13.23 ms` (`0.88×` C / `0.91×` R) |
| **`kruskal`** | `2.69 ms` (`0.81×` C / **`1.02×` R**) | `2.53 ms` (`0.80×` C / `0.99×` R) | `2.89 ms` (**`1.14×` C** / **`1.27×` R**) | `3.58 ms` (**`1.10×` C** / **`1.25×` R**) | `5.24 ms` (**`1.06×` C** / **`1.26×` R**) | `8.12 ms` (**`1.06×` C** / **`1.24×` R**) |
| **`grid-edt`** | `1.01 ms` (`0.96×` C / **`1.02×` R**) | `0.84 ms` (`0.91×` C / **`1.02×` R**) | `0.98 ms` (`0.99×` C / `0.86×` R) | `2.40 ms` (**`1.07×` C** / `0.86×` R) | `1.47 ms` (`0.92×` C / `0.92×` R) | `2.02 ms` (`0.98×` C / `0.96×` R) |
| **`delaunay`** | `12.29 ms` (`0.85×` C / `0.88×` R / `1.00×` Rchk) | `9.97 ms` (`0.87×` C / `0.92×` R / **`1.03×` Rchk**) | `13.35 ms` (`0.81×` C / `0.96×` R / **`1.10×` Rchk**) | `16.04 ms` (`0.83×` C / `0.96×` R / **`1.10×` Rchk**) | `23.12 ms` (`0.75×` C / `0.86×` R) | `37.58 ms` (`0.80×` C / `0.89×` R) |
| **`hex-bfs` / `goal-bounds-bake64`** *(losses)* | `0.62×` / `0.59×` C | `0.64×` / `0.65×` C | `0.60×` / `0.72×` C | `0.61×` / `0.74×` C | `0.66×` / `0.65×` C | `0.56×` / `0.75×` C |

*†`rtree-i9-12900h.json` recorded `-10.38%` canary drift (`canary_ok: false`, Intel turbo cool-down); all other 5 R-Tree receipts passed `canary_ok: true`.*

---

## 4. LTO & 2-Stage PGO Across ARM64 vs. x86_64 (`6/6` Green Canaries)

| Host (ISA) | `build-uniform-1M`: `thin` | `--lto full` | `--lto thin --pgo` | `--lto full --pgo` | `knn-into-line-1M-k100`: `thin` → `full_pgo` |
|---|---:|---:|---:|---:|---|
| **M2 Max** (`arm64`) | `24.28 ms` | **`19.55 ms` (`1.24×`)** | `21.76 ms` (`1.12×`) | **`19.46 ms` (`1.25×`)** | `32.90 → 32.59 ms` (`1.01×`; `thin_pgo` **`31.33 ms`, `1.05×`**) |
| **M3 Max** (`arm64`) | `20.68 ms` | **`18.02 ms` (`1.15×`)** | `20.71 ms` (`1.00×`) | **`17.97 ms` (`1.15×`)** | `27.83 → 27.59 ms` (`1.01×`; `thin_pgo` `27.17 ms`, `1.02×`) |
| **i9-12950HX** (`x86_64`) | `41.12 ms` | `41.24 ms` (`1.00×`) | **`33.94 ms` (`1.21×`)** | **`33.70 ms` (`1.22×`)** | `37.30 → 35.70 ms` (**`1.04×`**) |
| **i9-12900H** (`x86_64`) | `37.00 ms` | `37.17 ms` (`1.00×`) | **`31.55 ms` (`1.17×`)** | **`31.45 ms` (`1.18×`)** | `29.91 → 28.53 ms` (**`1.05×`**) |
| **i5-7500** (`x86_64`) | `67.37 ms` | `67.25 ms` (`1.00×`) | **`58.10 ms` (`1.16×`)** | **`58.07 ms` (`1.16×`)** | `46.09 → 43.58 ms` (**`1.06×`**) |
| **Xeon E5-2697 v4** (`x86_64`) | `124.81 ms` | `124.97 ms` (`1.00×`) | **`106.24 ms` (`1.17×`)** | **`106.12 ms` (`1.18×`)** | `69.69 → 65.08 ms` (**`1.07×`**) |

Notice that on **`blood 0.0.25`** (unlike `0.0.20`, where mixed PGO regressed `build-uniform-1M` by `6%–8%`), `--lto full --pgo` delivers a **consistent `+15%–25%` build win across all 6 CPUs** with zero `build-uniform-1M` regression—and on x86_64, `full_pgo` pushes `build-uniform-1M` ahead of `clang 18 -O3 -march=native` on all 4 Intel CPUs (`1.12×` on Broadwell, `1.22×–1.31×` on Alder Lake & Kaby Lake).

---

## 5. Parallel `spatial_par` Scaling & Zero-Unsafe `bun:ffi` (`6` CPUs)

### Parallel 1M R-Tree Build (`build-uniform-1M`, `caps: [.Scheduler]`, `0 std.Unsafe`)

| Host | Topology | `blood-par-mt` (all cores) | `blood-par-mt` (P-cores only) | `blood-seq-1t` | `c-soa4-1t` | Canary |
|---|---|---:|---:|---:|---:|---|
| **M3 Max** | `12P+4E` | **`7.52 ms` (`2.74×` seq / `2.11×` C)** | — | `20.61 ms` | `15.86 ms` | `-0.89%` (`ok`) |
| **M2 Max** | `8P+4E` | **`10.17 ms` (`2.46×` seq / `1.83×` C)** | — | `25.00 ms` | `18.58 ms` | `+4.06%` (`ok`) |
| **i9-12950HX** | `8P+8E` (24t) | `19.75 ms` (`2.11×` seq) | **`18.84 ms` (`2.21×` seq)** | `41.67 ms` | `42.02 ms` | all `-13.98%` FAIL / **P-cores `+0.08%` (`ok`)** |
| **i9-12900H** | `6P+8E` (20t) | **`21.50 ms` (`1.73×` seq / `1.80×` C)** | `22.84 ms` (`1.63×` seq) | `37.12 ms` | `38.76 ms` | all `+1.62%` (`ok`) / P-cores `-2.61%` (`ok`) |
| **i5-7500** | `4c/4t` | **`30.13 ms` (`2.24×` seq / `2.54×` C)** | — | `67.42 ms` | `76.46 ms` | `-0.15%` (`ok`) |
| **Xeon E5-2697 v4** | `18c/36t` (1 socket) | **`36.47 ms` (`3.40×` seq / `3.27×` C)** | — | `124.14 ms` | `119.35 ms` | `-9.85%` FAIL (`schedutil` ring ramp) |

*Hybrid Alder Lake takeaway:* On `8P+8E` (`i9-12950HX`), pinning `spatial_par` to P-cores only (`0-15`) beats all-24-thread execution (`18.84` vs `19.75 ms`) because E-cores act as barrier stragglers in the parallel histogram/scatter stages; on `6P+8E` (`i9-12900H`), 6 P-cores alone leave memory bandwidth unused so all 20 threads win (`21.50` vs `22.84 ms`).

### Zero-Unsafe `bun:ffi` Bridge (`9/9 EXACT` + Trap Code `9` Isolation Everywhere, `6/6` Green Canaries)

| Host | Shared Lib Size | Noop Slice Call | Batched SoA `knn2048` vs `flatbush` | `build+knn2048` vs `flatbush` | Canary |
|---|---:|---:|---:|---:|---|
| **M2 Max** | `229.3 KiB` (`.dylib`) | **`34.8 ns`** | `33.41` vs `49.50 ms` (**`1.48×`**) | `55.53` vs `83.98 ms` (**`1.51×`**) | `-3.14%` (`ok`) |
| **M3 Max** | `229.3 KiB` (`.dylib`) | `41.6 ns` | `29.80` vs `46.51 ms` (**`1.56×`**) | `49.30` vs `75.56 ms` (**`1.53×`**) | `-0.59%` (`ok`) |
| **i9-12900H** | `214.1 KiB` (`.so`) | `40.7 ns` | `34.92` vs `64.23 ms` (**`1.84×`**) | `86.38` vs `135.03 ms` (**`1.56×`**) | `-0.89%` (`ok`) |
| **i9-12950HX** | `214.1 KiB` (`.so`) | `48.7 ns` | `38.91` vs `71.09 ms` (**`1.83×`**) | `91.76` vs `144.71 ms` (**`1.58×`**) | `+3.27%` (`ok`) |
| **i5-7500** | `214.1 KiB` (`.so`) | `74.1 ns` | `50.87` vs `92.33 ms` (**`1.81×`**) | `119.30` vs `210.77 ms` (**`1.77×`**) | `+0.11%` (`ok`) |
| **Xeon E5-2697 v4** | `214.1 KiB` (`.so`) | `122.3 ns` | `73.81` vs `125.12 ms` (**`1.70×`**) | `188.86` vs `288.18 ms` (**`1.53×`**) | `-4.56%` (`ok`) |
