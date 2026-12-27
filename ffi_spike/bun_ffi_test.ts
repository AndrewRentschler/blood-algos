import { dlopen, FFIType, ptr } from "bun:ffi"
import { writeFileSync } from "node:fs"
import { loadavg } from "node:os"
import {
  bootstrapMedianCI,
  DATA_SEED,
  FNV0,
  fnvMix,
  hashI32,
  makeBoxesF64,
  makePrng,
  makeQueriesF64,
  nativeLibExt,
  parsePositiveIntFlag,
  QUERY_SEED,
  REPO_ROOT,
  resolveFlatbushPath,
  settleCanary,
} from "../bench/ts/bench_common.ts"

// Pinned golden FNV-1a full-slice checksums matching native Blood/C/Rust peers (100% standalone, no bench/results dependency).
const GOLDEN_CHECKSUMS = {
  "build-uniform-1M": "11766124233192199649",
  "build-line-1M": "15491517026005858917",
  "knn-into-uniform-1M-k1": "11223623848468327938",
  "knn-into-line-1M-k1": "5271380047514849668",
  "knn-into-uniform-1M-k100": "4072008637866036010",
  "knn-into-line-1M-k100": "917876616661217939",
  "hex-bfs": "11255845154766958404",
  "hex-weighted": "8508014933603816746",
} as const

const cliArgs = process.argv.slice(2)
const verifyOnly = cliArgs.includes("--verify-only")
const saveIdx = cliArgs.indexOf("--save")
const saveRaw = saveIdx >= 0 ? cliArgs[saveIdx + 1] : undefined
const saveTag = saveRaw && !saveRaw.startsWith("--") ? saveRaw : null
const rounds = parsePositiveIntFlag(cliArgs, "--rounds", 51)
const dylibPath = `${REPO_ROOT}/ffi_spike/libblood_algos_ffi.${nativeLibExt()}`

const lib = dlopen(dylibPath, {
  blood_thread_enter: { args: [], returns: FFIType.i32 },
  blood_thread_leave: { args: [], returns: FFIType.void },
  blood_last_trap_code: { args: [], returns: FFIType.i32 },
  blood_last_trap_msg: { args: [], returns: FFIType.cstring },
  blood_cdylib_last_trap: { args: [], returns: FFIType.i32 },
  ba_noop_len: { args: [FFIType.ptr, FFIType.u64], returns: FFIType.u64 },
  ba_trap_on_zero: { args: [FFIType.u64], returns: FFIType.u64 },
  ba_rtree_build_indices: { args: [FFIType.ptr, FFIType.u64, FFIType.u64, FFIType.u64, FFIType.ptr, FFIType.u64, FFIType.ptr, FFIType.u64], returns: FFIType.u64 },
  ba_rtree_soa_layout: { args: [FFIType.u64, FFIType.u64, FFIType.ptr, FFIType.u64], returns: FFIType.u64 },
  ba_rtree_build_soa: {
    args: [
      FFIType.ptr, FFIType.u64, FFIType.u64, FFIType.u64,
      FFIType.ptr, FFIType.u64, FFIType.ptr, FFIType.u64,
      FFIType.ptr, FFIType.u64, FFIType.ptr, FFIType.u64,
      FFIType.ptr, FFIType.u64, FFIType.ptr, FFIType.u64,
      FFIType.ptr, FFIType.u64,
    ],
    returns: FFIType.u64,
  },
  ba_rtree_knn_soa: {
    args: [
      FFIType.ptr, FFIType.u64, FFIType.ptr, FFIType.u64,
      FFIType.ptr, FFIType.u64, FFIType.ptr, FFIType.u64,
      FFIType.ptr, FFIType.u64, FFIType.ptr, FFIType.u64,
      FFIType.u64, FFIType.u64, FFIType.ptr, FFIType.u64,
      FFIType.u64, FFIType.u64, FFIType.f64, FFIType.ptr, FFIType.u64,
      FFIType.ptr, FFIType.u64,
    ],
    returns: FFIType.u64,
  },
  ba_rtree_search_counts: { args: [FFIType.ptr, FFIType.u64, FFIType.u64, FFIType.u64, FFIType.ptr, FFIType.u64, FFIType.u64, FFIType.ptr, FFIType.u64, FFIType.ptr, FFIType.u64], returns: FFIType.u64 },
  ba_rtree_knn_batch: { args: [FFIType.ptr, FFIType.u64, FFIType.u64, FFIType.u64, FFIType.ptr, FFIType.u64, FFIType.u64, FFIType.u64, FFIType.f64, FFIType.ptr, FFIType.u64, FFIType.ptr, FFIType.u64], returns: FFIType.u64 },
  ba_hex_bfs_dists: { args: [FFIType.i64, FFIType.ptr, FFIType.u64, FFIType.ptr, FFIType.u64, FFIType.ptr, FFIType.u64, FFIType.ptr, FFIType.u64], returns: FFIType.u64 },
  ba_hex_weighted_dists: { args: [FFIType.i64, FFIType.ptr, FFIType.u64, FFIType.ptr, FFIType.u64, FFIType.ptr, FFIType.u64, FFIType.ptr, FFIType.u64], returns: FFIType.u64 },
})

