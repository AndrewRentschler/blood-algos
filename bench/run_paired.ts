import { spawn, spawnSync } from "bun"
import { existsSync, mkdirSync, writeFileSync } from "node:fs"
import { loadavg } from "node:os"
import { bootstrapMedianCI, parsePositionalTag, parsePositiveIntFlag, REPO_ROOT, resolveFlatbushPath, settleCanary } from "./ts/bench_common.ts"

const outDir = `${REPO_ROOT}/bench/results`
mkdirSync(outDir, { recursive: true })

type RawOut = {
  median_ns: number
  checksum: string
  allocs?: number
  copies?: number
}

type Row = {
  lang: string
  mode: string
  dist: string
  n: number
  k?: number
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
  const chkMatch = line.match(/"checksum"\s*:\s*"?(\d+)"?/)
  const parsed = JSON.parse(line) as Record<string, unknown>
  return {
    median_ns: Number(parsed.median_ns),
    checksum: chkMatch ? chkMatch[1]! : String(parsed.checksum),
    allocs: parsed.allocs !== undefined ? Number(parsed.allocs) : undefined,
    copies: parsed.copies !== undefined ? Number(parsed.copies) : undefined,
  }
}

function summarize(lang: string, mode: string, dist: string, n: number, k: number | undefined, samples: number[], checksum: string, allocs?: number, copies?: number): Row {
  const sorted = [...samples].sort((a, b) => a - b)
  const r = sorted.length
  const [ci95_lo_ns, ci95_hi_ns] = bootstrapMedianCI(sorted)
  return {
    lang,
    mode,
    dist,
    n,
    k,
    rounds: r,
    median_ns: sorted[Math.floor(r / 2)]!,
    ci95_lo_ns,
    ci95_hi_ns,
    p95_ns: sorted[Math.floor(((r - 1) * 95) / 100)]!,
    p99_ns: sorted[Math.floor(((r - 1) * 99) / 100)]!,
    checksum,
    allocs,
    copies,
  }
}

const args = process.argv.slice(2)
const tag = parsePositionalTag(args, "rtree-paired")
const rounds = parsePositiveIntFlag(args, "--rounds", 51)
const onlyRaw = args.indexOf("--only")
const onlyVal = onlyRaw >= 0 ? args[onlyRaw + 1] : undefined
const onlyFilter = onlyVal && !onlyVal.startsWith("--") ? onlyVal.split(",") : null
const hasFlatbush = resolveFlatbushPath() !== null
const includeFlatbush = hasFlatbush && !args.includes("--no-ts")

if (!includeFlatbush) {
  console.log("[info] Flatbush not installed (run `bun install --frozen-lockfile --cwd bench/ts` for JS peer); running native peers (Blood, C, Rust, Rust-chk).")
}

const bloodBin = `${REPO_ROOT}/bench/out/bench_rtree`
const cBin = `${REPO_ROOT}/bench/c/rtree_bench_soa4`
const rustBin = `${REPO_ROOT}/bench/rust/rtree_rust_soa4`
const rustChkBin = `${REPO_ROOT}/bench/rust/rtree_rust_soa4_chk`
const tsScript = `${REPO_ROOT}/bench/ts/ts_bench.ts`
const hasC = existsSync(cBin)
const hasRust = existsSync(rustBin)
const hasRustChk = existsSync(rustChkBin)

// Fixed canary run before & after entire sweep to detect host CPU contention drift > 5%.
const canaryBin = hasC ? cBin : bloodBin
const canaryCmd = [canaryBin, "--mode", "knn-into", "--dist", "uniform", "--n", "1000000", "--k", "100", "--queries", "2048", "--reps", "11"]
const canaryBefore = settleCanary(() => runOne(canaryCmd).median_ns, 4, 8)
const loadBefore = loadavg()

type Scenario = { key: string; mode: string; dist: string; n: number; k?: number; qc?: number; engines: Array<[string, string[]]> }

function makeNativeEngines(baseArgs: string[], withFlatbushBuild = false): Array<[string, string[]]> {
  const list: Array<[string, string[]]> = [["blood", [bloodBin, ...baseArgs]]]
  if (hasC) list.push(["c", [cBin, ...baseArgs]])
  if (hasRust) list.push(["rust", [rustBin, ...baseArgs]])
  if (hasRustChk) list.push(["rust-chk", [rustChkBin, ...baseArgs]])
  if (withFlatbushBuild && includeFlatbush) list.push(["flatbush", ["bun", tsScript, ...baseArgs]])
  return list
}

function makeAllocEngines(baseArgs: string[]): Array<[string, string[]]> {
  const list: Array<[string, string[]]> = [["blood", [bloodBin, ...baseArgs]]]
  if (includeFlatbush) list.push(["flatbush", ["bun", tsScript, ...baseArgs]])
  return list
}

