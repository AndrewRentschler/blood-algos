# Compiler & Toolchain Field Report (`blood 0.0.20` & `0.0.25`)

Empirical compiler, codegen, static-proof, sanitizer, LTO/PGO, cross-ISA, and C-ABI FFI notes from building and hillclimbing **14 classical algorithms** in **100% safe Blood** (`caps: []` across all pure algorithm packages and `ffi_spike`, `0` `std.Unsafe`, opt-in `spatial_par` at `caps: [.Scheduler]`).

- **Primary Blood toolchain:** `blood 0.0.25 (store vintage #e480e909)` — verified across 6 CPUs (ARM64 + x86_64; see [CROSS_CPU_BENCHMARKS.md](CROSS_CPU_BENCHMARKS.md)).
- **Backward-compatibility verification:** `blood 0.0.20 (#9858feae, store vintage #c0ae8ad1)` — **zero source edits required**; `blood check`, `blood lint` (`0` findings across all 13 packages), `52/52` tests under `BLOOD_RT_SCRUB=1 BLOOD_RT_NOCACHE=1`, `--guard`, `--asan`, `--ubsan`, and `ffi_spike` `--emit cdylib` (`9/9 EXACT` `bun:ffi` parity, trap code `9` recovery, byte-for-byte identical `ffi_spike/blood_algos_ffi.h`) all pass in CI on both `0.0.20` and `0.0.25`.
- **Primary host:** Apple M2 Max (`arm64-apple-darwin27.3.0`, 12 cores, 32 GiB RAM, 128 B cache lines, 16 MiB L2).
- **Standalone native peers (primary host):** `Apple clang 21.0.0 (-O3 -mcpu=native -flto=thin)`, `rustc 1.88.0 (-O -C opt-level=3 -C target-cpu=native -C lto=thin -C codegen-units=1 -C panic=abort)`, reported both unchecked (primary peer, matching `@overflow(wrap)` hot loops) and with `-C overflow-checks=yes`.

---

## 1. Key Codegen Findings

### 1.1 Hoisted Slice-Length Invariants Collapse Bounds Traps & Register Spills

Inspecting multi-array kernels (`HexFlowField.compute_bfs`, `DijkstraRunner.run_into`, `FlatRTree`, `GridAStar`, `run_grid_swar_bake`, `delaunay_triangulate`) via `blood profile --asm --release` and `--static --release` revealed the dominant hot-loop overhead in safe multi-buffer code:

When a struct holds 4–6 sibling `Vec<T>` buffers of identical logical length `n` (e.g., `dist`, `parent`, `seen_gen`, `closed_gen`, `blocked`), indexing each slice inside a loop emits independent `cmp / b.hs __blood_trap_bounds` checks—pinning 4–6 ARM64 registers to hold identical lengths and forcing callee-saved register spills (`DijkstraRunner.run_into` initially compiled to `4.6 KiB`, `31` traps, `35` spills).

Establishing exact-length views once before the loop (either via `.slice_mut(0u64, n)` or `.view_of_mut()` paired with one hoisted length guard + `@overflow(wrap)` and a single `if idx < n` guard):

```blood
if blocked.len < n || f.dist.len() < n || f.came_from.len() < n || f.queue.len() < n || f.seen_gen.len() < n {
    fail SearchError {}
}
```

lets Blood's zero-SMT BIR abstract interpreter + LLVM discharge nearly every loop trap in 100% safe code (`graph.dijkstra_run_into_m`: `4.6 KiB / 31 traps` → **`1.8 KiB / 0 traps`** (`1,856 B` on `0.0.25`, `1,984 B` on `0.0.20`), `HexFlowField.compute_bfs`: **`1.6 KiB / 1 trap`** (`1,632 B`), `knn1_slices_m`: **`1.4 KiB / 6 traps`** (`1,420 B`)).

### 1.2 Eliminating Redundant COW Uniqueness Checks (`UnionFind.union`: `0.92×` → `1.09×` Rust)

