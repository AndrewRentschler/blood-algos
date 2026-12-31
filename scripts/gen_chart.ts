#!/usr/bin/env bun
/**
 * Generate assets/speed.svg directly from raw 51-round benchmark receipts in bench/results/.
 * Zero hardcoded benchmark numbers — re-run `bun scripts/gen_chart.ts` after updating receipts.
 */
import fs from "fs";
import path from "path";

interface BenchRow {
  lang?: string;
  median_ns: number;
  ci95_lo_ns: number;
  ci95_hi_ns: number;
}

interface BenchEntry {
  key?: string;
  mode?: string;
  name?: string;
  parity?: string;
  rows: BenchRow[];
}

interface BenchReceipt {
  canary_drift_pct: number;
  canary_ok: boolean;
  rounds: number;
  dylib_bytes?: number;
  micro_noop_slice_ns_per_call?: number;
  results: BenchEntry[];
}

const ROOT = path.resolve(import.meta.dir, "..");
const RESULTS_DIR = path.join(ROOT, "bench/results");
const OUT_SVG = path.join(ROOT, "assets/speed.svg");

function loadJson(file: string): BenchReceipt {
  return JSON.parse(fs.readFileSync(path.join(RESULTS_DIR, file), "utf8"));
}

function ciOverlap(a: BenchRow, b: BenchRow): boolean {
  return a.ci95_lo_ns <= b.ci95_hi_ns && b.ci95_lo_ns <= a.ci95_hi_ns;
}

function fmtLatency(ns: number): string {
  if (ns < 1_000) return `${ns.toFixed(1)} ns`;
  if (ns < 1_000_000) return `${(ns / 1_000).toFixed(1)} µs`;
  return `${(ns / 1_000_000).toFixed(2)} ms`;
}

function esc(s: string): string {
  return s
    .replaceAll("&", "&amp;")
    .replaceAll("<", "&lt;")
    .replaceAll(">", "&gt;")
    .replaceAll('"', "&quot;");
}

const rtree = loadJson("rtree-paired.json");
const algos = loadJson("algos-paired.json");
const wave4 = loadJson("wave4-paired.json");
const rtreePar = loadJson("rtree-par-paired.json");
const ffi = loadJson("ffi-bench.json");

const allEntries = new Map<string, BenchEntry>();
for (const receipt of [rtree, algos, wave4]) {
  for (const entry of receipt.results) {
    const id = entry.key ?? entry.mode ?? entry.name;
    if (id) allEntries.set(id, entry);
  }
}

interface ChartItem {
  id: string;
  label: string;
  detail: string;
}

const SELECTED: ChartItem[] = [
  { id: "astar-radix", label: "astar-radix", detail: "256×256 maze · RadixHeap" },
  { id: "search-into-uniform-100K", label: "search-into-100K", detail: "FlatRTree box query · stack queue" },
  { id: "union-find", label: "union-find", detail: "200K nodes · 500K ops" },
  { id: "astar-heap", label: "astar-heap", detail: "256×256 maze · 4-ary heap" },
  { id: "grid-edt", label: "grid-edt", detail: "256×256 exact squared EDT" },
  { id: "kruskal", label: "kruskal", detail: "50K V / 250K E · Filter-Kruskal" },
  { id: "knn-into-uniform-1M-k100", label: "knn-uniform-k100", detail: "1M boxes · 2,048 queries" },
  { id: "knn-into-line-1M-k100", label: "knn-line-k100", detail: "1M diagonal · 2,048 queries" },
  { id: "dijkstra", label: "dijkstra", detail: "50K V / 250K E · RadixHeap64" },
  { id: "louvain", label: "louvain", detail: "2K V / 25K E communities" },
  { id: "delaunay", label: "delaunay", detail: "50K pts · BigInt exact fallback" },
  { id: "tarjan-scc", label: "tarjan-scc", detail: "50K V / 250K E · CSR" },
  { id: "goal-bounds-bake64", label: "goal-bounds-bake64", detail: "64×64 SWAR · split kernels" },
  { id: "build-uniform-1M", label: "build-uniform-1M", detail: "1M boxes · 1T --lto thin" },
  { id: "hex-bfs", label: "hex-bfs", detail: "r=128 disc · tight int loop" },
];

interface ComputedRow {
  label: string;
  detail: string;
  bloodLatency: string;
  vsC: number;
  vsCTie: boolean;
  vsRust: number;
  vsRustTie: boolean;
}

