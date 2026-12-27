use std::env;
use std::time::Instant;

const DATA_SEED: u32 = 0x71c9_208d;
const QUERY_SEED: u32 = 0x423a_f5d1;
const NODE_SIZE: usize = 16;
const TWO_PI: f64 = 6.28318530717958647692;
const MIN_SUBNORMAL: f64 = 4.9406564584124654e-324;
const FNV0: u64 = 0xcbf29ce484222325;

#[inline] fn fnv_mix(h: u64, v: u64) -> u64 { (h ^ v).wrapping_mul(0x100000001b3) }
fn hash_i32_slice(mut h: u64, xs: &[i32]) -> u64 {
    h = fnv_mix(h, xs.len() as u64);
    for &x in xs { h = fnv_mix(h, x as u32 as u64); }
    h
}
fn hash_i32_sorted(h: u64, xs: &mut [i32]) -> u64 {
    xs.sort_unstable();
    hash_i32_slice(h, xs)
}

struct Prng { s0: u32, s1: u32, s2: u32, s3: u32, has_spare: bool, spare: f64 }
fn split_mix_next(z: &mut u32) -> u32 {
    *z = z.wrapping_add(0x9e37_79b9);
    let mut t = *z;
    t = (t ^ (t >> 16)).wrapping_mul(0x85eb_ca6b);
    t = (t ^ (t >> 13)).wrapping_mul(0xc2b2_ae35);
    t ^ (t >> 16)
}
impl Prng {
    fn new(mut seed: u32) -> Self {
        Self { s0: split_mix_next(&mut seed), s1: split_mix_next(&mut seed), s2: split_mix_next(&mut seed), s3: split_mix_next(&mut seed), has_spare: false, spare: 0.0 }
    }
    fn next_u32(&mut self) -> u32 {
        let res = self.s1.wrapping_mul(5).rotate_left(7).wrapping_mul(9);
        let t = self.s1 << 9;
        self.s2 ^= self.s0; self.s3 ^= self.s1; self.s1 ^= self.s2; self.s0 ^= self.s3;
        self.s2 ^= t; self.s3 = self.s3.rotate_left(11);
        res
    }
    fn next_float(&mut self) -> f64 { self.next_u32() as f64 * 2.328_306_436_538_696_3e-10 }
    fn next_range(&mut self, lo: f64, hi: f64) -> f64 {
        let u = self.next_float();
        if lo >= hi { return lo; }
        let span = hi - lo;
        let v = if span.is_finite() { lo + span * u } else { lo * (1.0 - u) + hi * u };
        if v < hi { return v; }
        let step = (hi.abs() * f64::EPSILON).max(MIN_SUBNORMAL);
        (hi - step).max(lo)
    }
    fn next_int(&mut self, bound: u32) -> u32 {
        if bound <= 1 { return 0; }
        let span: u64 = 0x1_0000_0000; let b = bound as u64; let limit = span - (span % b);
        loop { let v = self.next_u32() as u64; if v < limit { return (v % b) as u32; } }
    }
    fn next_gaussian(&mut self, mean: f64, sd: f64) -> f64 {
        if self.has_spare { self.has_spare = false; return mean + self.spare * sd; }
        let u1 = self.next_float().max(1e-15); let u2 = self.next_float() * TWO_PI;
        let mag = (-2.0 * u1.ln()).sqrt();
        self.spare = mag * u2.sin(); self.has_spare = true;
        mean + mag * u2.cos() * sd
    }
}