function stats(samples: number[]) {
  const s = [...samples].sort((a, b) => a - b)
  const n = s.length
  const [ci95_lo_ns, ci95_hi_ns] = bootstrapMedianCI(s)
  return {
    rounds: n,
    median_ns: s[Math.floor(n / 2)]!,
    ci95_lo_ns,
    ci95_hi_ns,
    p95_ns: s[Math.floor(((n - 1) * 95) / 100)]!,
    p99_ns: s[Math.floor(((n - 1) * 99) / 100)]!,
  }
}

const s = lib.symbols
s.blood_thread_enter()

// 1. Trap isolation & overflow guard verification (must NOT crash Bun)
const ok1 = s.ba_trap_on_zero(1n)
const ok1Trap = s.blood_cdylib_last_trap()
if (ok1 !== 42n || ok1Trap !== 0) throw new Error(`Expected 42/0, got ${ok1}/${ok1Trap}`)

const bad1 = s.ba_trap_on_zero(0n)
const bad1Trap = s.blood_cdylib_last_trap()
const bad1Code = s.blood_last_trap_code()
const bad1Msg = String(s.blood_last_trap_msg())
if (bad1 !== 0n || bad1Trap !== 1 || bad1Code === 0) throw new Error(`Assert trap failed: ${bad1}/${bad1Trap}/${bad1Code}/${bad1Msg}`)

const badNull = s.ba_noop_len(0 as unknown as ReturnType<typeof ptr>, 1n)
const badNullTrap = s.blood_cdylib_last_trap()
const badNullCode = s.blood_last_trap_code()
if (badNull !== 0n || badNullTrap !== 1 || badNullCode === 0) throw new Error(`NULL slice trap failed: ${badNull}/${badNullTrap}/${badNullCode}`)

const ok2 = s.ba_trap_on_zero(59n)
const ok2Trap = s.blood_cdylib_last_trap()
if (ok2 !== 100n || ok2Trap !== 0) throw new Error(`Post-trap recovery failed: ${ok2}/${ok2Trap}`)

const statusBuf = new Uint32Array(1)
const badBox = new Float64Array([5, 0, 1, 2])
const badOut = new Int32Array(1)
const badBuild = s.ba_rtree_build_indices(ptr(badBox), 4n, 1n, 16n, ptr(badOut), 1n, ptr(statusBuf), 1n)
if (badBuild !== 0n || statusBuf[0] !== 0 || s.blood_cdylib_last_trap() !== 0) {
  throw new Error(`InvalidBox expected 0/status=0/no-trap, got ${badBuild}/${statusBuf[0]}/${s.blood_cdylib_last_trap()}`)
}
const emptyOk = s.ba_rtree_build_indices(ptr(badBox), 0n, 0n, 16n, ptr(badOut), 0n, ptr(statusBuf), 1n)
if (emptyOk !== 0n || statusBuf[0] !== 1 || s.blood_cdylib_last_trap() !== 0) {
  throw new Error(`Empty count=0 expected 0/status=1/no-trap, got ${emptyOk}/${statusBuf[0]}/${s.blood_cdylib_last_trap()}`)
}