Disassembling `graph.UnionFind.union` via `blood profile bench_algos.main --fn UnionFind.union --asm --release` exposed a major Blood-specific idiom trap:

Calling `u.find(a)`, `u.find(b)`, and then `u.parent.view_of_mut()` inside `UnionFind.union` emitted **three separate `buf_cow` uniqueness checks on `u.parent`** (plus a fourth on `u.rank`) on every single `union()` call—`2,000,000` redundant COW checks across a 500K-op workload.

Hoisting `let pv: [i32] = u.parent.view_of_mut()` once at the top of `UnionFind.union`, delegating to `@inline(always) priv fn find_in_slice(mut pv: [i32], index: u64) -> u64`, and marking `UnionFind.union` `@inline(always)` produced an immediate jump in `bench/results/algos-paired.json` (`canary -0.88%, ok=true`):

- **`union-find` (200K V, 500K ops):** jumped from `0.83×` C / `0.92×` Rust to **tying C (`0.98×`, `3.32` vs `3.27 ms`, overlapping 95% CIs)** and **strictly beating Rust (`1.09×`, `3.63 ms`) and Rust-chk (`1.15×`, `3.83 ms`)**!
- **`kruskal` (50K V, 250K E):** rose to **`1.02×` Rust** and **`1.07×` Rust-chk** on M2 Max (and **`1.06×–1.14×` C / `1.24×–1.27×` Rust** across all 4 Linux x86_64 CPUs).

### 1.3 `@cold` / `@inline(always)` Fast-Path Splitting (`RadixHeap` & `FlatRTree`)

Splitting cold realloc/refill paths (`@cold grow`, `@inline(never) pull`) out of `@inline(always)` fast paths (`push_monotone`, `pop_value`) in `search/radix_heap.blood` and `core/numeric_heap.blood` produced two further wins:

- **`astar-radix`** jumped from `0.85×` matched Rust to **strictly beating `clang -O3 -flto=thin` (`1.08×` M2 Max, `1.03×` M3 Max), Rust (`1.09×` / `1.15×`), and Rust-chk (`1.15×` / `1.22×`)** at `alloc=0` (even after mirroring `#[cold] #[inline(never)]` `RadixHeap` splits into `bench/rust/algos_main.rs`).
- **`knn1_slices_m`** with `@inline(always)` cut `blood bench --hw` retired instructions by **`-17.4K`/iter** on `knn1_uniform_100k` and **`-213.5K`/iter** on `knn100_line_100k`.

### 1.4 `std.f64.max` `@budget` Inlining Suppression on `0.0.20` (Fixed in `0.0.24`/`0.0.25`)

On `blood 0.0.20`, `blood show std.f64.max` carried **both** `@inline` and `@budget(max_heap_allocs: 0)`. Because `@budget` suppresses inlining, replacing `if d0 > d1 { d0 } else { d1 }` in `FlatRTree.axis_d` with `std.f64.max` regressed `knn1_uniform_100k` retired instructions by **`+48%`** (`1.56M → 2.31M`). Anomaly removed `@budget(max_heap_allocs: 0)` from `std.f64.max` by `0.0.24`/`0.0.25` (leaving `@inline`), though `std.f64.max` still lowers through branchy NaN/bit checks rather than ARM64 `fmaxnm`.

### 1.5 Linux `x86_64` Native AVX2/FMA Emission & Linux LSan Fix (`0.0.20 → 0.0.25`)