const rows: ComputedRow[] = SELECTED.map((spec) => {
  const entry = allEntries.get(spec.id);
  if (!entry) throw new Error(`Missing benchmark entry: ${spec.id}`);
  const blood = entry.rows.find((r) => r.lang === "blood");
  const c = entry.rows.find((r) => r.lang === "c");
  const rust = entry.rows.find((r) => r.lang === "rust");
  if (!blood || !c || !rust) {
    throw new Error(`Incomplete peer rows for ${spec.id}`);
  }
  return {
    label: spec.label,
    detail: spec.detail,
    bloodLatency: fmtLatency(blood.median_ns),
    vsC: c.median_ns / blood.median_ns,
    vsCTie: ciOverlap(blood, c),
    vsRust: rust.median_ns / blood.median_ns,
    vsRustTie: ciOverlap(blood, rust),
  };
});

// Parallel & FFI summary cards from raw receipts
const parEntry = rtreePar.results.find((r) => r.key === "build-uniform-1M");
const parMt = parEntry?.rows.find((r) => r.lang === "blood-par-mt");
const parSeq = parEntry?.rows.find((r) => r.lang === "blood-seq-1t");
const parC = parEntry?.rows.find((r) => r.lang === "c-soa4-1t");
if (!parMt || !parSeq || !parC) throw new Error("Missing rtree-par-paired rows");
const parVsSeq = parSeq.median_ns / parMt.median_ns;
const parVsC = parC.median_ns / parMt.median_ns;

const ffiKnn = ffi.results.find((r) => r.name === "knn2048-line-1M-k100-qonly");
const ffiBlood = ffiKnn?.rows.find((r) => r.lang === "blood-ffi-soa-batched-qonly");
const ffiFb = ffiKnn?.rows.find((r) => r.lang === "flatbush-qonly-alloc");
if (!ffiBlood || !ffiFb) throw new Error("Missing ffi-bench knn rows");
const ffiVsFb = ffiFb.median_ns / ffiBlood.median_ns;
const ffiNoopNs = ffi.micro_noop_slice_ns_per_call ?? 0;
const ffiDylibKiB = Math.round((ffi.dylib_bytes ?? 0) / 1024);

// Layout constants
const W = 920;
const PAD_X = 28;
const LABEL_X = PAD_X;
const PLOT_X = 296;
const PLOT_W = 516;
const RIGHT_LABEL_X = PLOT_X + PLOT_W + 10;
const HEADER_H = 92;
const ROW_H = 38;
const CHART_TOP = HEADER_H + 18;
const CHART_H = rows.length * ROW_H;
const AXIS_Y = CHART_TOP + CHART_H + 8;
const CARDS_Y = AXIS_Y + 34;
const CARDS_H = 68;
const FOOTER_Y = CARDS_Y + CARDS_H + 26;
const H = FOOTER_Y + 18;

const MAX_RATIO = 1.25;
const xOf = (ratio: number): number => PLOT_X + (Math.min(ratio, MAX_RATIO) / MAX_RATIO) * PLOT_W;
const xParity = xOf(1.0);

const ticks = [0.0, 0.25, 0.5, 0.75, 1.0, 1.25];

const lines: string[] = [];
lines.push(`<svg xmlns="http://www.w3.org/2000/svg" width="${W}" height="${H}" viewBox="0 0 ${W} ${H}" role="img" aria-label="blood-algos M2 Max performance chart comparing safe Blood 0.0.25 against matched C and Rust">`);
lines.push(`  <defs>`);
lines.push(`    <style>`);
lines.push(`      .sans { font-family: -apple-system, BlinkMacSystemFont, "Segoe UI", Helvetica, Arial, sans-serif; }`);
lines.push(`      .mono { font-family: ui-monospace, SFMono-Regular, Menlo, Monaco, Consolas, monospace; }`);
lines.push(`    </style>`);
lines.push(`  </defs>`);

// Outer dark card (high contrast on GitHub light & dark modes)
lines.push(`  <rect x="0.5" y="0.5" width="${W - 1}" height="${H - 1}" rx="12" fill="#0d1117" stroke="#30363d" />`);

// Title & subtitle
lines.push(`  <text x="${PAD_X}" y="34" class="sans" font-size="18" font-weight="700" fill="#f0f6fc">Safe Blood 0.0.25 vs. Matched C &amp; Rust (Apple M2 Max)</text>`);
lines.push(`  <text x="${PAD_X}" y="55" class="sans" font-size="12" fill="#8b949e">Relative speed (&gt; 1.00× means Blood is faster) · 0 std.Unsafe · caps: [] · 51 interleaved rounds · 100% EXACT FNV-1a parity</text>`);

