import { DATA_SEED, Distribution, FNV0, fnvMix, hashI32, hashI32Sorted, makeBoxesF64, makeQueriesF64, QUERY_SEED, resolveFlatbushPath } from "./bench_common.ts"

const fbPath = resolveFlatbushPath()
if (!fbPath) {
  console.error("Flatbush not installed. Run `bun install --cwd bench/ts` or set FLATBUSH_PATH=/path/to/flatbush/index.js.")
  process.exit(2)
}

const Flatbush = (await import(fbPath)).default

const args = process.argv.slice(2)
let mode = "knn", dist: Distribution = "uniform", n = 100_000, qc = 2048, k = 1, reps = 1, warmup = 5, half = 16.0
let serverMode = false
for (let i = 0; i < args.length; i++) {
  const a = args[i]!
  if (a === "--server") { serverMode = true; continue }
  const v = args[i + 1]
  if (v === undefined) break
  switch (a) {
    case "--mode": mode = v; i++; break
    case "--dist": dist = v as Distribution; i++; break
    case "--n": n = Number(v); i++; break
    case "--queries": qc = Number(v); i++; break
    case "--k": k = Number(v); i++; break
    case "--reps": reps = Math.max(1, Number(v) | 0); i++; break
    case "--warmup": warmup = Number(v); i++; break
    case "--half": half = Number(v); i++; break
  }
}

const boxes = makeBoxesF64(n, dist, DATA_SEED)
const pts = makeQueriesF64(boxes, qc, QUERY_SEED)
let checksum = FNV0
let sink = 0n

const isBuild = mode === "build"
const isSearch = mode === "search" || mode === "search-into"

const buildTree = () => {
  const t = new Flatbush(n, 16, Float64Array)
  for (let i = 0; i < n; i++) t.add(boxes[i * 4]!, boxes[i * 4 + 1]!, boxes[i * 4 + 2]!, boxes[i * 4 + 3]!)
  t.finish()
  return t
}

let prebuilt: InstanceType<typeof Flatbush> | null = null

if (isBuild) {
  const w = buildTree()
  checksum = hashI32(checksum, w._indices, n)
} else {
  prebuilt = buildTree()
  if (isSearch) {
    for (let q = 0; q < qc; q++) {
      const res = prebuilt.search(pts[q]!.x - half, pts[q]!.y - half, pts[q]!.x + half, pts[q]!.y + half)
      checksum = hashI32Sorted(checksum, res, res.length)
    }
  } else {
    for (let q = 0; q < qc; q++) {
      const res = prebuilt.neighbors(pts[q]!.x, pts[q]!.y, k)
      checksum = hashI32(checksum, res, res.length)
    }
  }
}

const runTimedOnce = (): number => {
  if (isBuild) {
    const t0 = Bun.nanoseconds()
    const t = buildTree()
    const dt = Bun.nanoseconds() - t0
    sink = fnvMix(sink, BigInt(t._indices[Math.floor(n / 2)]! >>> 0))
    return dt
  }
  if (isSearch) {
    let h = FNV0
    const t0 = Bun.nanoseconds()
    for (let q = 0; q < qc; q++) h = fnvMix(h, BigInt(prebuilt!.search(pts[q]!.x - half, pts[q]!.y - half, pts[q]!.x + half, pts[q]!.y + half).length))
    const dt = Bun.nanoseconds() - t0
    sink = h
    return dt
  }
  let h = FNV0
  const t0 = Bun.nanoseconds()
  for (let q = 0; q < qc; q++) {
    const res = prebuilt!.neighbors(pts[q]!.x, pts[q]!.y, k)
    h = fnvMix(h, BigInt(res.length))
    if (res.length > 0) h = fnvMix(h, BigInt(res[0]! >>> 0))
  }
  const dt = Bun.nanoseconds() - t0
  sink = h
  return dt
}

// Warm up JSC DFG/FTL JIT tiers before timing
for (let w = 0; w < warmup; w++) runTimedOnce()

if (serverMode) {
  const dec = new TextDecoder()
  let buf = ""
  process.stdout.write("READY\n")
  for await (const chunk of Bun.stdin.stream()) {
    buf += dec.decode(chunk, { stream: true })
    let nl = buf.indexOf("\n")
    while (nl >= 0) {
      const cmd = buf.slice(0, nl).trim()
      buf = buf.slice(nl + 1)
      if (cmd === "QUIT") process.exit(0)
      if (cmd === "RUN") {
        const dt = runTimedOnce()
        process.stdout.write(JSON.stringify({ lang: "flatbush", mode, dist, n, k: isBuild || isSearch ? undefined : k, median_ns: dt, checksum: checksum.toString(), sink: sink.toString() }) + "\n")
      }
      nl = buf.indexOf("\n")
    }
  }
  process.exit(0)
}

const samples: number[] = []
for (let r = 0; r < reps; r++) samples.push(runTimedOnce())
samples.sort((a, b) => a - b)
const p50 = samples[Math.floor(reps / 2)], p95 = samples[Math.floor(((reps - 1) * 95) / 100)], p99 = samples[Math.floor(((reps - 1) * 99) / 100)]
console.log(JSON.stringify({ lang: "flatbush", mode, dist, n, k: isBuild || isSearch ? undefined : k, queries: isBuild ? undefined : qc, reps, median_ns: p50, p95_ns: p95, p99_ns: p99, checksum: checksum.toString(), sink: sink.toString() }))