const scenarios: Scenario[] = [
  { key: "build-uniform-1M", mode: "build", dist: "uniform", n: 1_000_000, engines: makeNativeEngines(["--mode", "build", "--dist", "uniform", "--n", "1000000", "--reps", "1"], true) },
  { key: "build-line-1M", mode: "build", dist: "line", n: 1_000_000, engines: makeNativeEngines(["--mode", "build", "--dist", "line", "--n", "1000000", "--reps", "1"], true) },
  { key: "search-into-uniform-100K", mode: "search-into", dist: "uniform", n: 100_000, qc: 2048, engines: makeNativeEngines(["--mode", "search-into", "--dist", "uniform", "--n", "100000", "--queries", "2048", "--reps", "1"]) },
  { key: "search-into-line-100K", mode: "search-into", dist: "line", n: 100_000, qc: 2048, engines: makeNativeEngines(["--mode", "search-into", "--dist", "line", "--n", "100000", "--queries", "2048", "--reps", "1"]) },
  { key: "knn-into-uniform-1M-k1", mode: "knn-into", dist: "uniform", n: 1_000_000, k: 1, qc: 2048, engines: makeNativeEngines(["--mode", "knn-into", "--dist", "uniform", "--n", "1000000", "--k", "1", "--queries", "2048", "--reps", "1"]) },
  { key: "knn-into-clustered-1M-k1", mode: "knn-into", dist: "clustered", n: 1_000_000, k: 1, qc: 2048, engines: makeNativeEngines(["--mode", "knn-into", "--dist", "clustered", "--n", "1000000", "--k", "1", "--queries", "2048", "--reps", "1"]) },
  { key: "knn-into-line-1M-k1", mode: "knn-into", dist: "line", n: 1_000_000, k: 1, qc: 2048, engines: makeNativeEngines(["--mode", "knn-into", "--dist", "line", "--n", "1000000", "--k", "1", "--queries", "2048", "--reps", "1"]) },
  { key: "knn-into-grid-1M-k1", mode: "knn-into", dist: "grid", n: 1_000_000, k: 1, qc: 2048, engines: makeNativeEngines(["--mode", "knn-into", "--dist", "grid", "--n", "1000000", "--k", "1", "--queries", "2048", "--reps", "1"]) },
  { key: "knn-into-uniform-1M-k20", mode: "knn-into", dist: "uniform", n: 1_000_000, k: 20, qc: 2048, engines: makeNativeEngines(["--mode", "knn-into", "--dist", "uniform", "--n", "1000000", "--k", "20", "--queries", "2048", "--reps", "1"]) },
  { key: "knn-into-line-1M-k20", mode: "knn-into", dist: "line", n: 1_000_000, k: 20, qc: 2048, engines: makeNativeEngines(["--mode", "knn-into", "--dist", "line", "--n", "1000000", "--k", "20", "--queries", "2048", "--reps", "1"]) },
  { key: "knn-into-uniform-1M-k100", mode: "knn-into", dist: "uniform", n: 1_000_000, k: 100, qc: 2048, engines: makeNativeEngines(["--mode", "knn-into", "--dist", "uniform", "--n", "1000000", "--k", "100", "--queries", "2048", "--reps", "1"]) },
  { key: "knn-into-clustered-1M-k100", mode: "knn-into", dist: "clustered", n: 1_000_000, k: 100, qc: 2048, engines: makeNativeEngines(["--mode", "knn-into", "--dist", "clustered", "--n", "1000000", "--k", "100", "--queries", "2048", "--reps", "1"]) },
  { key: "knn-into-line-1M-k100", mode: "knn-into", dist: "line", n: 1_000_000, k: 100, qc: 2048, engines: makeNativeEngines(["--mode", "knn-into", "--dist", "line", "--n", "1000000", "--k", "100", "--queries", "2048", "--reps", "1"]) },
]

if (includeFlatbush && !args.includes("--no-alloc-ts")) {
  scenarios.push(
    { key: "search-alloc-line-100K", mode: "search", dist: "line", n: 100_000, qc: 2048, engines: makeAllocEngines(["--mode", "search", "--dist", "line", "--n", "100000", "--queries", "2048", "--reps", "1"]) },
    { key: "knn-alloc-line-1M-k100", mode: "knn", dist: "line", n: 1_000_000, k: 100, qc: 2048, engines: makeAllocEngines(["--mode", "knn", "--dist", "line", "--n", "1000000", "--k", "100", "--queries", "2048", "--reps", "1"]) },
    { key: "knn-alloc-uniform-1M-k100", mode: "knn", dist: "uniform", n: 1_000_000, k: 100, qc: 2048, engines: makeAllocEngines(["--mode", "knn", "--dist", "uniform", "--n", "1000000", "--k", "100", "--queries", "2048", "--reps", "1"]) },
  )
}

const active = onlyFilter ? scenarios.filter(s => onlyFilter.includes(s.key)) : scenarios
const results: Array<{ scenario: string; key: string; rows: Row[]; parity: string }> = []

