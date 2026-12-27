import { existsSync } from "node:fs"
import { resolve } from "node:path"

export const REPO_ROOT = resolve(import.meta.dir, "../..")

export const DATA_SEED = 0x71c9_208d >>> 0
export const QUERY_SEED = 0x423a_f5d1 >>> 0

export const FNV_PRIME = 0x100000001b3n
export const FNV0 = 0xcbf29ce484222325n
const MASK64 = 0xffffffffffffffffn

export type Distribution = "uniform" | "clustered" | "grid" | "line"
export type Point2D = { x: number; y: number }

export function nativeLibExt(): "dylib" | "so" | "dll" {
  if (process.platform === "darwin") return "dylib"
  if (process.platform === "win32") return "dll"
  return "so"
}

export function resolveFlatbushPath(): string | null {
  const envPath = process.env.FLATBUSH_PATH?.trim()
  if (envPath && existsSync(envPath)) return envPath
  const local = `${REPO_ROOT}/bench/ts/node_modules/flatbush/index.js`
  if (existsSync(local)) return local
  return null
}

export function parsePositionalTag(args: string[], defaultTag: string, valueFlags: string[] = ["--rounds", "--only"]): string {
  for (let i = 0; i < args.length; i++) {
    const a = args[i]!
    if (valueFlags.includes(a)) {
      if (i + 1 < args.length && !args[i + 1]!.startsWith("--")) i++
      continue
    }
    if (!a.startsWith("--")) return a
  }
  return defaultTag
}

export function parsePositiveIntFlag(args: string[], flag: string, defaultVal: number): number {
  const idx = args.indexOf(flag)
  if (idx < 0 || idx + 1 >= args.length) return defaultVal
  const raw = args[idx + 1]!
  if (raw.startsWith("--")) return defaultVal
  const n = Number(raw)
  return Number.isInteger(n) && n >= 1 ? n : defaultVal
}

/** Settle short-burst DVFS before taking `canaryBefore` without relaxing the `|drift| <= 5%` gate. */
export function settleCanary(measure: () => number, minWarmups = 5, maxWarmups = 12): number {
  let prev = measure()
  for (let w = 0; w < maxWarmups; w++) {
    const cur = measure()
    if (w >= minWarmups && Math.abs(cur - prev) / prev <= 0.015) break
    prev = cur
  }
  return measure()
}

export function fnvMix(h: bigint, v: bigint): bigint {
  return ((h ^ (v & MASK64)) * FNV_PRIME) & MASK64
}

export function hashI32(h: bigint, xs: ArrayLike<number>, count: number): bigint {
  let acc = fnvMix(h, BigInt(count))
  for (let i = 0; i < count; i++) acc = fnvMix(acc, BigInt(xs[i]! >>> 0))
  return acc
}

export function hashI32Sorted(h: bigint, xs: ArrayLike<number>, count: number): bigint {
  const tmp = new Int32Array(count)
  for (let i = 0; i < count; i++) tmp[i] = xs[i]!
  tmp.sort()
  return hashI32(h, tmp, count)
}

export function bootstrapMedianCI(sorted: number[], seed = 0x51a72026, iters = 2000): [number, number] {
  const n = sorted.length
  const mid = Math.floor(n / 2)
  let s = seed >>> 0
  const rand = () => {
    s = (s + 0x6d2b79f5) >>> 0
    let t = Math.imul(s ^ (s >>> 15), 1 | s)
    t = (t + Math.imul(t ^ (t >>> 7), 61 | t)) ^ t
    return ((t ^ (t >>> 14)) >>> 0) / 4294967296
  }
  const meds = new Float64Array(iters)
  const buf = new Float64Array(n)
  for (let b = 0; b < iters; b++) {
    for (let i = 0; i < n; i++) buf[i] = sorted[Math.floor(rand() * n)]!
    buf.sort()
    meds[b] = buf[mid]!
  }
  meds.sort()
  return [meds[Math.floor(iters * 0.025)]!, meds[Math.floor(iters * 0.975)]!]
}

const INV_U32 = 2.3283064365386963e-10
const TWO_PI = 6.28318530717958647692
const MIN_SUBNORMAL = Number.MIN_VALUE