#[inline] fn spread16(v: u32) -> u32 {
    let mut n = v & 0xffff;
    n = (n | (n << 8)) & 0x00ff_00ff;
    n = (n | (n << 4)) & 0x0f0f_0f0f;
    n = (n | (n << 2)) & 0x3333_3333;
    (n | (n << 1)) & 0x5555_5555
}
fn hilbert_xy32(x: u32, y: u32) -> u32 {
    let (ix, iy) = (x & 0xffff, y & 0xffff);
    let a0 = ix ^ iy; let b0 = 0xffff ^ a0; let c0 = 0xffff ^ (ix | iy); let d0 = ix & (iy ^ 0xffff);
    let mut a = a0 | (b0 >> 1); let mut b = (a0 >> 1) ^ a0;
    let mut c = c0 ^ ((c0 >> 1) ^ (b0 & (d0 >> 1))); let mut d = d0 ^ ((a0 & (c0 >> 1)) ^ (d0 >> 1));
    for s in [2u32, 4u32] {
        let (as_, bs, cs, ds, ab) = (a >> s, b >> s, c >> s, d >> s, a ^ b);
        let na = (a & as_) ^ (b & bs); let nb = (a & bs) ^ (b & (ab >> s));
        let nc = c ^ ((a & cs) ^ (b & ds)); let nd = d ^ ((b & cs) ^ (ab & ds));
        a = na; b = nb; c = nc; d = nd;
    }
    let cc = c ^ ((a & (c >> 8)) ^ (b & (d >> 8))); let dd = d ^ ((b & (c >> 8)) ^ ((a ^ b) & (d >> 8)));
    let aa = ix ^ iy; let bb = (dd ^ (dd >> 1)) | (0xffff ^ (aa | (cc ^ (cc >> 1))));
    (spread16(bb) << 1) | spread16(aa)
}

fn radix_sort_u32(keys: &[u32]) -> Vec<i32> {
    let n = keys.len();
    let mut counts = vec![0u32; 5120];
    let cv = &mut counts[..5120];
    for &k in keys {
        cv[(k & 2047) as usize] += 1;
        cv[2048 + ((k >> 11) & 2047) as usize] += 1;
        cv[4096 + (k >> 22) as usize] += 1;
    }
    let (mut s0, mut s1, mut s2) = (0u32, 0u32, 0u32);
    for i in 0..2048 {
        let c0 = cv[i]; cv[i] = s0; s0 += c0;
        let c1 = cv[2048 + i]; cv[2048 + i] = s1; s1 += c1;
        if i < 1024 { let c2 = cv[4096 + i]; cv[4096 + i] = s2; s2 += c2; }
    }
    let mut a = vec![0i32; n]; let mut b = vec![0i32; n];
    let (av, bv) = (&mut a[..n], &mut b[..n]);
    for (i, &k) in keys.iter().enumerate() {
        let bi = (k & 2047) as usize;
        let pos = cv[bi] as usize;
        cv[bi] += 1;
        if pos < n { av[pos] = i as i32; }
    }
    for &id in av.iter() {
        let idu = id as usize;
        if idu >= n { continue; }
        let bi = 2048 + ((keys[idu] >> 11) & 2047) as usize;
        let pos = cv[bi] as usize;
        cv[bi] += 1;
        if pos < n { bv[pos] = id; }
    }
    for &id in bv.iter() {
        let idu = id as usize;
        if idu >= n { continue; }
        let bi = 4096 + (keys[idu] >> 22) as usize;
        let pos = cv[bi] as usize;
        cv[bi] += 1;
        if pos < n { av[pos] = id; }
    }
    a
}

