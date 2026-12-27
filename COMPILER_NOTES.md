# Compiler & Toolchain Field Report (`blood 0.0.20` & `0.0.25`)

What actually happens when you try to make **100% safe Blood** (`caps: []`, zero `std.Unsafe`) run as fast as `clang -O3` and `rustc -O`?

We spent days profiling 14 real algorithms—R-Trees, A*, Hex flow fields, JPS+, Dijkstra, Tarjan SCC, Kruskal, Louvain, Felzenszwalb EDT, and Delaunay triangulation—using `blood profile --prove`, `--static --release`, `--asm --release`, and hardware performance counters (`blood bench --hw`). Everything below is grounded in disassembly and measured receipts on **Apple M2 Max (`blood 0.0.25` `#e480e909` and `0.0.20` `#9858feae`)** plus 5 additional ARM64 and `x86_64` machines ([CROSS_CPU_BENCHMARKS.md](CROSS_CPU_BENCHMARKS.md)).

The short version: **Blood's LLVM backend is already fast, and its built-in profiler makes bottlenecks surprisingly easy to spot.** Most of the gap between naive Blood and hand-tuned C came down to four Blood-specific idioms—and once we fixed them, several kernels flipped from trailing Rust to beating both Rust and `clang -O3`.

---

## 1. Five Codegen Case Studies

### Case 1: Multi-Slice Register Spills (and How `--prove` Fixed Them)

**The symptom:** Our early `DijkstraRunner.run_into` compiled to `4.6 KiB`, `31` bounds traps, and `35` register spills, running well behind C and Rust.

**What `--asm` showed:** When a struct owns 4–6 sibling `Vec<T>` buffers of identical logical length `n` (such as `dist`, `parent`, `seen_gen`, `closed_gen`, and `blocked`), indexing each buffer inside a loop emits independent `cmp / b.hs __blood_trap_bounds` checks. That pins 4–6 registers just to hold duplicate lengths and forces callee-saved register spills on ARM64.

**The fix:** Establish exact-length views once before entering the loop—either via `.slice_mut(0u64, n)` or `.view_of_mut()` paired with one hoisted length check, `@overflow(wrap)`, and a single `if idx < n` guard:

```blood
if blocked.len < n || f.dist.len() < n || f.came_from.len() < n || f.queue.len() < n || f.seen_gen.len() < n {
    fail SearchError {}
}
```

**The payoff:** Blood's zero-SMT BIR abstract interpreter + LLVM discharged almost every inner-loop bounds trap in 100% safe code:

- `graph.dijkstra_run_into_m`: `4.6 KiB / 31 traps` → **`1.8 KiB / 0 traps`** (`1,856 B` on `0.0.25`, `1,984 B` on `0.0.20`)
- `search.hex_bfs_kernel`: `1.6 KiB / 256 B frame / 16 spills` → **`688 B / 64 B frame / 0 spills / 2 traps`** (after extracting a dedicated `@inline(never) @overflow(wrap)` slice kernel with hoisted bounds)
- `spatial.knn1_slices_m`: **`1.7 KiB / 128 B frame / 5 spills / 10 traps`** (`1,772 B`)

---

### Case 2: The Two Million Hidden Copy-on-Write Checks (`UnionFind.union`)

**The symptom:** Our `union-find` benchmark (200K nodes, 500K ops) stubbornly lagged at `0.83×` C and `0.92×` Rust despite being a textbook 10-line path-halving loop.

**What `--asm` showed:** Disassembling `UnionFind.union` via `blood profile bench_algos.main --fn UnionFind.union --asm --release` caught a subtle Blood-specific idiom trap. Calling `u.find(a)`, `u.find(b)`, and then `u.parent.view_of_mut()` emitted **three separate `buf_cow` uniqueness checks on `u.parent`** (plus a fourth on `u.rank`) on every single `union()` call—**2,000,000 redundant COW checks** per benchmark run.

**The fix:** Hoist `let pv: [i32] = u.parent.view_of_mut()` **once** at the top of `UnionFind.union`, pass `mut pv` into an `@inline(always) priv fn find_in_slice`, and mark `UnionFind.union` `@inline(always)`.

