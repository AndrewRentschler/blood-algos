import { spawnSync } from "bun"
import { existsSync, mkdirSync, readFileSync, rmSync, statSync, writeFileSync } from "node:fs"
import { loadavg } from "node:os"
import { bootstrapMedianCI, parsePositionalTag, parsePositiveIntFlag, REPO_ROOT, settleCanary } from "./ts/bench_common.ts"

mkdirSync(`${REPO_ROOT}/bench/results`, { recursive: true })
mkdirSync(`${REPO_ROOT}/bench/out/pgo`, { recursive: true })

const args = process.argv.slice(2)
const tag = parsePositionalTag(args, "toolchain-pgo", ["--rounds"])
const rounds = parsePositiveIntFlag(args, "--rounds", 51)
const skipBuild = args.includes("--skip-build")

const bloodEnv = { ...process.env, PATH: `${process.env.PATH ?? ""}:${process.env.HOME}/.blood/bin` }

function exec(cmd: string[], env = bloodEnv) {
  const res = spawnSync({ cmd, cwd: REPO_ROOT, env, stdout: "pipe", stderr: "pipe" })
  if (res.exitCode !== 0) {
    throw new Error(`Command failed (${res.exitCode}): ${cmd.join(" ")}\n${res.stderr.toString()}\n${res.stdout.toString()}`)
  }
  return res.stdout.toString()
}

function mergeProfdata(rawFiles: string[], outPath: string) {
  const candidates: string[][] = [
    ["/opt/homebrew/opt/llvm/bin/llvm-profdata", "merge", "-output", outPath, ...rawFiles],
    ["llvm-profdata", "merge", "-output", outPath, ...rawFiles],
    ["llvm-profdata-22", "merge", "-output", outPath, ...rawFiles],
    ["llvm-profdata-20", "merge", "-output", outPath, ...rawFiles],
    ["llvm-profdata-19", "merge", "-output", outPath, ...rawFiles],
    ["llvm-profdata-18", "merge", "-output", outPath, ...rawFiles],
    ["/usr/lib/llvm-18/bin/llvm-profdata", "merge", "-output", outPath, ...rawFiles],
    ["xcrun", "llvm-profdata", "merge", "-output", outPath, ...rawFiles],
  ]
  const errs: string[] = []
  for (const cmd of candidates) {
    try {
      const res = spawnSync({ cmd, cwd: REPO_ROOT, env: bloodEnv, stdout: "pipe", stderr: "pipe" })
      if (res.exitCode === 0 && existsSync(outPath)) return cmd[0]!
      errs.push(`${cmd[0]}: ${res.stderr.toString().trim()}`)
    } catch (e) {
      errs.push(`${cmd[0]}: ${String(e)}`)
    }
  }
  throw new Error(`Could not merge profraw files with any llvm-profdata:\n${errs.join("\n")}`)
}

const pgoDir = `${REPO_ROOT}/bench/out/pgo`
const bins = {
  rtree_off: `${pgoDir}/bench_rtree_off`,
  rtree_thin: `${pgoDir}/bench_rtree_thin`,
  rtree_full: `${pgoDir}/bench_rtree_full`,
  rtree_gen: `${pgoDir}/bench_rtree_gen`,
  rtree_thin_pgo: `${pgoDir}/bench_rtree_thin_pgo`,
  rtree_full_pgo: `${pgoDir}/bench_rtree_full_pgo`,
  algos_off: `${pgoDir}/bench_algos_off`,
  algos_thin: `${pgoDir}/bench_algos_thin`,
  algos_full: `${pgoDir}/bench_algos_full`,
  algos_gen: `${pgoDir}/bench_algos_gen`,
  algos_thin_pgo: `${pgoDir}/bench_algos_thin_pgo`,
  algos_full_pgo: `${pgoDir}/bench_algos_full_pgo`,
}