// u64 mul-overflow & extreme node_size guards must reject cleanly without trapping (status=0)
const dummyCounts = new Uint32Array(1)
const ovSearch = s.ba_rtree_search_counts(ptr(badBox), 0n, 0n, 16n, ptr(badBox), 4n, 0x4000_0000_0000_0000n, ptr(dummyCounts), 1n, ptr(statusBuf), 1n)
if (ovSearch !== 0n || statusBuf[0] !== 0 || s.blood_cdylib_last_trap() !== 0) throw new Error(`Overflow search expected 0/status=0/no-trap, got ${ovSearch}/${statusBuf[0]}`)
const ovKnn = s.ba_rtree_knn_batch(ptr(badBox), 0n, 0n, 16n, ptr(badBox), 2n, 0x4000_0000_0000_0000n, 4n, Infinity, ptr(badOut), 1n, ptr(statusBuf), 1n)
if (ovKnn !== 0n || statusBuf[0] !== 0 || s.blood_cdylib_last_trap() !== 0) throw new Error(`Overflow knn expected 0/status=0/no-trap, got ${ovKnn}/${statusBuf[0]}`)
const goodBox = new Float64Array([0, 0, 1, 2])
const zeroKnnBad = s.ba_rtree_knn_batch(ptr(badBox), 4n, 1n, 16n, ptr(badBox), 0n, 0n, 1n, Infinity, ptr(badOut), 0n, ptr(statusBuf), 1n)
if (zeroKnnBad !== 0n || statusBuf[0] !== 0 || s.blood_cdylib_last_trap() !== 0) throw new Error(`Zero q_count knn invalid box expected 0/status=0/no-trap, got ${zeroKnnBad}/${statusBuf[0]}`)
const zeroKnnNan = s.ba_rtree_knn_batch(ptr(goodBox), 4n, 1n, 16n, ptr(goodBox), 0n, 0n, 1n, Number.NaN, ptr(badOut), 0n, ptr(statusBuf), 1n)
if (zeroKnnNan !== 0n || statusBuf[0] !== 0 || s.blood_cdylib_last_trap() !== 0) throw new Error(`Zero q_count knn NaN max_dist expected 0/status=0/no-trap, got ${zeroKnnNan}/${statusBuf[0]}`)
const zeroKnnOk = s.ba_rtree_knn_batch(ptr(goodBox), 4n, 1n, 16n, ptr(goodBox), 0n, 0n, 1n, Infinity, ptr(badOut), 0n, ptr(statusBuf), 1n)
if (zeroKnnOk !== 0n || statusBuf[0] !== 1 || s.blood_cdylib_last_trap() !== 0) throw new Error(`Zero q_count knn valid box expected 0/status=1/no-trap, got ${zeroKnnOk}/${statusBuf[0]}`)
const ovMeta = new BigUint64Array(2)
const ovLay1 = s.ba_rtree_soa_layout(0xffff_ffff_ffff_ffffn, 16n, ptr(ovMeta), 2n)
if (ovLay1 !== 0n || ovMeta[0] !== 0n || s.blood_cdylib_last_trap() !== 0) throw new Error(`Overflow soa_layout count expected 0/no-trap, got ${ovLay1}`)
const ovLay2 = s.ba_rtree_soa_layout(17n, 0xffff_ffff_ffff_ffffn, ptr(ovMeta), 2n)
if (ovLay2 !== 18n || ovMeta[1] !== 2n || s.blood_cdylib_last_trap() !== 0) throw new Error(`Huge node_size soa_layout expected 18/2/no-trap, got ${ovLay2}/${ovMeta[1]}`)
const ovBuild = s.ba_rtree_build_indices(ptr(badBox), 4n, 0x4000_0000_0000_0000n, 16n, ptr(badOut), 1n, ptr(statusBuf), 1n)
if (ovBuild !== 0n || statusBuf[0] !== 0 || s.blood_cdylib_last_trap() !== 0) throw new Error(`Overflow build count expected 0/no-trap, got ${ovBuild}`)

console.log(`TRAP_ISOLATION: PASS (assert trap code=${bad1Code} msg="${bad1Msg}", null-slice code=${badNullCode}, recovery ok2=${ok2})`)

// 2. Micro FFI boundary overhead (100K calls)
const microArr = new Float64Array(8)
const microPtr = ptr(microArr)
for (let i = 0; i < 1000; i++) s.ba_noop_len(microPtr, 8n)
const tMicro0 = Bun.nanoseconds()
let microAcc = 0n
for (let i = 0; i < 100_000; i++) microAcc += s.ba_noop_len(microPtr, 8n)
const microNsPerCall = (Bun.nanoseconds() - tMicro0) / 100_000
if (microAcc !== 800_000n) throw new Error(`microAcc=${microAcc}`)
console.log(`FFI_NOOP_SLICE_NS_PER_CALL: ${microNsPerCall.toFixed(1)} ns`)