struct MinHeap4 { prios: Vec<f64>, keys: Vec<i32>, len: usize }
#[inline] fn min4_idx(p: &[f64], c0: usize) -> usize {
    let a = c0 + ((p[c0 + 1] < p[c0]) as usize);
    let b = c0 + 2 + ((p[c0 + 3] < p[c0 + 2]) as usize);
    if p[b] < p[a] { b } else { a }
}
#[inline] fn sift_down4(prios: &mut [f64], keys: &mut [i32], n: usize, key: i32, prio: f64) {
    let (mut pos, full) = (0usize, if n >= 5 { (n - 1) >> 2 } else { 0 });
    while pos < full {
        let c0 = (pos << 2) + 1; if c0 + 3 >= n { break; }
        let ch = min4_idx(prios, c0); let cp = prios[ch];
        if prio <= cp { keys[pos] = key; prios[pos] = prio; return; }
        keys[pos] = keys[ch]; prios[pos] = cp; pos = ch;
    }
    let c0 = (pos << 2) + 1;
    if c0 < n {
        let (mut best, mut bp) = (c0, prios[c0]);
        for i in 1..4 { if c0 + i < n && prios[c0 + i] < bp { best = c0 + i; bp = prios[best]; } }
        if bp < prio { keys[pos] = keys[best]; prios[pos] = bp; pos = best; }
    }
    keys[pos] = key; prios[pos] = prio;
}
impl MinHeap4 {
    fn new(cap: usize) -> Self { let c = cap.max(16); Self { prios: vec![0.0; c], keys: vec![0; c], len: 0 } }
    fn clear(&mut self) { self.len = 0; }
    fn push(&mut self, key: i32, prio: f64) {
        if self.len >= self.keys.len() {
            let add = self.keys.len().max(16);
            self.prios.resize(self.prios.len() + add, 0.0);
            self.keys.resize(self.keys.len() + add, 0);
        }
        let mut slot = self.len; self.len += 1;
        while slot > 0 {
            let parent = (slot - 1) >> 2; let pp = self.prios[parent];
            if prio >= pp { break; }
            self.keys[slot] = self.keys[parent]; self.prios[slot] = pp;
            slot = parent;
        }
        self.keys[slot] = key; self.prios[slot] = prio;
    }
    fn pop(&mut self) -> i32 {
        let top = self.keys[0]; self.len -= 1; let last = self.len;
        if last > 0 { let (k, p) = (self.keys[last], self.prios[last]); sift_down4(&mut self.prios, &mut self.keys, last, k, p); }
        top
    }
    fn replace_top(&mut self, key: i32, prio: f64) {
        if self.len == 0 { self.push(key, prio); return; }
        sift_down4(&mut self.prios, &mut self.keys, self.len, key, prio);
    }
}

/* Matched SoA box columns + node-indexed level_bounds + 4-ary heap */
struct RTree {
    n: usize,
    bx0: Vec<f64>, by0: Vec<f64>, bx1: Vec<f64>, by1: Vec<f64>,
    indices: Vec<i32>,
    bounds: Vec<usize>,
    queue: Vec<usize>, knn_pos: Vec<usize>, knn_dist: Vec<f64>, knn_lvl: Vec<u8>,
    heap: MinHeap4, k_heap: MinHeap4,
}

#[inline] fn axis_d(lo: f64, hi: f64, q: f64) -> f64 { (lo - q).max(q - hi).max(0.0) }
#[inline] fn select_min(pos: &mut [usize], dist: &mut [f64], lvl: &mut [u8], start: usize, target: usize) {
    let (mut best, mut bv) = (target, dist[target]);
    for i in start..target { if dist[i] < bv { bv = dist[i]; best = i; } }
    if best != target { pos.swap(best, target); dist.swap(best, target); lvl.swap(best, target); }
}