const profToolMarker = `${pgoDir}/prof_tool.txt`
let profTool = "xcrun"
const requiredBuilt = [
  bins.rtree_off, bins.rtree_thin, bins.rtree_full, bins.rtree_thin_pgo, bins.rtree_full_pgo,
  bins.algos_off, bins.algos_thin, bins.algos_full, bins.algos_thin_pgo, bins.algos_full_pgo,
]

if (skipBuild && requiredBuilt.every(p => existsSync(p))) {
  if (existsSync(profToolMarker)) profTool = readFileSync(profToolMarker, "utf8").trim() || profTool
  console.log("[1-3/4] Reusing prebuilt LTO/PGO binaries in bench/out/pgo (--skip-build)...")
} else {
  rmSync(pgoDir, { recursive: true, force: true })
  mkdirSync(pgoDir, { recursive: true })

  console.log("[1/4] Building off, thin, full, and PGO-generate Blood binaries...")
  exec(["blood", "build", "bench_rtree", "--release", "--lto", "off", "-o", bins.rtree_off])
  exec(["blood", "build", "bench_rtree", "--release", "--lto", "thin", "-o", bins.rtree_thin])
  exec(["blood", "build", "bench_rtree", "--release", "--lto", "full", "-o", bins.rtree_full])
  exec(["blood", "build", "bench_rtree", "--release", "--lto", "thin", "--pgo", `generate=${pgoDir}/rtree_raw`, "-o", bins.rtree_gen])
  exec(["blood", "build", "bench_algos", "--release", "--lto", "off", "-o", bins.algos_off])
  exec(["blood", "build", "bench_algos", "--release", "--lto", "thin", "-o", bins.algos_thin])
  exec(["blood", "build", "bench_algos", "--release", "--lto", "full", "-o", bins.algos_full])
  exec(["blood", "build", "bench_algos", "--release", "--lto", "thin", "--pgo", `generate=${pgoDir}/algos_raw`, "-o", bins.algos_gen])

  console.log("[2/4] Collecting representative PGO training profiles...")
  mkdirSync(`${pgoDir}/rtree_raw`, { recursive: true })
  mkdirSync(`${pgoDir}/algos_raw`, { recursive: true })
  const rtreeTrain: string[][] = [
    ["--mode", "build", "--dist", "uniform", "--n", "1000000", "--reps", "2"],
    ["--mode", "knn-into", "--dist", "uniform", "--n", "1000000", "--k", "1", "--queries", "2048", "--reps", "3"],
    ["--mode", "knn-into", "--dist", "line", "--n", "1000000", "--k", "100", "--queries", "2048", "--reps", "2"],
  ]
  const rtreeRaws: string[] = []
  for (let i = 0; i < rtreeTrain.length; i++) {
    const f = `${pgoDir}/rtree_raw/r${i}.profraw`
    exec([bins.rtree_gen, ...rtreeTrain[i]!], { ...bloodEnv, LLVM_PROFILE_FILE: f })
    rtreeRaws.push(f)
  }
  const algosTrain = ["astar-radix", "astar-heap", "hex-bfs", "hex-weighted", "dijkstra", "kruskal", "tarjan-scc", "union-find"]
  const algosRaws: string[] = []
  for (let i = 0; i < algosTrain.length; i++) {
    const f = `${pgoDir}/algos_raw/a${i}.profraw`
    exec([bins.algos_gen, "--mode", algosTrain[i]!, "--reps", "3"], { ...bloodEnv, LLVM_PROFILE_FILE: f })
    algosRaws.push(f)
  }

  const rtreeProf = `${pgoDir}/rtree.profdata`
  const algosProf = `${pgoDir}/algos.profdata`
  profTool = mergeProfdata(rtreeRaws, rtreeProf)
  mergeProfdata(algosRaws, algosProf)
  writeFileSync(profToolMarker, profTool + "\n")

  console.log(`[3/4] Rebuilding PGO-optimized binaries (merged via ${profTool})...`)
  exec(["blood", "build", "bench_rtree", "--release", "--lto", "thin", "--pgo", `use=${rtreeProf}`, "-o", bins.rtree_thin_pgo])
  exec(["blood", "build", "bench_rtree", "--release", "--lto", "full", "--pgo", `use=${rtreeProf}`, "-o", bins.rtree_full_pgo])
  exec(["blood", "build", "bench_algos", "--release", "--lto", "thin", "--pgo", `use=${algosProf}`, "-o", bins.algos_thin_pgo])
  exec(["blood", "build", "bench_algos", "--release", "--lto", "full", "--pgo", `use=${algosProf}`, "-o", bins.algos_full_pgo])
}

