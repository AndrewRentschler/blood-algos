import { spawnSync } from "bun"
import { existsSync, mkdirSync, writeFileSync } from "node:fs"
import { loadavg } from "node:os"
import { bootstrapMedianCI, parsePositionalTag, parsePositiveIntFlag, REPO_ROOT, settleCanary } from "./ts/bench_common.ts"

mkdirSync(`${REPO_ROOT}/bench/results`, { recursive: true })

type RawOut = { median_ns: number; checksum: string; allocs?: number; copies?: number }
type Row = {
  lang: string
  mode: string
  rounds: number
  median_ns: number
  ci95_lo_ns: number
  ci95_hi_ns: number
  p95_ns: number
  p99_ns: number
  checksum: string
  allocs?: number
  copies?: number
}

function runOne(cmd: string[]): RawOut {
  const res = spawnSync({ cmd, stdout: "pipe", stderr: "pipe" })
  if (res.exitCode !== 0) {
    throw new Error(`Command failed (${res.exitCode}): ${cmd.join(" ")}\n${res.stderr.toString()}\n${res.stdout.toString()}`)
  }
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

const args = process.argv.slice(2)
const tag = parsePositionalTag(args, "algos-paired")
const rounds = parsePositiveIntFlag(args, "--rounds", 51)
const onlyRaw = args.indexOf("--only")
const onlyVal = onlyRaw >= 0 ? args[onlyRaw + 1] : undefined
const onlyModes = onlyVal && !onlyVal.startsWith("--") ? onlyVal.split(",") : null

const allModes = ["astar-radix", "astar-heap", "hex-bfs", "hex-weighted", "union-find", "tarjan-scc", "dijkstra", "kruskal"]
const modes = onlyModes ?? allModes

const cBin = `${REPO_ROOT}/bench/c/algos_bench`
const rustChkBin = `${REPO_ROOT}/bench/rust/algos_rust_chk`
const rustBin = `${REPO_ROOT}/bench/rust/algos_rust`
const hasC = existsSync(cBin)
const hasRustChk = existsSync(rustChkBin)
const hasRust = existsSync(rustBin)

const canaryCmd = hasC
  ? [cBin, "--mode", "dijkstra", "--reps", "41"]
  : [`${REPO_ROOT}/bench/out/bench_algos`, "--mode", "dijkstra", "--reps", "41"]
const canaryBefore = settleCanary(() => runOne(canaryCmd).median_ns, 8, 16)
const loadBefore = loadavg()

const results: Array<{ mode: string; parity: string; rows: Row[] }> = []
for (const mode of modes) {
  const cmds: Array<[string, string[]]> = [
    ["blood", [`${REPO_ROOT}/bench/out/bench_algos`, "--mode", mode, "--reps", "1"]],
  ]
  if (hasC) cmds.push(["c", [cBin, "--mode", mode, "--reps", "1"]])
  if (hasRustChk) cmds.push(["rust-chk", [rustChkBin, "--mode", mode, "--reps", "1"]])
  if (hasRust) cmds.push(["rust", [rustBin, "--mode", mode, "--reps", "1"]])
  const buckets = new Map<string, { samples: number[]; checksum: string; allocs?: number; copies?: number }>()
  for (const [label] of cmds) buckets.set(label, { samples: [], checksum: "" })
  for (let r = 0; r < rounds; r++) {
    for (let j = 0; j < cmds.length; j++) {
      const [label, cmd] = cmds[(r + j) % cmds.length]!
      const out = runOne(cmd)
      const b = buckets.get(label)!
      if (b.checksum && b.checksum !== out.checksum) {
        throw new Error(`Checksum drift across rounds for ${mode}/${label}: ${b.checksum} vs ${out.checksum}`)
      }
      b.samples.push(out.median_ns)
      b.checksum = out.checksum
      if (out.allocs !== undefined) b.allocs = out.allocs
      if (out.copies !== undefined) b.copies = out.copies
    }
  }
  const rows: Row[] = cmds.map(([label]) => {
    const b = buckets.get(label)!
    const sorted = [...b.samples].sort((x, y) => x - y)
    const n = sorted.length
    const [ci95_lo_ns, ci95_hi_ns] = bootstrapMedianCI(sorted)
    return {
      lang: label,
      mode,
      rounds: n,
      median_ns: sorted[Math.floor(n / 2)]!,
      ci95_lo_ns,
      ci95_hi_ns,
      p95_ns: sorted[Math.floor(((n - 1) * 95) / 100)]!,
      p99_ns: sorted[Math.floor(((n - 1) * 99) / 100)]!,
      checksum: b.checksum,
      allocs: b.allocs,
      copies: b.copies,
    }
  })
  const bc = rows[0]!.checksum
  const mm = rows.filter(r => r.checksum !== bc).map(r => `${r.lang}:${r.checksum}!=${bc}`)
  const parity = mm.length === 0 ? "EXACT" : `DIFF(${mm.join(",")})`
  results.push({ mode, parity, rows })
  const fmt = (ns: number) => `${(ns / 1e6).toFixed(2)}ms`
  const b0 = rows[0]!.median_ns
  const line = rows.map(r => `${r.lang}=${fmt(r.median_ns)}[${fmt(r.ci95_lo_ns)}..${fmt(r.ci95_hi_ns)}]/p99:${fmt(r.p99_ns)}(${(r.median_ns / b0).toFixed(2)}x)`).join("  ")
  const allocInfo = rows[0]!.allocs !== undefined ? ` alloc=${rows[0]!.allocs} copy=${rows[0]!.copies}` : ""
  console.log(`${mode.padEnd(14)} [${parity.padEnd(6)}]${allocInfo}  ${line}`)
}

const canaryAfter = runOne(canaryCmd).median_ns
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
  flags: {
    blood: "--release --lto thin",
    c: `clang -O3 ${process.arch === "arm64" ? "-mcpu=native" : "-march=native"} -flto=thin`,
    rust: "rustc -O -C opt-level=3 -C target-cpu=native -C lto=thin -C codegen-units=1 -C panic=abort",
  },
  results,
}, null, 2))
console.log(`\nCanary: ${(canaryBefore / 1e6).toFixed(2)}ms -> ${(canaryAfter / 1e6).toFixed(2)}ms (drift ${canaryDriftPct.toFixed(2)}%, ok=${canaryOk}) load=${loadBefore.map(x => x.toFixed(2)).join("/")} -> ${loadAfter.map(x => x.toFixed(2)).join("/")}`)
console.log(`Saved ${outPath}`)