impl RTree {
    fn build(coords: &[f64], n: usize) -> Self {
        let mut bounds = Vec::new();
        let eff = n.max(1); bounds.push(eff);
        let (mut cnt, mut total) = (eff, eff);
        while cnt > 1 { cnt = (cnt + NODE_SIZE - 1) / NODE_SIZE; total += cnt; bounds.push(total); }
        let sc = bounds.len() * NODE_SIZE + 4;
        let (mut min_x, mut min_y, mut max_x, mut max_y) = (f64::INFINITY, f64::INFINITY, f64::NEG_INFINITY, f64::NEG_INFINITY);
        for i in 0..n {
            let p = i * 4;
            let (x0, y0, x1, y1) = (coords[p], coords[p+1], coords[p+2], coords[p+3]);
            assert!(x0.is_finite() && y0.is_finite() && x1.is_finite() && y1.is_finite() && x0 <= x1 && y0 <= y1);
            if x0 < min_x { min_x = x0; } if y0 < min_y { min_y = y0; }
            if x1 > max_x { max_x = x1; } if y1 > max_y { max_y = y1; }
        }
        let (rsx, rsy) = (max_x - min_x, max_y - min_y);
        let (hx_f, hy_f) = (!rsx.is_finite(), !rsy.is_finite());
        let sx = if hx_f { max_x * 0.5 - min_x * 0.5 } else { rsx };
        let sy = if hy_f { max_y * 0.5 - min_y * 0.5 } else { rsy };
        let iw = if sx > 0.0 && sx.is_finite() { 65535.0 / sx } else { 0.0 };
        let ih = if sy > 0.0 && sy.is_finite() { 65535.0 / sy } else { 0.0 };
        let mut k32 = vec![0u32; n];
        for i in 0..n {
            let p = i * 4;
            let (cx, cy) = (coords[p]*0.5 + coords[p+2]*0.5, coords[p+1]*0.5 + coords[p+3]*0.5);
            let hxv = (if hx_f { cx*0.5 - min_x*0.5 } else { cx - min_x }) * iw;
            let hyv = (if hy_f { cy*0.5 - min_y*0.5 } else { cy - min_y }) * ih;
            let hx = if !hxv.is_finite() || hxv <= 0.0 { 0 } else if hxv >= 65535.0 { 65535 } else { hxv as u32 };
            let hy = if !hyv.is_finite() || hyv <= 0.0 { 0 } else if hyv >= 65535.0 { 65535 } else { hyv as u32 };
            k32[i] = hilbert_xy32(hx, hy);
        }
        let perm = radix_sort_u32(&k32);
        let (mut bx0, mut by0, mut bx1, mut by1) = (vec![0.0; total], vec![0.0; total], vec![0.0; total], vec![0.0; total]);
        let mut indices = vec![0i32; total];
        assert!(coords.len() >= n * 4);
        let coords_s = &coords[..n * 4];
        {
            let (bx0_s, by0_s, bx1_s, by1_s, idx_s) = (&mut bx0[..total], &mut by0[..total], &mut bx1[..total], &mut by1[..total], &mut indices[..total]);
            for (i, &id) in perm.iter().enumerate() {
                let idu = id as usize;
                if i >= n || idu >= n { continue; }
                let src = idu * 4;
                idx_s[i] = id;
                bx0_s[i] = coords_s[src]; by0_s[i] = coords_s[src+1]; bx1_s[i] = coords_s[src+2]; by1_s[i] = coords_s[src+3];
            }
            let (mut rp, mut wp) = (0usize, n);
            for lvl in 0..bounds.len() - 1 {
                let ep = bounds[lvl].min(total);
                while rp < ep && wp < total {
                    let ns = rp; let lim = (ns + NODE_SIZE).min(ep);
                    let (mut x0, mut y0, mut x1, mut y1) = (f64::INFINITY, f64::INFINITY, f64::NEG_INFINITY, f64::NEG_INFINITY);
                    for p in ns..lim {
                        if bx0_s[p] < x0 { x0 = bx0_s[p]; } if by0_s[p] < y0 { y0 = by0_s[p]; }
                        if bx1_s[p] > x1 { x1 = bx1_s[p]; } if by1_s[p] > y1 { y1 = by1_s[p]; }
                    }
                    bx0_s[wp] = x0; by0_s[wp] = y0; bx1_s[wp] = x1; by1_s[wp] = y1;
                    idx_s[wp] = ns as i32;
                    rp = lim; wp += 1;
                }
            }
        }
        Self { n, bx0, by0, bx1, by1, indices, bounds, queue: vec![0; sc * 2], knn_pos: vec![0; sc], knn_dist: vec![0.0; sc], knn_lvl: vec![0; sc], heap: MinHeap4::new(n.min(256)), k_heap: MinHeap4::new(n.min(128)) }
    }