// 3. Exact full-slice parity checks against pinned golden native checksums (9/9 standalone!)
const n = 1_000_000
const qc = 2048
const k = 100
const uBoxes = makeBoxesF64(n, "uniform", DATA_SEED)
const lBoxes = makeBoxesF64(n, "line", DATA_SEED)
const outIdx = new Int32Array(n)
if (s.ba_rtree_build_indices(ptr(uBoxes), BigInt(uBoxes.length), BigInt(n), 16n, ptr(outIdx), BigInt(n), ptr(statusBuf), 1n) !== BigInt(n) || statusBuf[0] !== 1) throw new Error("uniform build failed")
const uBuildChk = hashI32(FNV0, outIdx, n).toString()
if (uBuildChk !== GOLDEN_CHECKSUMS["build-uniform-1M"]) throw new Error(`uniform build mismatch ${uBuildChk} != ${GOLDEN_CHECKSUMS["build-uniform-1M"]}`)

if (s.ba_rtree_build_indices(ptr(lBoxes), BigInt(lBoxes.length), BigInt(n), 16n, ptr(outIdx), BigInt(n), ptr(statusBuf), 1n) !== BigInt(n) || statusBuf[0] !== 1) throw new Error("line build failed")
const lBuildChk = hashI32(FNV0, outIdx, n).toString()
if (lBuildChk !== GOLDEN_CHECKSUMS["build-line-1M"]) throw new Error(`line build mismatch ${lBuildChk} != ${GOLDEN_CHECKSUMS["build-line-1M"]}`)

// Search counts FFI parity check against standalone brute-force oracle on 4K boxes x 64 queries
const sN = 4096
const sBoxes = makeBoxesF64(sN, "uniform", DATA_SEED)
const sqCount = 64
const sqBuf = new Float64Array(sqCount * 4)
for (let i = 0; i < sqCount; i++) {
  const b = i * 4
  const x = sBoxes[b]!
  const y = sBoxes[b + 1]!
  sqBuf[b] = x - 16.0
  sqBuf[b + 1] = y - 16.0
  sqBuf[b + 2] = x + 16.0
  sqBuf[b + 3] = y + 16.0
}
const ffiCounts = new Uint32Array(sqCount)
if (s.ba_rtree_search_counts(ptr(sBoxes), BigInt(sBoxes.length), BigInt(sN), 16n, ptr(sqBuf), BigInt(sqBuf.length), BigInt(sqCount), ptr(ffiCounts), BigInt(sqCount), ptr(statusBuf), 1n) !== BigInt(sqCount) || statusBuf[0] !== 1) {
  throw new Error("ba_rtree_search_counts failed")
}
for (let i = 0; i < sqCount; i++) {
  const b = i * 4
  const qx0 = sqBuf[b]!, qy0 = sqBuf[b + 1]!, qx1 = sqBuf[b + 2]!, qy1 = sqBuf[b + 3]!
  let exp = 0
  for (let j = 0; j < sN; j++) {
    const bp = j * 4
    if (sBoxes[bp + 2]! >= qx0 && sBoxes[bp]! <= qx1 && sBoxes[bp + 3]! >= qy0 && sBoxes[bp + 1]! <= qy1) exp++
  }
  if (ffiCounts[i] !== exp) throw new Error(`search_counts[${i}] mismatch: ${ffiCounts[i]} != ${exp}`)
}

const uPts = makeQueriesF64(uBoxes, qc, QUERY_SEED)
const lPts = makeQueriesF64(lBoxes, qc, QUERY_SEED)
const flatPts = (pts: typeof uPts) => {
  const a = new Float64Array(pts.length * 2)
  for (let i = 0; i < pts.length; i++) { a[i * 2] = pts[i]!.x; a[i * 2 + 1] = pts[i]!.y }
  return a
}
const uQ = flatPts(uPts), lQ = flatPts(lPts)
const outKnn = new Int32Array(qc * k)
if (s.ba_rtree_knn_batch(ptr(lBoxes), BigInt(lBoxes.length), BigInt(n), 16n, ptr(lQ), BigInt(lQ.length), BigInt(qc), BigInt(k), Infinity, ptr(outKnn), BigInt(outKnn.length), ptr(statusBuf), 1n) !== BigInt(qc * k) || statusBuf[0] !== 1) {
  throw new Error("line knn batch failed")
}
let lKnnChk = FNV0
for (let qi = 0; qi < qc; qi++) lKnnChk = hashI32(lKnnChk, outKnn.subarray(qi * k, (qi + 1) * k), k)
if (lKnnChk.toString() !== GOLDEN_CHECKSUMS["knn-into-line-1M-k100"]) throw new Error(`line knn mismatch ${lKnnChk} != ${GOLDEN_CHECKSUMS["knn-into-line-1M-k100"]}`)