**The payoff:** In `bench/results/algos-paired.json`, `union-find` jumped from `0.92×` Rust to **tying `clang -O3` (`0.97×`, `3.50` vs. `3.40 ms`, overlapping 95% CIs)** and **beating Rust (`1.08×`, `3.80 ms`) and Rust-chk (`1.16×`, `4.06 ms`)**. `kruskal` also rose to tie Rust (`1.02×`) and beat Rust-chk (`1.06×`) on M2 Max (and `1.06×–1.14×` C / `1.24×–1.27×` Rust across all 4 Linux `x86_64` CPUs).

---

### Case 3: Splitting Cold Reallocs Out of Hot Loops (`RadixHeap` Beats `clang -O3`)

**The symptom:** Tight priority-queue loops (`RadixHeap` in `GridAStar`, 4-ary `NumericMinHeap` in `FlatRTree`) were paying extra register pressure from rare bucket refills and vector growth paths.

**The fix:** Mark fast paths (`push_monotone`, `pop_value`, `knn1_slices_m`) `@inline(always)` and push cold paths (`@cold grow`, `@inline(never) pull`) out of line.

**The payoff:**
- **`astar-radix`** jumped from `0.85×` Rust to **beating `clang -O3 -flto=thin` (`1.08×` M2 Max, `1.03×` M3 Max), Rust (`1.09×` / `1.15×`), and Rust-chk (`1.15×` / `1.22×`)** at `alloc=0`—even after we mirrored `#[cold] #[inline(never)]` into our Rust peer (`bench/rust/algos_main.rs`).
- **`knn1_slices_m`** retired **`-17.4K` fewer instructions/iter** on `knn1_uniform_100k` and **`-213.5K`/iter** on `knn100_line_100k`.

---

### Case 4: Knowing When *Not* to Help the Compiler (`UnionFind.find`)

**The counterexample:** After our multi-slice hoisting win, we tried adding explicit `if p >= n` and `if gp >= n` guards inside `UnionFind.find` (a tiny 3-instruction single-slice path-halving loop). That **regressed `union-find` by `+11.6%`** (`4.13 → 4.61 ms`) because an explicit branch in a minimal pointer chase costs more than LLVM's predicted-not-taken cold trap.

**Rule of thumb:** Hoist length invariants across *multi-slice* loops where duplicate lengths spill registers; leave tiny single-slice chases alone.

---

### Case 5: Zero-COW Inline Stack Queues & Zero-Spill Kernel Splits

**The symptom:** Even after hoisting slice views, three hot kernels still paid unnecessary per-query overhead in `blood profile --static`:
1. `FlatRTree.search_into` and `FlatRTree.run_knn1_m` borrowed reusable `Vec<u64>` / `Vec<f64>` scratch buffers from `FlatRTreeQuery`, triggering **2–5 per-query `__blood_buf_cow` uniqueness checks** and `320–384 B` stack frames.
2. `GoalBoundsSWAR`'s monolithic BFS function (`5,568 B`, `480 B` frame, **`60` register spills**) mixed 4-way, 8-way, and hex-6 traversal modes inside one loop body, holding `goal-bounds-bake64` at `53.61 ms` (`0.59×` C).
3. `spatial_par.sort_bucket_packed` allocated **48 heap histogram `Vec<u32>`s** across 16 parallel tasks (`1024 + 512 + 512` elements each).

**The fix:**
- Replace small bounded scratch `Vec`s with **inline fixed-size stack arrays** (`[u64; 256]` for `search_into`/`collides`, `[u64; 104]`/`[f64; 104]`/`[u8; 104]` for `k=1` kNN, `[u32; 1024]`/`[u32; 512]` in `spatial_par`, `[i16; 32]` bounds in `GoalBoundsSWAR`) backed by `@cold` heap fallbacks whenever tree depth exceeds the stack budget.
- Split multi-mode BFS bodies into dedicated `@inline(never)` slice kernels (`swar_bfs_grid4`, `swar_bfs_grid8`, `swar_bfs_hex6`, `hex_bfs_kernel`) with `@inline(always)` single-direction relax helpers and hoist `stride` / `use_a` invariants outside the inner loop.
- Replace an extra `select_min_to_target` pass in `FlatRTree` kNN with O(1) single-pass `best_idx` tracking and immediate `d2 == 0.0` leaf exit (mirrored verbatim into `bench/c/rtree_bench.c` and `bench/rust/main.rs` to preserve peer parity).