    fn search_into(&mut self, qx0: f64, qy0: f64, qx1: f64, qy1: f64, out: &mut [i32]) -> usize {
        let total = self.bx0.len();
        assert!(self.by0.len() == total && self.bx1.len() == total && self.by1.len() == total && self.indices.len() == total && !self.bounds.is_empty());
        let (bx0, by0, bx1, by1, indices, bounds) = (&self.bx0[..total], &self.by0[..total], &self.bx1[..total], &self.by1[..total], &self.indices[..total], &self.bounds[..]);
        let queue = &mut self.queue[..];
        let cap = out.len(); let top = bounds.len() - 1;
        queue[0] = bounds[top] - 1; queue[1] = top;
        let (mut oc, mut qt) = (0usize, 2usize);
        while qt > 0 && oc < cap {
            qt -= 1; let lvl = queue[qt];
            qt -= 1; let np = queue[qt];
            let end = (np + NODE_SIZE).min(bounds[lvl]).min(total);
            if lvl == 0 {
                let mut p = np;
                while p < end && oc < cap {
                    if qx1 >= bx0[p] && qx0 <= bx1[p] && qy1 >= by0[p] && qy0 <= by1[p] {
                        out[oc] = indices[p]; oc += 1;
                    }
                    p += 1;
                }
                continue;
            }
            let mut p = np;
            while p < end && oc < cap {
                let (x0, x1) = (bx0[p], bx1[p]);
                if qx1 >= x0 && qx0 <= x1 {
                    let (y0, y1) = (by0[p], by1[p]);
                    if qy1 >= y0 && qy0 <= y1 {
                        let id = indices[p] as usize;
                        if qx0 <= x0 && qx1 >= x1 && qy0 <= y0 && qy1 >= y1 {
                            let mut ls = id;
                            for _ in 0..lvl-1 { ls = indices[ls] as usize; }
                            let mx = (ls + NODE_SIZE.pow(lvl as u32)).min(self.n).min(ls + (cap - oc)).min(total);
                            for i in ls..mx { out[oc] = indices[i]; oc += 1; }
                        } else {
                            queue[qt] = id; queue[qt+1] = lvl - 1; qt += 2;
                        }
                    }
                }
                p += 1;
            }
        }
        oc
    }