if (s.ba_rtree_knn_batch(ptr(uBoxes), BigInt(uBoxes.length), BigInt(n), 16n, ptr(uQ), BigInt(uQ.length), BigInt(qc), BigInt(k), Infinity, ptr(outKnn), BigInt(outKnn.length), ptr(statusBuf), 1n) !== BigInt(qc * k) || statusBuf[0] !== 1) {
  throw new Error("uniform knn batch failed")
}
let uKnnChk = FNV0
for (let qi = 0; qi < qc; qi++) uKnnChk = hashI32(uKnnChk, outKnn.subarray(qi * k, (qi + 1) * k), k)
if (uKnnChk.toString() !== GOLDEN_CHECKSUMS["knn-into-uniform-1M-k100"]) throw new Error(`uniform knn mismatch ${uKnnChk} != ${GOLDEN_CHECKSUMS["knn-into-uniform-1M-k100"]}`)

// Zero-copy prebuilt SoA buffers owned by Bun (no tree rebuild, caps: [], zero std.Unsafe)
const soaMeta = new BigUint64Array(2)
const totalNodes = Number(s.ba_rtree_soa_layout(BigInt(n), 16n, ptr(soaMeta), 2n))
const numLevels = Number(soaMeta[1]!)
if (totalNodes <= n || numLevels < 2) throw new Error(`Invalid SoA layout: ${totalNodes}/${numLevels}`)
const soaBx0 = new Float64Array(totalNodes)
const soaBy0 = new Float64Array(totalNodes)
const soaBx1 = new Float64Array(totalNodes)
const soaBy1 = new Float64Array(totalNodes)
const soaIdx = new Int32Array(totalNodes)
const soaBnd = new BigUint64Array(numLevels)
const builtNodes = s.ba_rtree_build_soa(
  ptr(lBoxes), BigInt(lBoxes.length), BigInt(n), 16n,
  ptr(soaBx0), BigInt(totalNodes), ptr(soaBy0), BigInt(totalNodes),
  ptr(soaBx1), BigInt(totalNodes), ptr(soaBy1), BigInt(totalNodes),
  ptr(soaIdx), BigInt(totalNodes), ptr(soaBnd), BigInt(numLevels),
  ptr(statusBuf), 1n,
)
if (builtNodes !== BigInt(totalNodes) || statusBuf[0] !== 1) throw new Error("ba_rtree_build_soa failed")
const outKnn1 = new Int32Array(qc)
if (s.ba_rtree_knn_soa(
  ptr(soaBx0), BigInt(totalNodes), ptr(soaBy0), BigInt(totalNodes),
  ptr(soaBx1), BigInt(totalNodes), ptr(soaBy1), BigInt(totalNodes),
  ptr(soaIdx), BigInt(totalNodes), ptr(soaBnd), BigInt(numLevels),
  BigInt(n), 16n, ptr(lQ), BigInt(lQ.length), BigInt(qc), 1n, Infinity, ptr(outKnn1), BigInt(outKnn1.length), ptr(statusBuf), 1n,
) !== BigInt(qc) || statusBuf[0] !== 1) {
  throw new Error("ba_rtree_knn_soa k=1 failed")
}
let soaKnn1Chk = FNV0
for (let qi = 0; qi < qc; qi++) soaKnn1Chk = hashI32(soaKnn1Chk, outKnn1.subarray(qi, qi + 1), 1)
if (soaKnn1Chk.toString() !== GOLDEN_CHECKSUMS["knn-into-line-1M-k1"]) throw new Error(`soa knn1 mismatch ${soaKnn1Chk} != ${GOLDEN_CHECKSUMS["knn-into-line-1M-k1"]}`)