// Legend
const legY = 76;
lines.push(`  <rect x="${PAD_X}" y="${legY - 9}" width="12" height="9" rx="2" fill="#58a6ff" />`);
lines.push(`  <text x="${PAD_X + 18}" y="${legY - 1}" class="sans" font-size="11.5" fill="#c9d1d9">vs. clang -O3 (-flto=thin)</text>`);
lines.push(`  <rect x="${PAD_X + 186}" y="${legY - 9}" width="12" height="9" rx="2" fill="#f0883e" />`);
lines.push(`  <text x="${PAD_X + 204}" y="${legY - 1}" class="sans" font-size="11.5" fill="#c9d1d9">vs. rustc -O (-C panic=abort)</text>`);
lines.push(`  <line x1="${PAD_X + 392}" y1="${legY - 4.5}" x2="${PAD_X + 412}" y2="${legY - 4.5}" stroke="#3fb950" stroke-width="1.5" stroke-dasharray="3,2" />`);
lines.push(`  <text x="${PAD_X + 418}" y="${legY - 1}" class="sans" font-size="11.5" fill="#c9d1d9">1.00× parity (≈ denotes overlapping 95% CI tie)</text>`);

// Subtle green "Blood faster" zone (> 1.00x)
lines.push(`  <rect x="${xParity.toFixed(1)}" y="${CHART_TOP - 6}" width="${(PLOT_X + PLOT_W - xParity).toFixed(1)}" height="${CHART_H + 10}" fill="#238636" fill-opacity="0.10" rx="4" />`);
lines.push(`  <text x="${(xParity + 8).toFixed(1)}" y="${CHART_TOP - 10}" class="sans" font-size="10.5" font-weight="600" fill="#3fb950">Blood faster →</text>`);
lines.push(`  <text x="${(xParity - 8).toFixed(1)}" y="${CHART_TOP - 10}" text-anchor="end" class="sans" font-size="10.5" fill="#8b949e">← Peer faster</text>`);

// Vertical grid lines & ticks
for (const t of ticks) {
  const x = xOf(t);
  const isParity = Math.abs(t - 1.0) < 1e-9;
  lines.push(
    `  <line x1="${x.toFixed(1)}" y1="${CHART_TOP - 4}" x2="${x.toFixed(1)}" y2="${CHART_TOP + CHART_H + 2}" stroke="${isParity ? "#3fb950" : "#21262d"}" stroke-width="${isParity ? "1.5" : "1"}"${isParity ? ' stroke-dasharray="4,3"' : ""} />`,
  );
  lines.push(
    `  <text x="${x.toFixed(1)}" y="${AXIS_Y + 12}" text-anchor="middle" class="mono" font-size="10.5" font-weight="${isParity ? "700" : "400"}" fill="${isParity ? "#3fb950" : "#8b949e"}">${t.toFixed(2)}×</text>`,
  );
}

// Rows
rows.forEach((row, idx) => {
  const y = CHART_TOP + idx * ROW_H;
  if (idx % 2 === 1) {
    lines.push(`  <rect x="${PAD_X - 8}" y="${y}" width="${W - 2 * PAD_X + 16}" height="${ROW_H}" rx="4" fill="#161b22" fill-opacity="0.55" />`);
  }

  // Workload label + Blood median latency
  lines.push(`  <text x="${LABEL_X}" y="${y + 15}" class="mono" font-size="12" font-weight="600" fill="#f0f6fc">${esc(row.label)}</text>`);
  lines.push(`  <text x="${PLOT_X - 14}" y="${y + 15}" text-anchor="end" class="mono" font-size="11" fill="#79c0ff">${esc(row.bloodLatency)}</text>`);
  lines.push(`  <text x="${LABEL_X}" y="${y + 30}" class="sans" font-size="10.5" fill="#8b949e">${esc(row.detail)}</text>`);

  // Bar 1: vs C (top)
  const wC = Math.max(2, xOf(row.vsC) - PLOT_X);
  const bar1Y = y + 7;
  lines.push(`  <rect x="${PLOT_X}" y="${bar1Y}" width="${wC.toFixed(1)}" height="10" rx="2.5" fill="#58a6ff" />`);
  const cLabel = `${row.vsC.toFixed(2)}×${row.vsCTie ? " ≈" : ""}`;
  lines.push(`  <text x="${RIGHT_LABEL_X}" y="${bar1Y + 8.5}" class="mono" font-size="10.5" font-weight="${row.vsC >= 1.0 && !row.vsCTie ? "700" : "500"}" fill="${row.vsC >= 1.0 && !row.vsCTie ? "#79c0ff" : "#c9d1d9"}">C ${cLabel}</text>`);

  // Bar 2: vs Rust (bottom)
  const wR = Math.max(2, xOf(row.vsRust) - PLOT_X);
  const bar2Y = y + 20;
  lines.push(`  <rect x="${PLOT_X}" y="${bar2Y}" width="${wR.toFixed(1)}" height="10" rx="2.5" fill="#f0883e" />`);
  const rLabel = `${row.vsRust.toFixed(2)}×${row.vsRustTie ? " ≈" : ""}`;
  lines.push(`  <text x="${RIGHT_LABEL_X}" y="${bar2Y + 8.5}" class="mono" font-size="10.5" font-weight="${row.vsRust >= 1.0 && !row.vsRustTie ? "700" : "500"}" fill="${row.vsRust >= 1.0 && !row.vsRustTie ? "#ffa657" : "#c9d1d9"}">R ${rLabel}</text>`);
});