    fn knn(&mut self, qx: f64, qy: f64, k: usize, out: &mut [i32]) -> usize {
        let total = self.bx0.len();
        let sc = self.knn_pos.len();
        assert!(self.by0.len() == total && self.bx1.len() == total && self.by1.len() == total && self.indices.len() == total && !self.bounds.is_empty());
        assert!(self.knn_dist.len() == sc && self.knn_lvl.len() == sc && sc > 0);
        let (bx0, by0, bx1, by1, indices, bounds) = (&self.bx0[..total], &self.by0[..total], &self.bx1[..total], &self.by1[..total], &self.indices[..total], &self.bounds[..]);
        let n_items = self.n.min(total);
        if k == 1 {
            let (knn_pos, knn_dist, knn_lvl) = (&mut self.knn_pos[..sc], &mut self.knn_dist[..sc], &mut self.knn_lvl[..sc]);
            let (mut md2, mut near, top) = (f64::INFINITY, -1i32, bounds.len() - 1);
            knn_pos[0] = bounds[top] - 1; knn_dist[0] = 0.0; knn_lvl[0] = top as u8;
            let mut sp = 1usize;
            while sp > 0 && !(near >= 0 && md2 == 0.0) {
                sp -= 1; let nd = knn_dist[sp];
                if nd > md2 || (near >= 0 && nd >= md2) { continue; }
                let (np, lvl) = (knn_pos[sp], knn_lvl[sp] as usize);
                if lvl == 0 {
                    let end = (np + NODE_SIZE).min(n_items);
                    for p in np..end {
                        let dx = axis_d(bx0[p], bx1[p], qx); let dx2 = dx * dx;
                        if dx2 > md2 || (near >= 0 && dx2 >= md2) { continue; }
                        let dy = axis_d(by0[p], by1[p], qy); let d2 = dx2 + dy * dy;
                        if d2 < md2 || (near < 0 && d2 <= md2) {
                            md2 = d2; near = indices[p];
                            if md2 == 0.0 { break; }
                        }
                    }
                    continue;
                }
                let (start, end) = (sp, (np + NODE_SIZE).min(bounds[lvl]).min(total));
                let (mut best_idx, mut best_d2) = (start, f64::INFINITY);
                for p in np..end {
                    let dx = axis_d(bx0[p], bx1[p], qx); let dx2 = dx * dx;
                    if dx2 > md2 || (near >= 0 && dx2 >= md2) { continue; }
                    let dy = axis_d(by0[p], by1[p], qy); let d2 = dx2 + dy * dy;
                    if d2 < md2 || (near < 0 && d2 <= md2) {
                        if sp < sc {
                            if d2 < best_d2 { best_d2 = d2; best_idx = sp; }
                            knn_pos[sp] = indices[p] as usize; knn_dist[sp] = d2; knn_lvl[sp] = (lvl - 1) as u8; sp += 1;
                        }
                    }
                }
                let count = sp - start;
                if count > 1 {
                    let top_i = sp - 1;
                    if best_idx != top_i {
                        knn_pos.swap(best_idx, top_i); knn_dist.swap(best_idx, top_i); knn_lvl.swap(best_idx, top_i);
                    }
                    if lvl <= 1 && count > 2 {
                        let extra = (count - 2).min(2);
                        for i in 1..=extra { select_min(knn_pos, knn_dist, knn_lvl, start, top_i - i); }
                    }
                }
            }
            if near < 0 { return 0; } out[0] = near; return 1;
        }
        if k <= 32 {
            let (knn_pos, knn_dist, knn_lvl) = (&mut self.knn_pos[..sc], &mut self.knn_dist[..sc], &mut self.knn_lvl[..sc]);
            let (mut md2, mut kc, top) = (f64::INFINITY, 0usize, bounds.len() - 1);
            let (mut kd, mut ki) = ([0.0f64; 32], [0i32; 32]);
            knn_pos[0] = bounds[top] - 1; knn_dist[0] = 0.0; knn_lvl[0] = top as u8;
            let mut sp = 1usize;
            while sp > 0 {
                sp -= 1; let nd = knn_dist[sp];
                if nd > md2 || (kc >= k && nd >= md2) { continue; }
                let (np, lvl) = (knn_pos[sp], knn_lvl[sp] as usize);
                if lvl == 0 {
                    let end = (np + NODE_SIZE).min(n_items);
                    for p in np..end {
                        let dx = axis_d(bx0[p], bx1[p], qx); let dx2 = dx * dx;
                        if dx2 > md2 || (kc >= k && dx2 >= md2) { continue; }
                        let dy = axis_d(by0[p], by1[p], qy); let d2 = dx2 + dy * dy;
                        if d2 > md2 || (kc >= k && d2 >= md2) { continue; }
                        let id = indices[p];
                        let mut sh = if kc >= k { k - 1 } else { let s = kc; kc += 1; s };
                        while sh > 0 && kd[sh - 1] > d2 { kd[sh] = kd[sh - 1]; ki[sh] = ki[sh - 1]; sh -= 1; }
                        kd[sh] = d2; ki[sh] = id;
                        if kc >= k { md2 = kd[k - 1]; }
                    }
                    continue;
                }
                let (start, end) = (sp, (np + NODE_SIZE).min(bounds[lvl]).min(total));
                let (mut best_idx, mut best_d2) = (start, f64::INFINITY);
                for p in np..end {
                    let dx = axis_d(bx0[p], bx1[p], qx); let dx2 = dx * dx;
                    if dx2 > md2 || (kc >= k && dx2 >= md2) { continue; }
                    let dy = axis_d(by0[p], by1[p], qy); let d2 = dx2 + dy * dy;
                    if d2 <= md2 && (kc < k || d2 < md2) {
                        if sp < sc {
                            if d2 < best_d2 { best_d2 = d2; best_idx = sp; }
                            knn_pos[sp] = indices[p] as usize; knn_dist[sp] = d2; knn_lvl[sp] = (lvl - 1) as u8; sp += 1;
                        }
                    }
                }
                let count = sp - start;
                if count > 1 {
                    let top_i = sp - 1;
                    if best_idx != top_i {
                        knn_pos.swap(best_idx, top_i); knn_dist.swap(best_idx, top_i); knn_lvl.swap(best_idx, top_i);
                    }
                    if lvl <= 1 && count > 2 {
                        let extra = (count - 2).min(2);
                        for i in 1..=extra { select_min(knn_pos, knn_dist, knn_lvl, start, top_i - i); }
                    }
                }
            }
            out[..kc].copy_from_slice(&ki[..kc]);
            return kc;
        }
        self.heap.clear(); self.k_heap.clear();
        let (mut max_d2, mut kc, le, nl) = (f64::INFINITY, 0usize, n_items, bounds.len());
        if nl == 1 {
            for p in 0..le {
                let dx = axis_d(bx0[p], bx1[p], qx); let dx2 = dx * dx;
                if dx2 > max_d2 || (kc >= k && dx2 >= max_d2) { continue; }
                let dy = axis_d(by0[p], by1[p], qy); let d2 = dx2 + dy * dy;
                if d2 <= max_d2 && (kc < k || d2 < max_d2) {
                    let id = indices[p];
                    if kc >= k { self.k_heap.replace_top(id, -d2); max_d2 = -self.k_heap.prios[0]; }
                    else { self.k_heap.push(id, -d2); kc += 1; if kc >= k { max_d2 = -self.k_heap.prios[0]; } }
                }
            }
            let mut wi = kc; while wi > 0 { wi -= 1; out[wi] = self.k_heap.pop(); } return kc;
        }
        let lvl1_b = bounds[1]; let mut np = bounds[nl - 1] - 1;
        loop {
            if np < le {
                let end = (np + NODE_SIZE).min(le);
                for p in np..end {
                    let dx = axis_d(bx0[p], bx1[p], qx); let dx2 = dx * dx;
                    if dx2 > max_d2 || (kc >= k && dx2 >= max_d2) { continue; }
                    let dy = axis_d(by0[p], by1[p], qy); let d2 = dx2 + dy * dy;
                    if d2 <= max_d2 && (kc < k || d2 < max_d2) {
                        let id = indices[p];
                        if kc >= k { self.k_heap.replace_top(id, -d2); max_d2 = -self.k_heap.prios[0]; }
                        else { self.k_heap.push(id, -d2); kc += 1; if kc >= k { max_d2 = -self.k_heap.prios[0]; } }
                    }
                }
            } else {
                let bound = if np < lvl1_b { lvl1_b } else { *bounds[2..].iter().find(|&&b| np < b).unwrap() };
                let end = (np + NODE_SIZE).min(bound).min(total);
                for p in np..end {
                    let dx = axis_d(bx0[p], bx1[p], qx); let dx2 = dx * dx;
                    if dx2 > max_d2 || (kc >= k && dx2 >= max_d2) { continue; }
                    let dy = axis_d(by0[p], by1[p], qy); let d2 = dx2 + dy * dy;
                    if d2 <= max_d2 && (kc < k || d2 < max_d2) { self.heap.push(indices[p], d2); }
                }
            }
            if self.heap.len == 0 { break; }
            let nd = self.heap.prios[0];
            if nd > max_d2 || (kc >= k && nd >= max_d2) { break; }
            np = self.heap.pop() as usize;
        }
        let mut wi = kc; while wi > 0 { wi -= 1; out[wi] = self.k_heap.pop(); }
        kc
    }
}