if (s.ba_rtree_knn_soa(
  ptr(soaBx0), BigInt(totalNodes), ptr(soaBy0), BigInt(totalNodes),
  ptr(soaBx1), BigInt(totalNodes), ptr(soaBy1), BigInt(totalNodes),
  ptr(soaIdx), BigInt(totalNodes), ptr(soaBnd), BigInt(numLevels),
  BigInt(n), 16n, ptr(lQ), BigInt(lQ.length), BigInt(qc), BigInt(k), Infinity, ptr(outKnn), BigInt(outKnn.length), ptr(statusBuf), 1n,
) !== BigInt(qc * k) || statusBuf[0] !== 1) {
  throw new Error("ba_rtree_knn_soa k=100 failed")
}
let soaKnn100Chk = FNV0
for (let qi = 0; qi < qc; qi++) soaKnn100Chk = hashI32(soaKnn100Chk, outKnn.subarray(qi * k, (qi + 1) * k), k)
if (soaKnn100Chk.toString() !== GOLDEN_CHECKSUMS["knn-into-line-1M-k100"]) throw new Error(`soa knn100 mismatch ${soaKnn100Chk} != ${GOLDEN_CHECKSUMS["knn-into-line-1M-k100"]}`)

// HexFlowField BFS & weighted parity (r=128, seed=0x71c9208d)
const rad = 128n, span = 257, stride = 512, sz = stride * span
const hexGoals = new BigInt64Array([0n, 0n])
const hexBlocked = new Uint8Array(sz)
const hexOut = new BigInt64Array(span * span)
const hexReached = s.ba_hex_bfs_dists(rad, ptr(hexGoals), 2n, ptr(hexBlocked), BigInt(sz), ptr(hexOut), BigInt(hexOut.length), ptr(statusBuf), 1n)
if (statusBuf[0] !== 1) throw new Error("hex-bfs status failed")
let hexChk = fnvMix(FNV0, hexReached)
for (let i = 0; i < hexOut.length; i++) hexChk = fnvMix(hexChk, BigInt.asUintN(64, hexOut[i]!))
if (hexChk.toString() !== GOLDEN_CHECKSUMS["hex-bfs"]) throw new Error(`hex-bfs mismatch ${hexChk} != ${GOLDEN_CHECKSUMS["hex-bfs"]}`)

const hexRng = makePrng(DATA_SEED)
const hexCosts = new Uint32Array(sz)
for (let i = 0; i < sz; i++) hexCosts[i] = 1 + hexRng.nextInt(10)
const hexWSettled = s.ba_hex_weighted_dists(rad, ptr(hexGoals), 2n, ptr(hexCosts), BigInt(sz), ptr(hexOut), BigInt(hexOut.length), ptr(statusBuf), 1n)
if (statusBuf[0] !== 1) throw new Error("hex-weighted status failed")
let hexWChk = fnvMix(FNV0, hexWSettled)
for (let i = 0; i < hexOut.length; i++) hexWChk = fnvMix(hexWChk, BigInt.asUintN(64, hexOut[i]!))
if (hexWChk.toString() !== GOLDEN_CHECKSUMS["hex-weighted"]) throw new Error(`hex-weighted mismatch ${hexWChk} != ${GOLDEN_CHECKSUMS["hex-weighted"]}`)
console.log("PARITY: 9/9 EXACT vs pinned native golden checksums (uBuild, lBuild, searchCounts, uKnn100, lKnn100, soaKnn1, soaKnn100, hex-bfs, hex-weighted)")

if (verifyOnly) {
  s.blood_thread_leave()
  process.exit(0)
}

// 4. Interleaved latency comparison (optional Flatbush via FLATBUSH_PATH / bench/ts/node_modules and optional TS peer)
const loadBefore = loadavg()
const canaryBoxes = makeBoxesF64(200_000, "uniform", DATA_SEED)
const canaryOut = new Int32Array(200_000)
const runCanary = () => {
  Bun.gc(true)
  const sArr: number[] = []
  for (let i = 0; i < 41; i++) {
    const t0 = Bun.nanoseconds()
    s.ba_rtree_build_indices(ptr(canaryBoxes), BigInt(canaryBoxes.length), 200_000n, 16n, ptr(canaryOut), 200_000n, ptr(statusBuf), 1n)
    sArr.push(Bun.nanoseconds() - t0)
  }
  sArr.sort((a, b) => a - b)
  return sArr[20]!
}
const canaryBefore = settleCanary(runCanary, 4, 8)

