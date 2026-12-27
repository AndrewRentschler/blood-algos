import { spawnSync } from "bun"
import { existsSync, mkdirSync, writeFileSync } from "node:fs"
import { loadavg } from "node:os"
import { bootstrapMedianCI, parsePositionalTag, parsePositiveIntFlag, REPO_ROOT, settleCanary } from "./ts/bench_common.ts"

mkdirSync(`${REPO_ROOT}/bench/results`, { recursive: true })

type RawOut = { median_ns: number; checksum: string }

function runOne(cmd: string[]): RawOut {
  const res = spawnSync({ cmd, stdout: "pipe", stderr: "pipe" })
  if (res.exitCode !== 0) {
    throw new Error(`Command failed (${res.exitCode}): ${cmd.join(" ")}\n${res.stderr.toString()}\n${res.stdout.toString()}`)
  }
  const line = res.stdout.toString().trim().split("\n").at(-1)!
  const chk = line.match(/"checksum"\s*:\s*"?(\d+)"?/)?.[1] ?? ""
  const p = JSON.parse(line) as Record<string, unknown>
  return { median_ns: Number(p.median_ns), checksum: chk }
}

const args = process.argv.slice(2)
const tag = parsePositionalTag(args, "rtree-par-paired", ["--rounds"])
const rounds = parsePositiveIntFlag(args, "--rounds", 51)

const cBin = `${REPO_ROOT}/bench/c/rtree_bench_soa4`
const hasC = existsSync(cBin)
const canaryCmd = hasC
  ? [cBin, "--mode", "build", "--dist", "uniform", "--n", "500000", "--reps", "21"]
  : [`${REPO_ROOT}/bench/out/bench_rtree`, "--mode", "build", "--dist", "uniform", "--n", "500000", "--reps", "21"]
const canaryBefore = settleCanary(() => runOne(canaryCmd).median_ns, 4, 8)
const loadBefore = loadavg()

const results = []
for (const dist of ["uniform", "line"] as const) {
  const cmds: Array<[string, string[]]> = [
    ["blood-par-mt", [`${REPO_ROOT}/bench/out/bench_rtree_par`, "--dist", dist, "--n", "1000000", "--reps", "1"]],
    ["blood-seq-1t", [`${REPO_ROOT}/bench/out/bench_rtree`, "--mode", "build", "--dist", dist, "--n", "1000000", "--reps", "1"]],
  ]
  if (hasC) cmds.push(["c-soa4-1t", [cBin, "--mode", "build", "--dist", dist, "--n", "1000000", "--reps", "1"]])
  const buckets = new Map<string, { samples: number[]; checksum: string }>(cmds.map(([k]) => [k, { samples: [], checksum: "" }]))
  for (let r = 0; r < rounds; r++) {
    for (let j = 0; j < cmds.length; j++) {
      const [label, cmd] = cmds[(r + j) % cmds.length]!
      const out = runOne(cmd)
      const b = buckets.get(label)!
      if (b.checksum && b.checksum !== out.checksum) {
        throw new Error(`Checksum drift across rounds for build-${dist}/${label}: ${b.checksum} vs ${out.checksum}`)
      }
      b.samples.push(out.median_ns)
      b.checksum = out.checksum
    }
  }
  const rows = cmds.map(([label]) => {
    const b = buckets.get(label)!
    const sorted = [...b.samples].sort((x, y) => x - y)
    const n = sorted.length
    const [ci95_lo_ns, ci95_hi_ns] = bootstrapMedianCI(sorted)
    return {
      lang: label,
      dist,
      rounds: n,
      median_ns: sorted[Math.floor(n / 2)]!,
      ci95_lo_ns,
      ci95_hi_ns,
      p95_ns: sorted[Math.floor(((n - 1) * 95) / 100)]!,
      p99_ns: sorted[Math.floor(((n - 1) * 99) / 100)]!,
      checksum: b.checksum,
    }
  })
  const bc = rows[0]!.checksum
  const mm = rows.filter(r => r.checksum !== bc).map(r => `${r.lang}:${r.checksum}!=${bc}`)
  const parity = mm.length === 0 ? "EXACT" : `DIFF(${mm.join(",")})`
  results.push({ key: `build-${dist}-1M`, parity, rows })
  const fmt = (ns: number) => `${(ns / 1e6).toFixed(2)}ms`
  const b0 = rows[0]!.median_ns
  console.log(`build-${dist.padEnd(7)} [${parity.padEnd(6)}]  ` + rows.map(r => `${r.lang}=${fmt(r.median_ns)}[${fmt(r.ci95_lo_ns)}..${fmt(r.ci95_hi_ns)}]/p99:${fmt(r.p99_ns)}(${(r.median_ns / b0).toFixed(2)}x)`).join("  "))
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
  note: "blood-par-mt uses std.tasks (caps: [.Scheduler], multi-threaded); blood-seq-1t and c-soa4-1t are single-threaded baselines (no OpenMP/pthreads C peer built).",
  rounds,
  load_before: loadBefore,
  load_after: loadAfter,
  canary_before_ns: canaryBefore,
  canary_after_ns: canaryAfter,
  canary_drift_pct: Number(canaryDriftPct.toFixed(2)),
  canary_ok: canaryOk,
  results,
}, null, 2))
console.log(`\nCanary (c-soa4 500K): ${(canaryBefore / 1e6).toFixed(2)}ms -> ${(canaryAfter / 1e6).toFixed(2)}ms (drift ${canaryDriftPct.toFixed(2)}%, ok=${canaryOk})`)
console.log(`Saved ${outPath}`)