fn make_boxes(n: usize, dist: &str) -> Vec<f64> {
    let mut r = Prng::new(DATA_SEED); let mut b = Vec::with_capacity(n * 4);
    let side = (n as f64).sqrt().ceil() as usize;
    for i in 0..n {
        let (x, y) = match dist {
            "uniform" => (r.next_range(-512.0, 512.0), r.next_range(-512.0, 512.0)),
            "clustered" => { let blob = r.next_int(8); (r.next_gaussian((blob % 4) as f64 * 256.0 - 384.0, 4.0), r.next_gaussian((blob >> 2) as f64 * 512.0 - 256.0, 4.0)) }
            "grid" => { let step = 1024.0 / side as f64; (((i % side) as f64 + 0.5) * step - 512.0, ((i / side) as f64 + 0.5) * step - 512.0) }
            _ => { let u = r.next_float(); let xv = 1024.0 * u * u * u - 512.0; (xv, xv * 0.75 + r.next_gaussian(0.0, 0.05)) }
        };
        b.extend_from_slice(&[x, y, x, y]);
    }
    b
}
fn make_queries(boxes: &[f64], n: usize, qc: usize) -> Vec<f64> {
    let mut r = Prng::new(QUERY_SEED); let mut q = Vec::with_capacity(qc * 2);
    for i in 0..qc {
        if i % 4 == 0 { q.push(r.next_range(-512.0, 512.0)); q.push(r.next_range(-512.0, 512.0)); }
        else { let p = r.next_int(n as u32) as usize * 4; q.push(boxes[p] + r.next_gaussian(0.0, 1.0)); q.push(boxes[p+1] + r.next_gaussian(0.0, 1.0)); }
    }
    q
}