let benchSink = 0
function runInterleaved(name: string, fns: Array<[string, () => number]>) {
  // 5 full warmups per engine so JSC FTL compiles Flatbush hot loops before timing
  for (let w = 0; w < 5; w++) {
    for (const [, fn] of fns) benchSink ^= fn()
  }
  Bun.gc(true)
  const buckets = new Map<string, number[]>(fns.map(([k]) => [k, []]))
  for (let r = 0; r < rounds; r++) {
    for (let j = 0; j < fns.length; j++) {
      const [label, fn] = fns[(r + j) % fns.length]!
      const t0 = Bun.nanoseconds()
      const rv = fn()
      buckets.get(label)!.push(Bun.nanoseconds() - t0)
      benchSink = (benchSink + rv) | 0
    }
  }
  const rows = fns.map(([label]) => ({ lang: label, ...stats(buckets.get(label)!) }))
  const b0 = rows[0]!.median_ns
  console.log(`${name.padEnd(28)} ` + rows.map(r => `${r.lang}=${(r.median_ns / 1e6).toFixed(2)}ms[${(r.ci95_lo_ns / 1e6).toFixed(2)}..${(r.ci95_hi_ns / 1e6).toFixed(2)}]/p99:${(r.p99_ns / 1e6).toFixed(2)}ms(${(r.median_ns / b0).toFixed(2)}x)`).join("  "))
  return { name, rows }
}

const buildFns: Array<[string, () => number]> = [
  ["blood-ffi", () => Number(s.ba_rtree_build_indices(ptr(uBoxes), BigInt(uBoxes.length), BigInt(n), 16n, ptr(outIdx), BigInt(n), ptr(statusBuf), 1n)) ^ (outIdx[n >> 1] ?? 0)],
]
const knnQonlyFns: Array<[string, () => number]> = [
  ["blood-ffi-soa-batched-qonly", () => Number(s.ba_rtree_knn_soa(
    ptr(soaBx0), BigInt(totalNodes), ptr(soaBy0), BigInt(totalNodes),
    ptr(soaBx1), BigInt(totalNodes), ptr(soaBy1), BigInt(totalNodes),
    ptr(soaIdx), BigInt(totalNodes), ptr(soaBnd), BigInt(numLevels),
    BigInt(n), 16n, ptr(lQ), BigInt(lQ.length), BigInt(qc), BigInt(k), Infinity, ptr(outKnn), BigInt(outKnn.length), ptr(statusBuf), 1n,
  )) ^ (outKnn[0] ?? 0)],
]
const knnBuildFns: Array<[string, () => number]> = [
  ["blood-ffi-build+knn-batched", () => Number(s.ba_rtree_knn_batch(ptr(lBoxes), BigInt(lBoxes.length), BigInt(n), 16n, ptr(lQ), BigInt(lQ.length), BigInt(qc), BigInt(k), Infinity, ptr(outKnn), BigInt(outKnn.length), ptr(statusBuf), 1n)) ^ (outKnn[0] ?? 0)],
]

const fbPath = resolveFlatbushPath()
if (fbPath) {
  const { default: Flatbush } = await import(fbPath)
  const fbLineTree = new Flatbush(n, 16, Float64Array)
  for (let i = 0; i < n; i++) fbLineTree.add(lBoxes[i * 4]!, lBoxes[i * 4 + 1]!, lBoxes[i * 4 + 2]!, lBoxes[i * 4 + 3]!)
  fbLineTree.finish()
  buildFns.push(["flatbush", () => { const t = new Flatbush(n, 16, Float64Array); for (let i = 0; i < n; i++) t.add(uBoxes[i * 4]!, uBoxes[i * 4 + 1]!, uBoxes[i * 4 + 2]!, uBoxes[i * 4 + 3]!); t.finish(); return t.numItems }])
  knnQonlyFns.push(["flatbush-qonly-alloc", () => { let acc = 0; for (let q = 0; q < qc; q++) { const r = fbLineTree.neighbors(lPts[q]!.x, lPts[q]!.y, k); acc = (acc + r.length + (r[0] ?? 0)) | 0 } return acc }])
  knnBuildFns.push(["flatbush-build+knn-alloc", () => { const t = new Flatbush(n, 16, Float64Array); for (let i = 0; i < n; i++) t.add(lBoxes[i * 4]!, lBoxes[i * 4 + 1]!, lBoxes[i * 4 + 2]!, lBoxes[i * 4 + 3]!); t.finish(); let acc = 0; for (let q = 0; q < qc; q++) { const r = t.neighbors(lPts[q]!.x, lPts[q]!.y, k); acc = (acc + r.length + (r[0] ?? 0)) | 0 } return acc }])
}