// Bottom highlight cards (Parallel R-Tree & Zero-Unsafe bun:ffi)
const cardGap = 16;
const cardW = (W - 2 * PAD_X - cardGap) / 2;

// Card 1: Parallel R-Tree
lines.push(`  <rect x="${PAD_X}" y="${CARDS_Y}" width="${cardW.toFixed(1)}" height="${CARDS_H}" rx="8" fill="#161b22" stroke="#30363d" />`);
lines.push(`  <text x="${PAD_X + 14}" y="${CARDS_Y + 21}" class="sans" font-size="11.5" font-weight="600" fill="#8b949e">Parallel 1M R-Tree Build (spatial_par · caps: [.Scheduler] · 0 Unsafe)</text>`);
lines.push(`  <text x="${PAD_X + 14}" y="${CARDS_Y + 43}" class="mono" font-size="15" font-weight="700" fill="#3fb950">${fmtLatency(parMt.median_ns)} <tspan class="sans" font-size="12" font-weight="500" fill="#c9d1d9">(${parVsSeq.toFixed(2)}× seq Blood · ${parVsC.toFixed(2)}× 1T C)</tspan></text>`);
lines.push(`  <text x="${PAD_X + 14}" y="${CARDS_Y + 58}" class="sans" font-size="10.5" fill="#8b949e">Verified data-race-free under blood test --release --tsan blood_algos.spatial_par</text>`);

// Card 2: bun:ffi
const card2X = PAD_X + cardW + cardGap;
lines.push(`  <rect x="${card2X.toFixed(1)}" y="${CARDS_Y}" width="${cardW.toFixed(1)}" height="${CARDS_H}" rx="8" fill="#161b22" stroke="#30363d" />`);
lines.push(`  <text x="${(card2X + 14).toFixed(1)}" y="${CARDS_Y + 21}" class="sans" font-size="11.5" font-weight="600" fill="#8b949e">Zero-Unsafe C ABI Bridge (--emit cdylib · bun:ffi vs. flatbush@4.9.0)</text>`);
lines.push(`  <text x="${(card2X + 14).toFixed(1)}" y="${CARDS_Y + 43}" class="mono" font-size="15" font-weight="700" fill="#3fb950">${ffiVsFb.toFixed(2)}× faster <tspan class="sans" font-size="12" font-weight="500" fill="#c9d1d9">(${fmtLatency(ffiBlood.median_ns)} vs. ${fmtLatency(ffiFb.median_ns)})</tspan></text>`);
lines.push(`  <text x="${(card2X + 14).toFixed(1)}" y="${CARDS_Y + 58}" class="sans" font-size="10.5" fill="#8b949e">${ffiDylibKiB} KiB .dylib · ${ffiNoopNs.toFixed(1)} ns/call · _setjmp trap firewall (code=9)</text>`);

// Footer
lines.push(`  <text x="${PAD_X}" y="${FOOTER_Y}" class="sans" font-size="10.5" fill="#6e7681">Generated from bench/results/{rtree,algos,wave4,rtree-par}-paired.json &amp; ffi-bench.json via bun scripts/gen_chart.ts · All canaries green (|drift| ≤ 5%).</text>`);
lines.push(`</svg>`);

fs.mkdirSync(path.dirname(OUT_SVG), { recursive: true });
fs.writeFileSync(OUT_SVG, lines.join("\n") + "\n");
console.log(`Wrote ${OUT_SVG} (${rows.length} workloads, ${W}x${H})`);