**The payoff (verified by `blood profile --static --release` & 51-round M2 Max receipts):**
- `FlatRTree.search_into`: `320 B` frame → **`1,148 B / frame=0B / 0 spills`**; `search-into-uniform-100K` now **beats `clang -O3` (`1.05×`, `2.15` vs. `2.26 ms`, disjoint 95% CIs)** and ties `rustc -O` (`1.02×`).
- `FlatRTree.run_knn1_m`: `384 B` frame → **`1,908 B / frame=0B / 5 spills`**; `knn-into-uniform-1M-k1` dropped `1.95 → 1.89 ms` and `knn-into-line-1M-k20` dropped `17.38 → 16.32 ms`.
- `GoalBoundsSWAR`: `5,568 B / 480 B frame / 60 spills` → `swar_bfs_grid4` **`1,088 B / 48 B frame / 0 spills`** + `swar_wave4` **`1,344 B / 80 B frame / 0 spills`**; **`goal-bounds-bake64` jumped `+33%` (`53.61 → 40.21 ms`, allocs `14 → 10`)**, rising from `0.59×` C to **`0.79×` C, `0.97×` Rust, and `1.00×` tie with `rust-chk` (`40.13 ms`)**.
- `spatial_par`: eliminated 48 parallel heap allocations; `build-uniform-1M` dropped below `10 ms` to **`9.85 ms`** (`2.43×` seq Blood, `1.85×` 1T C) and passes `blood test --release --tsan spatial_par` data-race-free.

---

## 2. What Changed From `blood 0.0.20` to `0.0.25`

Upgrading `blood-algos` from `0.0.20` to `0.0.25` required **zero source edits**—both versions pass all 52 tests, 0-finding lint, and byte-for-byte identical C FFI header generation in CI. Underneath, four real compiler improvements showed up immediately in our measurements:

1. **`std.f64.max` `@budget` inlining bug fixed:** On `0.0.20`, `std.f64.max` carried both `@inline` and `@budget(max_heap_allocs: 0)`. Because `@budget` suppressed inlining, calling `std.f64.max` in `FlatRTree.axis_d` regressed `knn1_uniform_100k` retired instructions by **`+48%`** (`1.56M → 2.31M`). Anomaly removed `@budget` from `std.f64.max` by `0.0.24`/`0.0.25` (though it still lowers through branchy NaN/bit checks rather than ARM64 `fmaxnm`).
2. **Linux `std.rt` LeakSanitizer pool leak fixed:** On Linux `x86_64`, `blood 0.0.20 --asan` tripped LSan inside two upstream scheduler worker-slot allocations (`std.rt.pool_start_init_body` and `std.rt.pool_init_slot_with`, `73,728 B` each). Both are fixed in `0.0.24`/`0.0.25`, which pass `52/52` tests with **zero LSan suppressions** on bare-metal Linux and GitHub Actions CI. (`scripts/verify_all.sh` keeps a 2-symbol Linux-only suppression strictly scoped to `0.0.20`.)
3. **Lower trap density and smaller `spatial_par` code:** Every release binary dropped traps on `0.0.25` (`-18` to `-193` traps), and `bench_rtree_par` shrank by **`-48.8 KiB`** (`471.9 → 423.1 KiB`).
4. **2-stage PGO build regression fixed:** On `0.0.20`, mixed PGO slowed `build-uniform-1M` by `6%–8%`. On `0.0.25`, `--lto full --pgo` wins **`+15%–25%`** across all 6 tested CPUs.
5. **Automatic native x86_64 AVX2/FMA emission:** On Linux `x86_64`, `blood 0.0.25 build --release --lto thin` emits **`1,189` AVX2/FMA (`ymm`) instructions** in `bench_rtree` with no `--cpu` flag (`clang 18 -march=native`: `228–269`; `rustc -C target-cpu=native`: `1,199–1,709`).