- **Native host ISA targeting:** On Linux `x86_64` (Broadwell, Kaby Lake, Alder Lake), `blood 0.0.25 build --release --lto thin` automatically emits **`1,189` AVX2/FMA/`ymm` instructions** in `bench_rtree` without any `--cpu` flag (`clang 18 -march=native`: `228–269`; `rustc -C target-cpu=native`: `1,199–1,709`).
- **Linux LeakSanitizer fix on `std.rt` scheduler pool:** On Linux `x86_64`, `blood 0.0.20` `--asan` tripped LeakSanitizer on `spatial_par` exclusively inside two upstream process-lifetime scheduler worker-slot allocations (`std.rt.pool_start_init_body` and `std.rt.pool_init_slot_with`, `73,728 B` each). Both are fixed upstream in `0.0.24`/`0.0.25`, which pass `52/52` tests with full unsuppressed LSan on bare-metal Linux and GitHub Actions CI. `scripts/verify_all.sh` scopes a 2-symbol Linux-only suppression strictly to `0.0.20` so all repository allocations and all `0.0.25` tests run completely unsuppressed.

### 1.6 Counterexample: Do Not Add Explicit Guards Inside Tiny Single-Slice Pointer Chases

Adding explicit `if p >= n` and `if gp >= n` guards inside `graph/union_find.blood#UnionFind.find` (a 3-instruction single-slice path-halving loop) regressed `union-find` by `+11.6%` (`4.13 → 4.61 ms`) because an extra conditional branch in a tight pointer chase costs more than LLVM's predicted-not-taken cold trap. **Rule of thumb:** hoist invariants across *multi-slice* loops where sibling lengths spill registers; leave minimal single-slice chases alone.

---

## 2. Static Proof (`--prove`) & Trap Census (`--static`): `0.0.20` vs `0.0.25`

> **Metric note:** `blood profile <pkg> --prove` prints `<total_proved> proved, <total_checked> checked (<loop_pct>% loop-proved)`. The percentage is over `[LOOP]` sites; `Proved / Checked` counts all check sites across closed functions.

| Package | Initial Baseline | `blood 0.0.20` | `blood 0.0.25` | Notes |
|---|---:|---:|---:|---|
| `core` | — | **75.2%** (`159 / 48`) | **75.2%** (`163 / 48`) | +4 proved sites on `0.0.25`; `slice_mut` in `radix_sort_{u16,f64}_perm` |
| `grids` | 54.3% (`87 / 64`) | **84.9%** (`131 / 24`) | **84.9%** (`131 / 24`) | +30.6 pp from hoisted EDT envelopes |
| `spatial` | 51.6% (`294 / 269`) | **73.0%** (`514 / 207`) | **73.2%** (`521 / 206`) | +21.6 pp; +7 proved / -1 checked on `0.0.25` |
| `search` | 54.1% | **80.5%** (`737 / 258`) | **80.7%** (`740 / 257`) | +26.6 pp across A*, HexFlow, JPS+, SWAR |
| `graph` | 46.5% | **91.1%** (`368 / 43`) | **91.1%** (`377 / 43`) | +44.6 pp; +9 proved sites on `0.0.25` |
| `geo` | 66.1% (`207 / 120`) | **86.4%** (`326 / 58`) | **86.4%** (`328 / 58`) | +20.3 pp across Delaunay & exact-BigInt mesh verifier |
| `spatial_par` | 0.0% (`0 / 0`) | **97.4%** (`42 / 1`) | **97.4%** (`42 / 1`) | Extracting pure stage fns out of `needs { Tasks }` unlocked static proofs (`4` effectful entrypoints still skipped) |

### Static Disassembly Census (`blood profile <bin>.main --static --release`)