/** Bit-for-bit match to `core/prng.blood` (`xoshiro128**` seeded via SplitMix32). */
export function makePrng(seed: number) {
  let sm = seed >>> 0
  const splitMixNext = () => {
    sm = (sm + 0x9e3779b9) >>> 0
    let t = sm
    t = Math.imul(t ^ (t >>> 16), 0x85ebca6b) >>> 0
    t = Math.imul(t ^ (t >>> 13), 0xc2b2ae35) >>> 0
    return (t ^ (t >>> 16)) >>> 0
  }
  let s0 = splitMixNext()
  let s1 = splitMixNext()
  let s2 = splitMixNext()
  let s3 = splitMixNext()
  if ((s0 | s1 | s2 | s3) === 0) s0 = 1
  let hasSpare = false
  let spare = 0.0

  const rotl32 = (x: number, k: number) => ((x << k) | (x >>> (32 - k))) >>> 0

  const nextU32 = () => {
    const res = Math.imul(rotl32(Math.imul(s1, 5) >>> 0, 7), 9) >>> 0
    const t = (s1 << 9) >>> 0
    s2 = (s2 ^ s0) >>> 0
    s3 = (s3 ^ s1) >>> 0
    s1 = (s1 ^ s2) >>> 0
    s0 = (s0 ^ s3) >>> 0
    s2 = (s2 ^ t) >>> 0
    s3 = rotl32(s3, 11)
    return res
  }

  const nextFloat = () => nextU32() * INV_U32

  const nextRange = (lo: number, hi: number) => {
    const u = nextFloat()
    if (lo >= hi) return lo
    const span = hi - lo
    const v = Number.isFinite(span) ? lo + span * u : lo * (1.0 - u) + hi * u
    if (v < hi) return v
    const mag = Math.abs(hi) * Number.EPSILON
    const cand = hi - (mag > MIN_SUBNORMAL ? mag : MIN_SUBNORMAL)
    return cand > lo ? cand : lo
  }

  const nextInt = (bound: number) => {
    if (bound <= 1) return 0
    const span = 0x100000000
    const limit = span - (span % bound)
    for (;;) {
      const v = nextU32()
      if (v < limit) return v % bound
    }
  }

  const nextGaussian = (mean: number, stdDev: number) => {
    if (hasSpare) {
      hasSpare = false
      return mean + spare * stdDev
    }
    const uRaw = nextFloat()
    const u1 = uRaw > 1e-15 ? uRaw : 1e-15
    const u2 = nextFloat() * TWO_PI
    const mag = Math.sqrt(-2.0 * Math.log(u1))
    spare = mag * Math.sin(u2)
    hasSpare = true
    return mean + mag * Math.cos(u2) * stdDev
  }

  return { nextU32, nextFloat, nextRange, nextInt, nextGaussian }
}

/** Bit-for-bit match to `spatial/data.blood#make_boxes_f64`. */
export function makeBoxesF64(n: number, dist: Distribution, seed = DATA_SEED): Float64Array {
  const rng = makePrng(seed)
  const boxes = new Float64Array(n * 4)
  const side = n === 0 ? 0 : Math.ceil(Math.sqrt(n))
  for (let id = 0; id < n; id++) {
    let x = 0.0
    let y = 0.0
    if (dist === "uniform") {
      x = rng.nextRange(-512.0, 512.0)
      y = rng.nextRange(-512.0, 512.0)
    } else if (dist === "clustered") {
      const blob = rng.nextInt(8)
      x = rng.nextGaussian((blob % 4) * 256.0 - 384.0, 4.0)
      y = rng.nextGaussian((blob >> 2) * 512.0 - 256.0, 4.0)
    } else if (dist === "grid") {
      const step = 1024.0 / side
      x = ((id % side) + 0.5) * step - 512.0
      y = (Math.floor(id / side) + 0.5) * step - 512.0
    } else {
      const u = rng.nextFloat()
      x = 1024.0 * (u * u * u) - 512.0
      y = x * 0.75 + rng.nextGaussian(0.0, 0.05)
    }
    const p = id * 4
    boxes[p] = x
    boxes[p + 1] = y
    boxes[p + 2] = x
    boxes[p + 3] = y
  }
  return boxes
}

/** Bit-for-bit match to `spatial/data.blood#make_queries_f64`. */
export function makeQueriesF64(boxes: Float64Array, count: number, seed = QUERY_SEED): Point2D[] {
  const rng = makePrng(seed)
  const n = boxes.length / 4
  const pts: Point2D[] = new Array(count)
  for (let i = 0; i < count; i++) {
    if (i % 4 === 0 || n === 0) {
      pts[i] = { x: rng.nextRange(-512.0, 512.0), y: rng.nextRange(-512.0, 512.0) }
    } else {
      const p = rng.nextInt(n) * 4
      pts[i] = {
        x: boxes[p]! + rng.nextGaussian(0.0, 1.0),
        y: boxes[p + 1]! + rng.nextGaussian(0.0, 1.0),
      }
    }
  }
  return pts
}