fn main() {
    let args: Vec<String> = env::args().collect();
    let (mut mode, mut dist, mut n, mut qc, mut k, mut reps, mut half) = ("knn-into".to_string(), "uniform".to_string(), 100_000usize, 2048usize, 1usize, 1usize, 16.0f64);
    let mut i = 1;
    while i + 1 < args.len() {
        match args[i].as_str() {
            "--mode" => mode = args[i+1].clone(), "--dist" => dist = args[i+1].clone(),
            "--n" => n = args[i+1].parse().unwrap(), "--queries" => qc = args[i+1].parse().unwrap(),
            "--k" => k = args[i+1].parse().unwrap(), "--reps" => reps = args[i+1].parse().unwrap(),
            "--half" => half = args[i+1].parse().unwrap(), _ => {}
        }
        i += 2;
    }
    if reps == 0 { reps = 1; }
    let boxes = make_boxes(n, &dist);
    let label = if cfg!(feature = "chk") { "rust-chk" } else { "rust" };
    let mut samples = Vec::with_capacity(reps);
    let (mut checksum, mut sink) = (FNV0, 0u64);
    if mode == "build" {
        let w = RTree::build(&boxes, n);
        checksum = hash_i32_slice(checksum, &w.indices[..n]);
        for _ in 0..reps {
            let t0 = Instant::now();
            let t = RTree::build(&boxes, n);
            samples.push(t0.elapsed().as_nanos() as u64);
            sink = fnv_mix(sink, t.indices[n / 2] as u32 as u64);
        }
        samples.sort();
        println!("{{\"lang\":\"{label}\",\"mode\":\"build\",\"dist\":\"{dist}\",\"n\":{n},\"reps\":{reps},\"median_ns\":{},\"p95_ns\":{},\"p99_ns\":{},\"checksum\":{checksum},\"sink\":{sink}}}",
                 samples[reps/2], samples[((reps-1)*95)/100], samples[((reps-1)*99)/100]);
        return;
    }
    let mut t = RTree::build(&boxes, n);
    let pts = make_queries(&boxes, n, qc);
    let mut out = vec![0i32; if mode == "search-into" { n } else { k }];
    if mode == "search-into" {
        for q in 0..qc { let c = t.search_into(pts[q*2]-half, pts[q*2+1]-half, pts[q*2]+half, pts[q*2+1]+half, &mut out); checksum = hash_i32_sorted(checksum, &mut out[..c]); }
        for _ in 0..reps {
            let (mut h, t0) = (FNV0, Instant::now());
            for q in 0..qc { h = fnv_mix(h, t.search_into(pts[q*2]-half, pts[q*2+1]-half, pts[q*2]+half, pts[q*2+1]+half, &mut out) as u64); }
            samples.push(t0.elapsed().as_nanos() as u64); sink = h;
        }
    } else {
        for q in 0..qc { let c = t.knn(pts[q*2], pts[q*2+1], k, &mut out); checksum = hash_i32_slice(checksum, &out[..c]); }
        for _ in 0..reps {
            let (mut h, t0) = (FNV0, Instant::now());
            for q in 0..qc { let c = t.knn(pts[q*2], pts[q*2+1], k, &mut out); h = fnv_mix(h, c as u64); if c > 0 { h = fnv_mix(h, out[0] as u32 as u64); } }
            samples.push(t0.elapsed().as_nanos() as u64); sink = h;
        }
    }
    samples.sort();
    println!("{{\"lang\":\"{label}\",\"mode\":\"{mode}\",\"dist\":\"{dist}\",\"n\":{n},\"k\":{k},\"queries\":{qc},\"reps\":{reps},\"median_ns\":{},\"p95_ns\":{},\"p99_ns\":{},\"checksum\":{checksum},\"sink\":{sink}}}",
             samples[reps/2], samples[((reps-1)*95)/100], samples[((reps-1)*99)/100]);
}