class PersistentJsPeer {
  private proc: ReturnType<typeof spawn>
  private reader: ReadableStreamDefaultReader<Uint8Array>
  private dec = new TextDecoder()
  private buf = ""

  constructor(cmd: string[]) {
    this.proc = spawn({ cmd: [...cmd, "--server"], stdin: "pipe", stdout: "pipe", stderr: "pipe" })
    this.reader = (this.proc.stdout as ReadableStream<Uint8Array>).getReader()
  }

  private async readLine(): Promise<string> {
    while (true) {
      const nl = this.buf.indexOf("\n")
      if (nl >= 0) {
        const line = this.buf.slice(0, nl).trim()
        this.buf = this.buf.slice(nl + 1)
        return line
      }
      const { value, done } = await this.reader.read()
      if (done) throw new Error(`Persistent JS peer exited unexpectedly (exit=${this.proc.exitCode})`)
      this.buf += this.dec.decode(value, { stream: true })
    }
  }

  async ready(): Promise<void> {
    const line = await this.readLine()
    if (line !== "READY") throw new Error(`Expected READY from persistent JS peer, got: ${line}`)
  }

  async runOnce(): Promise<RawOut> {
    const stdin = this.proc.stdin as { write(s: string): void; flush(): void }
    stdin.write("RUN\n")
    stdin.flush()
    const line = await this.readLine()
    const chkMatch = line.match(/"checksum"\s*:\s*"?(\d+)"?/)
    const parsed = JSON.parse(line) as Record<string, unknown>
    return {
      median_ns: Number(parsed.median_ns),
      checksum: chkMatch ? chkMatch[1]! : String(parsed.checksum),
    }
  }

  async close(): Promise<void> {
    try {
      const stdin = this.proc.stdin as { write(s: string): void; end(): void }
      stdin.write("QUIT\n")
      stdin.end()
    } catch { /* ignore */ }
    await this.proc.exited
  }
}

for (const sc of active) {
  const buckets = new Map<string, { samples: number[]; checksum: string; allocs?: number; copies?: number }>()
  const jsPeers = new Map<string, PersistentJsPeer>()
  for (const [label, cmd] of sc.engines) {
    buckets.set(label, { samples: [], checksum: "" })
    if (label === "flatbush") {
      const peer = new PersistentJsPeer(cmd)
      await peer.ready()
      jsPeers.set(label, peer)
    }
  }
  const m = sc.engines.length
  try {
    for (let r = 0; r < rounds; r++) {
      for (let j = 0; j < m; j++) {
        const [label, cmd] = sc.engines[(r + j) % m]!
        const jsPeer = jsPeers.get(label)
        const out = jsPeer ? await jsPeer.runOnce() : runOne(cmd)
        const b = buckets.get(label)!
        if (b.checksum && b.checksum !== out.checksum) {
          throw new Error(`Checksum drift across rounds for ${sc.key}/${label}: ${b.checksum} vs ${out.checksum}`)
        }
        b.samples.push(out.median_ns)
        b.checksum = out.checksum
        if (out.allocs !== undefined) b.allocs = out.allocs
        if (out.copies !== undefined) b.copies = out.copies
      }
    }
  } finally {
    for (const peer of jsPeers.values()) await peer.close()
  }
  const rows = sc.engines.map(([label]) => {
    const b = buckets.get(label)!
    return summarize(label, sc.mode, sc.dist, sc.n, sc.k, b.samples, b.checksum, b.allocs, b.copies)
  })
  const bloodChk = rows[0]!.checksum
  const mismatches = rows.filter(r => r.checksum !== bloodChk).map(r => `${r.lang}:${r.checksum}!=${bloodChk}`)
  const name = `${sc.mode} ${sc.dist} N=${sc.n}${sc.k ? ` k=${sc.k}` : ""}`
  const parity = mismatches.length === 0 ? "EXACT" : `DIFF(${mismatches.join(",")})`
  results.push({ scenario: name, key: sc.key, rows, parity })
  const fmt = (ns: number) => `${(ns / 1e6).toFixed(2)}ms`
  const b0 = rows[0]!.median_ns
  const summary = rows.map(r => `${r.lang}=${fmt(r.median_ns)}[${fmt(r.ci95_lo_ns)}..${fmt(r.ci95_hi_ns)}]/p99:${fmt(r.p99_ns)}(${(r.median_ns / b0).toFixed(2)}x)`).join("  ")
  console.log(`${sc.key.padEnd(30)} [${parity.padEnd(6)}] ${summary}`)
}

const canaryAfter = runOne(canaryCmd).median_ns
const loadAfter = loadavg()
const canaryDriftPct = ((canaryAfter - canaryBefore) / canaryBefore) * 100
const canaryOk = Math.abs(canaryDriftPct) <= 5.0

const outPath = `${outDir}/${tag}.json`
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