| Binary | `blood 0.0.20` Code / Traps | `blood 0.0.25` Code / Traps | Release Size (`0.0.25 --lto thin`, `stat`) |
|---|---|---|---|
| `bench_rtree` | `273.9 KiB` / `762` traps (`18.1%`) | `283.1 KiB` / **`736` traps** (`17.4%`) | **`317,208 B` (`309.8 KiB`)** mac · **`411,992 B` (`402.3 KiB`)** lin (Rust lin `2,231,248 B`) |
| `bench_algos` | `214.8 KiB` / `578` traps (`15.9%`) | `221.5 KiB` / **`544` traps** (`14.9%`) | **`251,064 B` (`245.2 KiB`)** mac · **`321,880 B` (`314.3 KiB`)** lin |
| `bench_wave4` | `234.6 KiB` / `593` traps (`15.7%`) | `231.3 KiB` / **`526` traps** (`14.2%`) | **`267,608 B` (`261.3 KiB`)** mac · **`342,360 B` (`334.3 KiB`)** lin |
| `bench_rtree_par` | `472.1 KiB` / `1,031` traps (`12.5%`) | **`423.4 KiB`** / **`838` traps** (`11.2%`) | **`451,100 B` (`440.5 KiB`)** mac · **`584,096 B` (`570.4 KiB`)** lin (`-48.7 KiB` code & `-193` traps!) |
| `libblood_algos_ffi` | `caps: []`, `0 std.Unsafe` | byte-identical `.h` header | **`234,773 B` (`229.3 KiB`)** `.dylib` · **`219,248 B` (`214.1 KiB`)** `.so` |

---

## 3. `--lto thin` vs `--lto full` vs 2-Stage `--pgo` (`bench/results/toolchain-pgo.json`)

Reproducible via `bun bench/run_pgo_matrix.ts toolchain-pgo --rounds 51` (**`canary -0.79%, ok=true`**, `7/7 EXACT` checksums on `blood 0.0.25` Apple M2 Max). PGO training runs at `N = 1,000,000` (`2` build reps + `3` `knn1` reps + `2` `knn100` reps for `bench_rtree`, and `3` reps across all 8 modes for `bench_algos`). Strictly applying our disjoint-95%-CI rule:

| Workload | `--lto thin` | `--lto full` | `--lto thin --pgo` | `--lto full --pgo` | Disjoint-CI Verdict vs `thin` (`0.0.25`) |
|---|---:|---:|---:|---:|---|
| `build-uniform-1M` | 24.28 ms `[24.09..24.42]` | **19.55 ms** `[19.41..19.97]` | **21.76 ms** `[21.32..22.19]` | **19.46 ms** `[19.29..19.76]` | **All 3 win (`1.24×` / `1.12×` / `1.25×`)** |
| `knn-into-uniform-1M-k1` | 1.95 ms `[1.93..1.98]` | 2.00 ms `[1.97..2.05]` | 1.95 ms `[1.94..1.97]` | 2.02 ms `[2.00..2.05]` | `full`/`thin_pgo` tie; `full_pgo` `0.96×` |
| `knn-into-line-1M-k100` | 32.90 ms `[32.72..33.11]` | 33.07 ms `[32.81..33.41]` | **31.33 ms** `[31.15..31.73]` | 32.59 ms `[32.46..33.21]` | **`thin_pgo` wins (`1.05×`)**; `full`/`full_pgo` tie |
| `astar-radix` | 0.43 ms `[0.43..0.44]` | 0.45 ms `[0.45..0.46]` | 0.43 ms `[0.42..0.43]` | 0.43 ms `[0.42..0.43]` | `full` `0.95×`; PGO ties |
| `hex-bfs` | 0.24 ms `[0.24..0.25]` | 0.24 ms `[0.24..0.24]` | 0.25 ms `[0.24..0.25]` | 0.24 ms `[0.24..0.25]` | all 3 tie |
| `dijkstra` | 3.85 ms `[3.79..3.93]` | **3.57 ms** `[3.53..3.60]` | 3.87 ms `[3.82..3.97]` | **3.61 ms** `[3.55..3.65]` | **`full` (`1.08×`) & `full_pgo` (`1.07×`) win** |
| `kruskal` | 2.70 ms `[2.67..2.72]` | 2.66 ms `[2.63..2.68]` | 2.66 ms `[2.62..2.69]` | **2.64 ms** `[2.61..2.67]` | **`full_pgo` wins (`1.02×`)**; `full`/`thin_pgo` tie |