const binarySizesBytes = {
  rtree_off: statSync(bins.rtree_off).size,
  rtree_thin: statSync(bins.rtree_thin).size,
  rtree_full: statSync(bins.rtree_full).size,
  rtree_thin_pgo: statSync(bins.rtree_thin_pgo).size,
  rtree_full_pgo: statSync(bins.rtree_full_pgo).size,
  algos_off: statSync(bins.algos_off).size,
  algos_thin: statSync(bins.algos_thin).size,
  algos_full: statSync(bins.algos_full).size,
  algos_thin_pgo: statSync(bins.algos_thin_pgo).size,
  algos_full_pgo: statSync(bins.algos_full_pgo).size,
}

function runOne(cmd: string[]) {
  const out = exec(cmd)
  const line = out.trim().split("\n").at(-1)!
  const chk = line.match(/"checksum"\s*:\s*"?(\d+)"?/)?.[1] ?? ""
  const p = JSON.parse(line) as Record<string, unknown>
  return { median_ns: Number(p.median_ns), checksum: chk }
}

console.log(`[4/4] Running ${rounds}-round interleaved LTO/PGO matrix...`)
const canaryCmd = existsSync(`${REPO_ROOT}/bench/c/algos_bench`)
  ? [`${REPO_ROOT}/bench/c/algos_bench`, "--mode", "dijkstra", "--reps", "41"]
  : [bins.algos_thin, "--mode", "dijkstra", "--reps", "41"]
const canaryBefore = settleCanary(() => runOne(canaryCmd).median_ns, 8, 16)
const loadBefore = loadavg()