---

## 3. Static Bounds-Proof (`--prove`) & Trap Census (`--static`)

> **Reading `--prove`:** `blood profile <pkg> --prove` reports `<proved> proved, <checked> checked (<loop_pct>% loop-proved)`. The percentage covers `[LOOP]` sites; `Proved / Checked` counts all check sites across closed functions.

| Package | Initial Baseline | `blood 0.0.20` | `blood 0.0.25` | What Drove the Gain |
|---|---:|---:|---:|---|
| `core` | — | **75.2%** (`159 / 48`) | **75.2%** (`163 / 48`) | +4 proved sites on `0.0.25`; `.slice_mut` in radix permutations |
| `grids` | 54.3% (`87 / 64`) | **84.9%** (`131 / 24`) | **84.9%** (`131 / 24`) | +30.6 pp from hoisted EDT envelope bounds |
| `spatial` | 51.6% (`294 / 269`) | **72.0%** (`562 / 229`) | **72.2%** (`569 / 228`) | +20.6 pp; inline stack fast paths + `@cold` heap fallbacks (+7 proved on `0.0.25`) |
| `search` | 54.1% | **78.8%** (`658 / 271`) | **78.9%** (`661 / 270`) | +24.8 pp across A*, split HexFlow/SWAR kernels, JPS+ |
| `graph` | 46.5% | **91.1%** (`368 / 43`) | **91.1%** (`377 / 43`) | +44.6 pp; +9 proved sites on `0.0.25` |
| `geo` | 66.1% (`207 / 120`) | **86.4%** (`326 / 58`) | **86.4%** (`328 / 58`) | +20.3 pp across Delaunay & exact-BigInt verifier |
| `spatial_par` | 0.0% (`0 / 0`) | **97.4%** (`39 / 1`) | **97.4%** (`39 / 1`) | Pure stage extraction + stack `[u32; 1024]` histograms (`4` effectful entrypoints still skipped) |

### Release Trap Census (`blood profile <bin>.main --static --release`)

| Binary | `blood 0.0.20` Code / Traps | `blood 0.0.25` Code / Traps | Release Binary Size (`0.0.25 --lto thin`, `stat`) |
|---|---|---|---|
| `bench_rtree` | `278.1 KiB` / `783` traps (`18.4%`) | `287.2 KiB` / **`763` traps** (`17.8%`) | **`325.9 KiB`** mac (`333,736 B`) · **`402.3 KiB`** lin (`411,992 B`; Rust lin `2.18 MiB`) |
| `bench_algos` | `215.3 KiB` / `578` traps (`15.9%`) | `223.2 KiB` / **`560` traps** (`15.2%`) | **`245.2 KiB`** mac (`251,080 B`) · **`314.3 KiB`** lin (`321,880 B`) |
| `bench_wave4` | `239.3 KiB` / `642` traps (`16.8%`) | `235.3 KiB` / **`575` traps** (`15.3%`) | **`261.3 KiB`** mac (`267,608 B`) · **`334.3 KiB`** lin (`342,360 B`) |
| `bench_rtree_par` | `471.9 KiB` / `1,031` traps (`12.5%`) | **`423.1 KiB`** / **`838` traps** (`11.2%`) | **`440.5 KiB`** mac (`451,100 B`) · **`570.4 KiB`** lin (`584,096 B`) |
| `libblood_algos_ffi` | `caps: []`, `0 std.Unsafe` | byte-identical `.h` header | **`229.3 KiB`** `.dylib` (`234,773 B`) · **`214.1 KiB`** `.so` (`219,248 B`) |

---

## 4. LTO and 2-Stage PGO (`bench/results/toolchain-pgo.json`)