if (!fbPath) {
  console.log("[info] Flatbush not installed (run `bun install --frozen-lockfile --cwd bench/ts` or set FLATBUSH_PATH); benchmarking Blood bun:ffi standalone.")
}

const benchResults = [
  runInterleaved("build-uniform-1M", buildFns),
  runInterleaved("knn2048-line-1M-k100-qonly", knnQonlyFns),
  runInterleaved("build+knn2048-line-1M-k100", knnBuildFns),
  runInterleaved("hex-bfs-r128", [
    ["blood-ffi", () => Number(s.ba_hex_bfs_dists(rad, ptr(hexGoals), 2n, ptr(hexBlocked), BigInt(sz), ptr(hexOut), BigInt(hexOut.length), ptr(statusBuf), 1n)) ^ Number(hexOut[0] ?? 0n)],
  ]),
  runInterleaved("hex-weighted-r128", [
    ["blood-ffi", () => Number(s.ba_hex_weighted_dists(rad, ptr(hexGoals), 2n, ptr(hexCosts), BigInt(sz), ptr(hexOut), BigInt(hexOut.length), ptr(statusBuf), 1n)) ^ Number(hexOut[0] ?? 0n)],
  ]),
]
if (benchSink === 0x7fff_ffff) console.log(benchSink)

const canaryAfter = runCanary()
const canaryDriftPct = ((canaryAfter - canaryBefore) / canaryBefore) * 100
const canaryOk = Math.abs(canaryDriftPct) <= 5.0
const loadAfter = loadavg()
s.blood_thread_leave()
console.log(`Canary (build 200K): ${(canaryBefore / 1e6).toFixed(2)}ms -> ${(canaryAfter / 1e6).toFixed(2)}ms (drift ${canaryDriftPct.toFixed(2)}%, ok=${canaryOk})`)

if (saveTag) {
  const outPath = `${REPO_ROOT}/bench/results/${saveTag}.json`
  writeFileSync(outPath, JSON.stringify({
    tag: saveTag,
    captured_at: new Date().toISOString(),
    host: `${process.platform}-${process.arch}`,
    rounds,
    dylib_bytes: Bun.file(dylibPath).size,
    micro_noop_slice_ns_per_call: Number(microNsPerCall.toFixed(2)),
    canary_before_ns: canaryBefore,
    canary_after_ns: canaryAfter,
    canary_drift_pct: Number(canaryDriftPct.toFixed(2)),
    canary_ok: canaryOk,
    trap_isolation: {
      assert_trap_code: bad1Code,
      assert_trap_msg: bad1Msg,
      null_slice_trap_code: badNullCode,
      empty_count_zero_status: 1,
      invalid_box_status: 0,
      recovered: true,
    },
    parity: "9/9 EXACT vs pinned native golden checksums + brute-force searchCounts (incl. zero-copy prebuilt SoA kNN, count=0 status & u64 overflow guards)",
    load_before: loadBefore,
    load_after: loadAfter,
    abi_caveats: [
      "@export functions cannot be generic, cannot declare fails, and cannot return [T]/Vec<T>/buf<T> (caller owns TypedArray output buffers).",
      "mut slice parameters trap pairwise overlap on entry; (NULL, n>0) traps cleanly instead of crashing Bun.",
      "blood_cdylib_last_trap() returns 1 on trap and clears to 0 on next normal return.",
      "Foreign Bun threads call blood_thread_enter()/blood_thread_leave(); macOS _tlv_atexit tears down arenas automatically.",
      "All build/query exports require out_status[0] (1=ok, 0=invalid input/overflow/short buffer) so valid count=0 results are unambiguous.",
      "Zero-copy prebuilt query reuse (ba_rtree_build_soa + ba_rtree_knn_soa) avoids global state and std.Unsafe by storing SoA columns in caller-owned JS TypedArrays; O(total_nodes) SoA validation amortizes over batches of queries.",
      "knn2048-line-1M-k100-qonly compares batched zero-alloc Blood SoA FFI (1 call for 2,048 queries into a preallocated Int32Array) against 2,048 calls to Flatbush's per-query allocating neighbors() JS API.",
    ],
    results: benchResults,
  }, null, 2))
  console.log(`Saved ${outPath}`)
} else {
  console.log("[info] Pass --save <tag> to write bench/results/<tag>.json (leaving tracked receipts untouched).")
}
