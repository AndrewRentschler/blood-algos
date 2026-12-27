import { spawnSync } from "bun"
import { existsSync, mkdirSync, writeFileSync } from "node:fs"
import { loadavg } from "node:os"
import { bootstrapMedianCI, parsePositionalTag, parsePositiveIntFlag, REPO_ROOT, settleCanary } from "./ts/bench_common.ts"

mkdirSync(`${REPO_ROOT}/bench/results`, { recursive: true })

const args = process.argv.slice(2)
const tag = parsePositionalTag(args, "wave4-paired", ["--rounds"])
const rounds = parsePositiveIntFlag(args, "--rounds", 51)

type Engine = {
  lang: string
  bin: string
  flags: string
}

const engines: Engine[] = [
  { lang: "blood", bin: `${REPO_ROOT}/bench/out/bench_wave4`, flags: "blood --release --lto thin" },
  { lang: "c", bin: `${REPO_ROOT}/bench/c/wave4_bench`, flags: `clang -O3 ${process.arch === "arm64" ? "-mcpu=native" : "-march=native"} -flto=thin` },
  { lang: "rust", bin: `${REPO_ROOT}/bench/rust/wave4_rust`, flags: "rustc -O -C opt-level=3 -C target-cpu=native -C lto=thin -C codegen-units=1 -C panic=abort" },
  { lang: "rust-chk", bin: `${REPO_ROOT}/bench/rust/wave4_rust_chk`, flags: "rustc -O -C opt-level=3 -C target-cpu=native -C lto=thin -C codegen-units=1 -C panic=abort -C overflow-checks=yes" },
].filter(e => existsSync(e.bin))

if (engines.length === 0) {
  throw new Error("No wave4 binaries found. Run ./scripts/build_all.sh first.")
}

function runOne(bin: string, mode: string, reps = 1) {
  const res = spawnSync({ cmd: [bin, "--mode", mode, "--reps", String(reps)], stdout: "pipe", stderr: "pipe" })
  if (res.exitCode !== 0) throw new Error(`${bin} --mode ${mode} failed: ${res.stderr.toString()}`)
  const line = res.stdout.toString().trim().split("\n").at(-1)!
  const chk = line.match(/"checksum"\s*:\s*"?(\d+)"?/)?.[1] ?? ""
  const p = JSON.parse(line) as Record<string, unknown>
  return {
    median_ns: Number(p.median_ns),
    checksum: chk,
    allocs: p.allocs !== undefined ? Number(p.allocs) : undefined,
    copies: p.copies !== undefined ? Number(p.copies) : undefined,
  }
}

const JPS_BATCH = 1000
const specs = [
  { mode: "grid-edt", batch: 1 },
  { mode: "jps-plus-open", batch: JPS_BATCH },
  { mode: "jps-plus-maze", batch: JPS_BATCH },
  { mode: "goal-bounds-bake64", batch: 1 },
  { mode: "louvain", batch: 1 },
  { mode: "delaunay", batch: 1 },
]

const runCanary = () => {
  const cBin = `${REPO_ROOT}/bench/c/wave4_bench`
  const bin = existsSync(cBin) ? cBin : engines[0]!.bin
  return runOne(bin, "delaunay", 15).median_ns
}
const canaryBefore = settleCanary(runCanary, 4, 8)
const loadBefore = loadavg()

const fmt = (ns: number) => ns < 100_000 ? `${(ns / 1e3).toFixed(2)}us` : `${(ns / 1e6).toFixed(2)}ms`
const results = []

for (const sp of specs) {
  const samples: Record<string, number[]> = {}
  const checksums: Record<string, string> = {}
  let bAllocs = 0, bCopies = 0
  for (const e of engines) samples[e.lang] = []

  for (let r = 0; r < rounds; r++) {
    const start = r % engines.length
    for (let k = 0; k < engines.length; k++) {
      const e = engines[(start + k) % engines.length]!
      const out = runOne(e.bin, sp.mode, 1)
      if (checksums[e.lang] && checksums[e.lang] !== out.checksum) {
        throw new Error(`Checksum drift across rounds for ${sp.mode}/${e.lang}: ${checksums[e.lang]} vs ${out.checksum}`)
      }
      samples[e.lang]!.push(out.median_ns / sp.batch)
      checksums[e.lang] = out.checksum
      if (e.lang === "blood") {
        bAllocs = out.allocs ?? 0
        bCopies = out.copies ?? 0
      }
    }
  }

  const rows = engines.map(e => {
    const s = [...samples[e.lang]!].sort((a, b) => a - b)
    const n = s.length
    const [ci95_lo_ns, ci95_hi_ns] = bootstrapMedianCI(s)
    return {
      lang: e.lang,
      flags: e.flags,
      rounds: n,
      batch: sp.batch,
      median_ns: s[Math.floor(n / 2)]!,
      ci95_lo_ns,
      ci95_hi_ns,
      p95_ns: s[Math.floor(((n - 1) * 95) / 100)]!,
      p99_ns: s[Math.floor(((n - 1) * 99) / 100)]!,
      checksum: checksums[e.lang]!,
      ...(e.lang === "blood" ? { allocs: bAllocs, copies: bCopies } : {}),
    }
  })

  const bRow = rows.find(r => r.lang === "blood")!
  const allExact = rows.every(r => r.checksum === bRow.checksum)
  const parity = allExact ? "EXACT" : `DIFF(${rows.map(r => `${r.lang}:${r.checksum}`).join(",")})`
  results.push({ mode: sp.mode, batch: sp.batch, parity, rows })

  const summary = rows
    .map(r => {
      const ratio = r.lang === "blood" ? "" : ` (${(r.median_ns / bRow.median_ns).toFixed(2)}x)`
      return `${r.lang}=${fmt(r.median_ns)}[${fmt(r.ci95_lo_ns)}..${fmt(r.ci95_hi_ns)}]${ratio}`
    })
    .join("  ")
  console.log(`${sp.mode.padEnd(20)} [${parity.padEnd(5)}] alloc=${bAllocs} copy=${bCopies}  ${summary}`)
}

const canaryAfter = runCanary()
const loadAfter = loadavg()
const canaryDriftPct = ((canaryAfter - canaryBefore) / canaryBefore) * 100
const canaryOk = Math.abs(canaryDriftPct) <= 5.0
const outPath = `${REPO_ROOT}/bench/results/${tag}.json`
writeFileSync(outPath, JSON.stringify({
  tag,
  captured_at: new Date().toISOString(),
  host: `${process.platform}-${process.arch}`,
  rounds,
  load_before: loadBefore,
  load_after: loadAfter,
  canary_before_ns: canaryBefore,
  canary_after_ns: canaryAfter,
  canary_drift_pct: Number(canaryDriftPct.toFixed(2)),
  canary_ok: canaryOk,
  results,
}, null, 2))
console.log(`\nCanary: ${(canaryBefore / 1e6).toFixed(2)}ms -> ${(canaryAfter / 1e6).toFixed(2)}ms (drift ${canaryDriftPct.toFixed(2)}%, ok=${canaryOk})`)
console.log(`Saved ${outPath}`)