Reproducible via `bun bench/run_pgo_matrix.ts toolchain-pgo --rounds 51` (**`canary -1.92%, ok=true`**, `7/7 EXACT` on Apple M2 Max `blood 0.0.25`, now including `--lto off` alongside `thin`, `full`, `thin_pgo`, and `full_pgo`). PGO training runs at `N = 1,000,000` (`2` build reps + `3` `knn1` + `2` `knn100` for `bench_rtree`, and `3` reps across all 8 modes for `bench_algos`):

| Workload | `--lto off` | `--lto thin` | `--lto full` | `--lto thin --pgo` | `--lto full --pgo` | Disjoint-CI Verdict vs `thin` |
|---|---:|---:|---:|---:|---:|---|
| `build-uniform-1M` | 24.26 ms `[23.57..25.32]` | 25.36 ms `[24.50..25.78]` | **20.27 ms** `[19.41..21.12]` | **22.30 ms** `[21.51..23.49]` | **20.59 ms** `[19.66..21.22]` | `off` ties; `full` (**`1.25×`**), `thin_pgo` (`1.14×`), `full_pgo` (**`1.23×`**) win |
| `knn-into-uniform-1M-k1` | 2.06 ms `[2.02..2.15]` | 1.96 ms `[1.89..2.06]` | 1.92 ms `[1.89..1.99]` | 1.89 ms `[1.85..1.94]` | 1.89 ms `[1.86..1.97]` | All tie `thin`; `thin_pgo` beats `off` (**`1.09×`**) |
| `knn-into-line-1M-k100` | 35.96 ms `[35.45..36.44]` | 34.62 ms `[33.74..35.42]` | 34.54 ms `[33.92..35.04]` | **32.64 ms** `[31.57..33.68]` | 34.21 ms `[33.13..34.45]` | **`thin_pgo` wins (`1.06×` vs `thin`, `1.10×` vs `off`)**; `off` loses `0.96×` |
| `astar-radix` | 0.44 ms `[0.43..0.44]` | 0.42 ms `[0.42..0.43]` | 0.42 ms `[0.41..0.42]` | 0.42 ms `[0.41..0.42]` | 0.42 ms `[0.41..0.42]` | `off` `0.97×`; all LTO/PGO profiles tie |
| `hex-bfs` | 0.24 ms `[0.24..0.25]` | 0.25 ms `[0.25..0.25]` | 0.25 ms `[0.24..0.25]` | **0.24 ms** `[0.23..0.24]` | 0.25 ms `[0.24..0.25]` | **`thin_pgo` wins (`1.05×`)**; `off`/`full`/`full_pgo` tie |
| `dijkstra` | 3.82 ms `[3.78..3.89]` | 3.81 ms `[3.75..3.87]` | **3.57 ms** `[3.54..3.64]` | 3.87 ms `[3.84..3.92]` | **3.62 ms** `[3.57..3.68]` | **`full` (`1.07×`) & `full_pgo` (`1.05×`) win**; `off` ties |
| `kruskal` | 2.69 ms `[2.67..2.73]` | 2.71 ms `[2.68..2.78]` | 2.65 ms `[2.64..2.69]` | 2.66 ms `[2.63..2.69]` | **2.63 ms** `[2.61..2.66]` | **`full_pgo` wins (`1.03×`)**; others tie |