type Workload = { key: string; profiles: Array<[string, string[]]> }
const workloads: Workload[] = [
  {
    key: "build-uniform-1M",
    profiles: [
      ["off", [bins.rtree_off, "--mode", "build", "--dist", "uniform", "--n", "1000000", "--reps", "1"]],
      ["thin", [bins.rtree_thin, "--mode", "build", "--dist", "uniform", "--n", "1000000", "--reps", "1"]],
      ["full", [bins.rtree_full, "--mode", "build", "--dist", "uniform", "--n", "1000000", "--reps", "1"]],
      ["thin_pgo", [bins.rtree_thin_pgo, "--mode", "build", "--dist", "uniform", "--n", "1000000", "--reps", "1"]],
      ["full_pgo", [bins.rtree_full_pgo, "--mode", "build", "--dist", "uniform", "--n", "1000000", "--reps", "1"]],
    ],
  },
  {
    key: "knn-into-uniform-1M-k1",
    profiles: [
      ["off", [bins.rtree_off, "--mode", "knn-into", "--dist", "uniform", "--n", "1000000", "--k", "1", "--queries", "2048", "--reps", "1"]],
      ["thin", [bins.rtree_thin, "--mode", "knn-into", "--dist", "uniform", "--n", "1000000", "--k", "1", "--queries", "2048", "--reps", "1"]],
      ["full", [bins.rtree_full, "--mode", "knn-into", "--dist", "uniform", "--n", "1000000", "--k", "1", "--queries", "2048", "--reps", "1"]],
      ["thin_pgo", [bins.rtree_thin_pgo, "--mode", "knn-into", "--dist", "uniform", "--n", "1000000", "--k", "1", "--queries", "2048", "--reps", "1"]],
      ["full_pgo", [bins.rtree_full_pgo, "--mode", "knn-into", "--dist", "uniform", "--n", "1000000", "--k", "1", "--queries", "2048", "--reps", "1"]],
    ],
  },
  {
    key: "knn-into-line-1M-k100",
    profiles: [
      ["off", [bins.rtree_off, "--mode", "knn-into", "--dist", "line", "--n", "1000000", "--k", "100", "--queries", "2048", "--reps", "1"]],
      ["thin", [bins.rtree_thin, "--mode", "knn-into", "--dist", "line", "--n", "1000000", "--k", "100", "--queries", "2048", "--reps", "1"]],
      ["full", [bins.rtree_full, "--mode", "knn-into", "--dist", "line", "--n", "1000000", "--k", "100", "--queries", "2048", "--reps", "1"]],
      ["thin_pgo", [bins.rtree_thin_pgo, "--mode", "knn-into", "--dist", "line", "--n", "1000000", "--k", "100", "--queries", "2048", "--reps", "1"]],
      ["full_pgo", [bins.rtree_full_pgo, "--mode", "knn-into", "--dist", "line", "--n", "1000000", "--k", "100", "--queries", "2048", "--reps", "1"]],
    ],
  },
  ...["astar-radix", "hex-bfs", "dijkstra", "kruskal"].map(mode => ({
    key: mode,
    profiles: [
      ["off", [bins.algos_off, "--mode", mode, "--reps", "1"]],
      ["thin", [bins.algos_thin, "--mode", mode, "--reps", "1"]],
      ["full", [bins.algos_full, "--mode", mode, "--reps", "1"]],
      ["thin_pgo", [bins.algos_thin_pgo, "--mode", mode, "--reps", "1"]],
      ["full_pgo", [bins.algos_full_pgo, "--mode", mode, "--reps", "1"]],
    ] as Array<[string, string[]]>,
  })),
]

const fmt = (ns: number) => `${(ns / 1e6).toFixed(2)}ms`
const results = []
for (const w of workloads) {
  const buckets = new Map<string, { samples: number[]; checksum: string }>(w.profiles.map(([p]) => [p, { samples: [], checksum: "" }]))
  for (let r = 0; r < rounds; r++) {
    for (let j = 0; j < w.profiles.length; j++) {
      const [label, cmd] = w.profiles[(r + j) % w.profiles.length]!
      const out = runOne(cmd)
      const b = buckets.get(label)!
      if (b.checksum && b.checksum !== out.checksum) {
        throw new Error(`Checksum drift across rounds for ${w.key}/${label}: ${b.checksum} vs ${out.checksum}`)
      }
      b.samples.push(out.median_ns)
      b.checksum = out.checksum
    }
  }
  const rows = w.profiles.map(([label]) => {
    const b = buckets.get(label)!
    const s = [...b.samples].sort((a, c) => a - c)
    const n = s.length
    const [ci95_lo_ns, ci95_hi_ns] = bootstrapMedianCI(s)
    return {
      profile: label,
      rounds: n,
      median_ns: s[Math.floor(n / 2)]!,
      ci95_lo_ns,
      ci95_hi_ns,
      p95_ns: s[Math.floor(((n - 1) * 95) / 100)]!,
      p99_ns: s[Math.floor(((n - 1) * 99) / 100)]!,
      checksum: b.checksum,
    }
  })
  const baseChk = rows[0]!.checksum
  const parity = rows.every(r => r.checksum === baseChk) ? "EXACT" : "DIFF"
  results.push({ key: w.key, parity, rows })
  const b0 = rows[0]!.median_ns
  console.log(`${w.key.padEnd(26)} [${parity}] ` + rows.map(r => `${r.profile}=${fmt(r.median_ns)}(${(b0 / r.median_ns).toFixed(2)}x)`).join("  "))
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
  profdata_tool: profTool,
  binary_sizes_bytes: binarySizesBytes,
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