- **Binary sizes (`--lto thin` → `--lto full --pgo` on `0.0.25`):** `bench_rtree` shrinks `317,213 B → 300,817 B` (**`-16.0 KiB`**); `bench_algos` shrinks `251,069 B → 218,177 B` (**`-32.1 KiB`**).
- **`0.0.20 → 0.0.25` inflection & ARM64 vs. x86_64 split:** On `blood 0.0.20`, mixed PGO regressed `build-uniform-1M` by `6%–8%` while `--lto full` was flat (`1.00×`). On **`blood 0.0.25`** (including `#8352` ThinLTO cold trap-section global import fix), **ARM64** gets `+15%–24%` from `--lto full` alone (`M2 Max` / `M3 Max`), while **all 4 Intel `x86_64` CPUs** get `1.00×` from `--lto full` and **`+16%–22%` on `build-uniform-1M` + `+4%–7%` on `knn-into-line-1M-k100` from 2-stage `--pgo`** (see [CROSS_CPU_BENCHMARKS.md](CROSS_CPU_BENCHMARKS.md#4-lto--2-stage-pgo-across-arm64-vs-x86_64-66-green-canaries)).
- **Profile-merge tooling gotcha:** Blood `--pgo=generate` emits LLVM raw profile format v10. Homebrew LLVM (v22+) rejects v10 (`expected version = 11`), while Apple CommandLineTools `xcrun llvm-profdata` and Ubuntu `llvm-profdata-18` merge v10 cleanly (`bench/run_pgo_matrix.ts` auto-detects both).

---

## 4. Comparison With Upstream `anomalyco/blood` `pkg/graph`

Comparing our safe graph kernels against upstream `pkg/graph/{topo_scc,shortest}.blood` (`137d56a1`):

1. **Dijkstra queue architecture:** Upstream `pkg/graph/shortest.blood` uses an inline 4-ary SoA `MinHeapU64`/`MinHeapF64` with `@cold sift_up`. Our `graph/shortest_paths.blood` replaces the heap with an **addressable doubly-linked 65-bucket `RadixHeap64`** keyed by `std.f64.to_bits(d)` (`O(1)` decrease-key, zero duplicate heap entries), cutting Blood `dijkstra` by `~21%` vs our own 4-ary heap at `1.8 KiB` (`1,856 B`) and `0` bounds traps.
2. **Tarjan SCC `on_stack` trade-off:** Upstream `pkg/graph/topo_scc.blood` eliminates a separate `on_stack` array by checking `comp_of[w] == NONE_IDX`. We tested that empirically on dense `50K/250K` back-edge graphs and found a separate 1-byte `on_stack: Vec<u8>` (`50 KiB`, L1-resident) beat probing 4-byte `comp_of: Vec<i32>` (`200 KiB`) on every back-edge.
3. **Slice length extraction:** Upstream `pkg/graph` uses `.slice_mut(0u64, n)` to establish length `n` directly at the slice creation point. We adopted `.slice_mut` across our core hot kernels (`core/radix_sort.blood`, `core/numeric_heap.blood`, `search/a_star.blood`, `search/jps_plus.blood`, `search/goal_bounds_swar.blood`, `search/hex_flow_field.blood`, `spatial/flat_rtree.blood`).

---

## 5. Verification, `@budget` Gates, Sanitizers & `--emit cdylib` FFI

- **`52/52` tests green across 4 runtime sanitizers on BOTH `0.0.20` and `0.0.25`:** `BLOOD_RT_SCRUB=1 BLOOD_RT_NOCACHE=1`, `--guard`, `--asan`, and `--ubsan`, with `0` lint findings across all 13 workspace packages.
- **`3` exhaustive `verify.Spec.conform` state-space proofs (`Proof.Proved`):** 4-ary `NumericMinHeap` (size `<= 5`, emitting all actions unconditionally so `conform` proves empty-pop/full-cap `verify.Refused`), `UnionFind` (all $B_4 = 15$ Bell-4 partitions and `105` transitions), and monotone `RadixHeap` (emitting all `.Push(0..3)`, `.Pop`, `.Clear` actions unconditionally so `conform` exhaustively proves `verify.Refused` on every reachable illegal `key < last_min` push).
- **`3,400` `verify.compare` differential fuzz trials:** Against independent exact oracles (`BigInt` `2^-1074` kNN, Bellman-Ford, Prim, brute-force EDT, 8-way no-corner-cutting Dijkstra, independent raw-disc hex BFS, independent 8-way grid & 6-way hex BFS soundness oracles for SWAR goal bounding, independent raw-edge modularity oracle for Louvain, and non-vacuous exact-BigInt empty-circle Delaunay verification).
- **`15/15` package-private `verify.breaks` real mutation gates:** All mutants live strictly inside `priv fn` helpers spanning `spatial` (6), `search` (3), `graph` (4), `grids` (1), and `geo` (1).
- **`11` compiler-enforced `@budget(max_heap_allocs: 0, max_buffer_copies: 0)` test helpers:** Placed on private test wrappers (so `@budget` never suppresses production inlining) proving zero steady-state heap allocations and zero COW buffer copies across `spatial`, `search`, `graph`, and `grids`.
- **`--emit cdylib` + `bun:ffi` (`ffi_spike`, `229.3 KiB` `.dylib` / `214.1 KiB` `.so`, `bench/results/ffi-bench.json`, `canary -3.14%, ok=true`):**
  - Compiles from `caps: []`, `0` `std.Unsafe` Blood with auto-generated C header (`ffi_spike/blood_algos_ffi.h`, byte-for-byte identical across `0.0.20` and `0.0.25`, drift-checked by `scripts/verify_all.sh`).
  - `_setjmp` trap firewall catches both assertion traps (`code=9`) and `(NULL, len>0)` slice traps cleanly (`blood_cdylib_last_trap() == 1`) without crashing Bun, and recovers on the next call.
  - All build and query exports require an explicit `out_status: [u32]` (`1` = ok, `0` = invalid input / overflow / short buffer) and validate input boxes / `max_dist` / SoA buffers consistently even when `q_count == 0`.
  - **Measured FFI comparison across all 6 CPUs (`9/9 EXACT`):** `34.8 ns/call` on M2 Max (`40.7–122.3 ns/call` across x86_64); `1.48×–1.84×` faster than `flatbush@4.9.0` on batched zero-alloc SoA `knn2048-line-1M-k100`, and `1.51×–1.77×` on `build+knn2048`.
  - **C ABI caveat:** `@export` functions cannot be generic, declare `fails`, or return `[T]`/`Vec<T>`.
- **`wasm32-unknown-unknown --emit cdylib`:** All Blood object units compile cleanly to Wasm object code; final linking requires `wasm-ld`.

---

## 6. Measured Limits & Honest Negative Results

1. **Explicit `std.simd.f64x2` in `FlatRTree.run_knn_heap` (reverted):** Beat scalar cycles by `-3.1%` on `knn100_line_100k`, but `blood bench --hw` flagged **`+3.90%` retired instructions** (`20.20M → 20.98M`) and `line k=100` `p99` regressed **`+21.2%`** (`37.28 → 45.17 ms`) due to per-load slice bounds checks and `to_array` lane-extraction round-trips.
2. **Zero-SMT BIR proof ceiling (`#1478`):** `blood profile --prove` uses zero-SMT abstract interpretation. Indirect-index loops (permutation scatters in `core.radix_sort_u32_perm`, tree level pointers in `FlatRTree`) account for the remaining `3%–27%` unchecked loop sites across packages until Blood's opt-in SMT backend ships.
3. **Resolved IEEE-754 floor (`max_dist == 0.0`, `MIN_SUBNORMAL` `2^-1074`, mixed-scale underflow & `> f64::MAX` tail):** Squaring `dx * dx` previously underflowed to `0.0` below `~1e-162`. Fixed across both `FlatRTree.neighbors_into` and `query_knn_soa_batch` by dispatching `max_dist == 0.0` directly to exact containment (`search_into`) and escalating to `@cold knn_exact_slices` (3-band 53-bit exact L2: `2^512`-upscaled Band 0 `[0, 2^-512)`, unscaled Band 1 `[2^-512, f64::MAX]`, and quarter-scaled Band 2 `(f64::MAX, 2√2·f64::MAX]`) with zero fast-path inner-loop overhead.
4. **Hardware-fit negative experiments (all reverted):**
   - Sequential 1024-bucket MSB Hilbert sort: `+12.4% / +13.1%` slower (`18.65M → 40.84M` instrs from histogram clears).
   - Quantized `f32` internal R-tree bounds: `build` regressed `+20.9% / +19.9%` (`+6.70%` instrs); `line k=100` slightly slower because 1M internal levels already fit Apple M2 Max's 16 MiB L2.
   - Rem's single-array Union-Find: `+46.9%` slower (`3.99 → 5.86 ms`) than two-array path-halving + rank.
   - Reusable `TarjanRunner` removing 1-byte `on_stack`: eliminated 7 allocs but slowed dense back-edge traversal vs 1B `on_stack`.
   - Co-permuting `key_a`/`key_b` inside `radix_sort_u32_perm`: `-3.5%` instructions at `N=100K` but added `+8 MiB` working set at `N=1M`, regressing `build-uniform-1M`.
   - `UnionFind.find` explicit loop bounds guards: `+11.6%` slower (`4.13 → 4.61 ms`).

---

## 7. Actionable Recommendations for the Blood Compiler & Stdlib

Status verified against **`blood 0.0.25`**:

1. **CSE / hoist redundant `buf_cow` uniqueness checks across non-escaping `mut` borrows (open in `0.0.25`):** Calling two `mut` methods on the same `Vec` field (`u.find(a); u.find(b); u.parent.view_of_mut()`) emitted 3 redundant COW checks per `UnionFind.union`; manually hoisting `pv` flipped `union-find` from `0.92×` to **`1.09×` Rust (`0.98×` C tie)**.
2. **Sibling-slice length-equality propagation in BIR (open in `0.0.25`):** Propagating `a.len == b.len` across struct fields and same-length `Vec.filled(n, _)` locals would eliminate manual hoisted length guards and register spills automatically without SMT.
3. **Prove closed inner loops inside effectful (`needs { ... }`) functions (open in `0.0.25`):** `spatial_par` jumped from `0/0` to `42/1 (97.4% loop-proved)` only after we manually extracted pure stage helpers out of `needs { std.tasks.Tasks }` entrypoints; `4` effectful functions are still skipped wholesale.
4. **Unchecked-proven `std.simd` slice loads + lane comparison mask / movemask (open in `0.0.25`):** Would unlock safe NEON/AVX2 kernels without `to_array` round-trips or per-load trap overhead.
5. **Add `std.f64.next_up` / `next_down` and hardware `fmaxnm`/`fminnm` lowering (partial in `0.0.25`):** `0.0.24`/`0.0.25` already fixed the `@budget` inlining issue on `std.f64.max` and the Linux `std.rt` scheduler LSan leak (great!), while `std.f64.next_up` is still absent and `std.f64.max` still lowers through branchy NaN/bit checks.
6. **Forward/preserve `ASAN_OPTIONS` in `blood test --asan` and surface `llvm-profdata` format-version hints (open in `0.0.25`):** Preserving caller `ASAN_OPTIONS=detect_leaks=0` allows `--asan` memory checking inside unprivileged containerd/seccomp pods without `SYS_PTRACE`, and mentioning `xcrun llvm-profdata` / `llvm-profdata-18` avoids profile v10 merge errors.
7. **Opt-in SMT verifier (`#1478`, open):** Would close the remaining `3%–27%` indirect-index loop checks in permutation sorts and flat tree traversals.