- **Smaller binaries too:** `--lto full --pgo` shrinks `bench_rtree` by `-32.2 KiB` vs `thin` (`333,741 → 300,817 B`, `-49.7 KiB` vs `off` `351,692 B`) and `bench_algos` by `-32.1 KiB` (`251,085 → 218,193 B`).
- **Why `--lto off` belongs in the matrix:** On Apple Silicon, `--lto off` already ties `--lto thin` on `build-uniform-1M` (`24.26` vs. `25.36 ms`), `hex-bfs` (`0.24` vs. `0.25 ms`), `dijkstra`, and `kruskal` while compiling faster—whereas `--lto full` is where Apple Silicon unlocks the big `build-uniform-1M` (`1.25×`) and `dijkstra` (`1.07×`) cross-module wins.
- **ARM64 vs. x86_64 split:** On Apple Silicon (`M2 Max`, `M3 Max`), `--lto full` carries almost the entire `+15%–25%` build gain. On all four Intel `x86_64` CPUs, `--lto full` is `1.00×` while 2-stage `--pgo` carries **`+16%–22%`** on `build-uniform-1M` and **`+4%–7%`** on `knn-into-line-1M-k100` ([CROSS_CPU_BENCHMARKS.md](CROSS_CPU_BENCHMARKS.md#2-lto-and-2-stage-pgo-matrix-66-green-canaries)).
- **Tooling gotcha:** Blood `--pgo=generate` emits LLVM raw profile format v10. Homebrew LLVM 22+ rejects v10 (`expected version = 11`), whereas Apple `xcrun llvm-profdata` and Ubuntu `llvm-profdata-18` merge it cleanly (`bench/run_pgo_matrix.ts` detects both automatically).

---

## 5. Comparing Against Upstream `anomalyco/blood` `pkg/graph`

We audited our graph implementations directly against upstream `pkg/graph/{topo_scc,shortest}.blood` (`137d56a1`):

- **Dijkstra queue:** Upstream uses an inline 4-ary SoA `MinHeap` with `@cold sift_up`. Our `graph/shortest_paths.blood` replaces the heap with an addressable doubly-linked 65-bucket `RadixHeap64` keyed by `std.f64.to_bits(d)` (`O(1)` decrease-key, zero duplicate entries), cutting Dijkstra time by `~21%` vs. our own 4-ary heap at `1,856 B` and `0` bounds traps.
- **Tarjan SCC `on_stack` trade-off:** Upstream drops the separate `on_stack` array and checks `comp_of[w] == NONE_IDX`. On dense `50K/250K` back-edge graphs, we measured the opposite: keeping a 1-byte `on_stack: Vec<u8>` (`50 KiB`, L1-resident) beat reading 4-byte `comp_of: Vec<i32>` (`200 KiB`) on every back-edge.
- **Slice extraction idiom:** Upstream uses `.slice_mut(0u64, n)` to establish length `n` directly at view creation. Adopting that across `core`, `search`, and `spatial` simplified our hoisted bounds proofs cleanly.

---

## 6. C-ABI FFI (`--emit cdylib`), Verification Tools & Wasm Notes

- **Zero-unsafe `--emit cdylib` (`ffi_spike`):** Compiles from `caps: []` Blood into a `229.3 KiB` `.dylib` (`214.1 KiB` `.so`) with an auto-generated C header (`ffi_spike/blood_algos_ffi.h`, byte-identical across `0.0.20` and `0.0.25` and drift-checked in CI). Its `_setjmp` trap firewall catches both assertion traps (`code=9`) and `(NULL, len>0)` slices cleanly without crashing Bun, recovering on the next call.
- **Current `@export` limits:** Exported functions cannot be generic, declare `fails`, or return `[T]`/`Vec<T>`. Our bridge works around this cleanly by accepting caller-owned TypedArrays plus an explicit `out_status: [u32]` (`1` = ok, `0` = invalid input/overflow/short buffer).
- **`@budget` belongs on test wrappers, not hot production helpers:** Placing `@budget(max_heap_allocs: 0, max_buffer_copies: 0)` on 11 private test helpers proves zero steady-state heap allocations and zero COW copies without suppressing production inlining.
- **Wasm compile note:** `wasm32-unknown-unknown --emit cdylib` compiles all Blood object units cleanly; final linking requires `wasm-ld`.

---

## 7. Ideas That Failed (and Why We Reverted Them)

Every dead end taught us something concrete about either the compiler or the hardware:

1. **Explicit `std.simd.f64x2` and `std.simd.f64x4` `.bitmask()` in `FlatRTree`:** `f64x2` in `run_knn_heap` retired `+3.90%` more instructions (`20.20M → 20.98M`) and regressed `line k=100` `p99` by `+21.2%` (`37.28 → 45.17 ms`). Later testing `std.simd.f64x4` (`load_slice` + `.bitmask()`) inside `search_into_slices` and `knn1_slices_m` compiled cleanly and matched bit-exact checksums, but regressed ARM64 NEON latency by **`-26%` on 1M box search** (`7.67 → 9.68 ms`) and **`-19%` on 100K kNN1** (`1.51 → 1.80 ms`) because NEON has no native `vmovmskpd` and each 4-lane load still carried slice bounds checks.
2. **Full 16-child descending insertion sort in `FlatRTree` kNN & `[u32; 128]` packed search queue:** Sorting all 16 children per internal node slowed `100K` uniform `k=1` by `+33%` (`1.51 → 2.01 ms`) because upper levels prune 13+ children after the first leaf; O(1) single-pass `best_idx` tracking beat full sorting across both uniform and clustered distributions. Bit-packing `[u32; 128]` queue entries also lost (`8.46` vs. `6.90–7.67 ms`) to plain `[u64; 256]` stack arrays due to shift/mask overhead.
3. **Sequential 1024-bucket MSB Hilbert sort:** `+12.4% / +13.1%` slower (`18.65M → 40.84M` instructions from histogram clears).
4. **Quantized `f32` internal R-Tree bounds:** Slowed `build` by `+20.9% / +19.9%` (`+6.70%` instructions) and didn't speed up `line k=100`—1M internal nodes already fit Apple M2 Max's 16 MiB L2.
5. **Rem's single-array Union-Find:** `+46.9%` slower (`3.99 → 5.86 ms`) than two-array path-halving + rank.
6. **Co-permuting `key_a`/`key_b` inside `radix_sort_u32_perm`:** Saved `-3.5%` instructions at `N=100K`, but added `+8 MiB` working set at `N=1M`, regressing `build-uniform-1M`.
7. **Zero-SMT BIR proof ceiling (`#1478`):** Indirect-index loops (permutation scatters in `radix_sort_u32_perm`, tree level pointers in `FlatRTree`) account for the remaining `3%–28%` unchecked loop sites until Blood's opt-in SMT backend lands.

---

## 8. Concrete Wishlist for the Blood Compiler & Stdlib

Verified against **`blood 0.0.25`**:

1. **Hoist / CSE redundant `buf_cow` uniqueness checks across non-escaping `mut` borrows:** Calling two `mut` methods on the same `Vec` field (`u.find(a); u.find(b); u.parent.view_of_mut()`) still emits redundant COW checks; manual hoisting flipped `union-find` from `0.92×` to **`1.09×` Rust**.
2. **Propagate sibling-slice length equality in BIR:** Knowing that two `Vec.filled(n, _)` buffers share length `n` would eliminate manual hoisted length guards and multi-slice register spills automatically without SMT.
3. **Prove pure inner loops inside effectful (`needs { ... }`) functions:** `spatial_par` jumped from `0%` to `97.4%` loop-proved only after we manually extracted pure helpers out of `needs { std.tasks.Tasks }` entrypoints (`4` effectful functions are still skipped wholesale).
4. **Unchecked-proven `std.simd` slice loads + lane comparison masks / movemask:** Would make safe NEON/AVX2 kernels actually beat scalar auto-vectorization instead of losing to `to_array` overhead.
5. **Add `std.f64.next_up` / `next_down` and hardware `fmaxnm`/`fminnm` lowering:** `0.0.24`/`0.0.25` already fixed `@budget` inlining on `std.f64.max` and the Linux `std.rt` LSan leak, while `std.f64.next_up` is still missing and `std.f64.max` still emits branchy NaN checks.
6. **Preserve caller `ASAN_OPTIONS` in `blood test --asan` and surface `llvm-profdata` version hints:** Honoring `ASAN_OPTIONS=detect_leaks=0` would allow `--asan` memory checking inside unprivileged containerd/seccomp pods without `SYS_PTRACE`, and hinting `xcrun llvm-profdata` / `llvm-profdata-18` avoids LLVM profile v10 merge confusion.
7. **Opt-in SMT verifier (`#1478`):** Would discharge the remaining `3%–27%` indirect-index loop checks in permutation sorts and tree traversals.
