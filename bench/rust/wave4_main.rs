use std::env;
use std::hint::black_box;
use std::time::Instant;

const SEED: u32 = 0x71c9_208d;
const FNV0: u64 = 0xcbf29ce484222325;
#[inline] fn fnv_mix(h: u64, v: u64) -> u64 { (h ^ v).wrapping_mul(0x100000001b3) }

struct Prng { s0: u32, s1: u32, s2: u32, s3: u32 }
impl Prng {
    fn sm(st: &mut u32) -> u32 {
        *st = st.wrapping_add(0x9e37_79b9);
        let mut z = *st;
        z = (z ^ (z >> 16)).wrapping_mul(0x85eb_ca6b);
        z = (z ^ (z >> 13)).wrapping_mul(0xc2b2_ae35);
        z ^ (z >> 16)
    }
    fn new(seed: u32) -> Self {
        let mut st = seed;
        let mut r = Self { s0: Self::sm(&mut st), s1: Self::sm(&mut st), s2: Self::sm(&mut st), s3: Self::sm(&mut st) };
        if (r.s0 | r.s1 | r.s2 | r.s3) == 0 { r.s0 = 1; }
        r
    }
    #[inline] fn u32(&mut self) -> u32 {
        let res = self.s1.wrapping_mul(5).rotate_left(7).wrapping_mul(9);
        let t = self.s1 << 9;
        self.s2 ^= self.s0; self.s3 ^= self.s1; self.s1 ^= self.s2; self.s0 ^= self.s3;
        self.s2 ^= t; self.s3 = self.s3.rotate_left(11);
        res
    }
    #[inline] fn float(&mut self) -> f64 { self.u32() as f64 * 2.3283064365386963e-10 }
    #[inline] fn int(&mut self, bound: u32) -> u32 {
        let span = 0x1_0000_0000u64; let lim = span - (span % bound as u64);
        loop { let v = self.u32() as u64; if v < lim { return (v % bound as u64) as u32; } }
    }
}

struct RadixHeap { heads: [i32; 33], bucket_min: [u32; 33], values: Vec<i32>, keys: Vec<u32>, next: Vec<i32>, used: usize, free_head: i32, count: usize, min_key: u32, mask: u64 }
impl RadixHeap {
    #[inline] fn bucket(k: u32, m: u32) -> usize { (32 - (k ^ m).leading_zeros()) as usize }
    fn new(cap: usize) -> Self {
        let c = cap.max(16);
        Self { heads: [-1; 33], bucket_min: [u32::MAX; 33], values: vec![0; c], keys: vec![0; c], next: vec![-1; c], used: 0, free_head: -1, count: 0, min_key: 0, mask: 0 }
    }
    fn clear(&mut self) { self.heads = [-1; 33]; self.bucket_min = [u32::MAX; 33]; self.used = 0; self.free_head = -1; self.count = 0; self.min_key = 0; self.mask = 0; }
    #[cold] #[inline(never)] fn grow(&mut self) {
        let add = self.values.len().max(16);
        self.values.resize(self.values.len() + add, 0);
        self.keys.resize(self.keys.len() + add, 0);
        self.next.resize(self.next.len() + add, -1);
    }
    #[inline(always)] fn push(&mut self, val: i32, key: u32) {
        let node = if self.free_head != -1 { let n = self.free_head as usize; self.free_head = self.next[n]; n }
        else {
            if self.used >= self.values.len() { self.grow(); }
            let n = self.used; self.used += 1; n
        };
        let cap = self.values.len().min(self.keys.len()).min(self.next.len());
        if node >= cap { return; }
        self.values[node] = val; self.keys[node] = key;
        let b = Self::bucket(key, self.min_key);
        self.next[node] = self.heads[b]; self.heads[b] = node as i32;
        if key < self.bucket_min[b] { self.bucket_min[b] = key; }
        self.mask |= 1u64 << b; self.count += 1;
    }
    #[inline(never)] fn pull(&mut self) {
        let b = self.mask.trailing_zeros() as usize;
        let head = self.heads[b]; let mn = self.bucket_min[b];
        self.heads[b] = -1; self.bucket_min[b] = u32::MAX; self.mask &= !(1u64 << b);
        self.min_key = mn;
        let cap = self.keys.len().min(self.next.len());
        let (keys, next) = (&self.keys[..cap], &mut self.next[..cap]);
        let mut s = head;
        while s != -1 {
            let i = s as usize; let nxt = next[i]; let ck = keys[i]; let dst = Self::bucket(ck, mn);
            next[i] = self.heads[dst]; self.heads[dst] = s;
            if ck < self.bucket_min[dst] { self.bucket_min[dst] = ck; }
            self.mask |= 1u64 << dst; s = nxt;
        }
    }
    #[inline(always)] fn pop(&mut self) -> i32 {
        if self.count == 0 { return -1; }
        if self.heads[0] == -1 { self.pull(); }
        let node = self.heads[0]; let i = node as usize; let nxt = self.next[i];
        self.heads[0] = nxt; if nxt == -1 { self.bucket_min[0] = u32::MAX; self.mask &= !1u64; }
        let v = self.values[i]; self.next[i] = self.free_head; self.free_head = node; self.count -= 1; v
    }
}

#[inline] fn f64_hi(v: f64) -> u32 {
    let b = v.to_bits();
    let m = if (b >> 63) != 0 { !0u64 } else { 0x8000_0000_0000_0000u64 };
    ((b ^ m) >> 32) as u32
}
fn radix_sort_f64_perm(vals: &[f64]) -> Vec<i32> {
    let n = vals.len();
    let mut k = vec![0u32; n];
    let mut c = vec![0u32; 5120];
    for i in 0..n {
        let h = f64_hi(vals[i]); k[i] = h;
        c[(h & 2047) as usize] += 1;
        c[2048 + ((h >> 11) & 2047) as usize] += 1;
        c[4096 + (h >> 22) as usize] += 1;
    }
    let (mut s0, mut s1, mut s2) = (0u32, 0u32, 0u32);
    for i in 0..2048 {
        let t0 = c[i]; c[i] = s0; s0 += t0;
        let t1 = c[2048 + i]; c[2048 + i] = s1; s1 += t1;
        if i < 1024 { let t2 = c[4096 + i]; c[4096 + i] = s2; s2 += t2; }
    }
    let (mut a, mut b) = (vec![0i32; n], vec![0i32; n]);
    for i in 0..n { let bi = (k[i] & 2047) as usize; a[c[bi] as usize] = i as i32; c[bi] += 1; }
    for i in 0..n { let id = a[i]; let bi = 2048 + ((k[id as usize] >> 11) & 2047) as usize; b[c[bi] as usize] = id; c[bi] += 1; }
    for i in 0..n { let id = b[i]; let bi = 4096 + (k[id as usize] >> 22) as usize; a[c[bi] as usize] = id; c[bi] += 1; }
    let mut i = 0;
    while i < n {
        let rh = k[a[i] as usize]; let mut j = i + 1;
        while j < n && k[a[j] as usize] == rh { j += 1; }
        for p in (i + 1)..j {
            let id = a[p]; let kv = vals[id as usize]; let mut q = p;
            while q > i && vals[a[q - 1] as usize] > kv { a[q] = a[q - 1]; q -= 1; }
            a[q] = id;
        }
        i = j;
    }
    a
}

/* ==================== 1. Felzenszwalb-Huttenlocher 2D Squared EDT ==================== */
fn edt_2d_sq(blk: &[u8], w: usize, h: usize) -> Vec<f64> {
    let count = w * h;
    let mut ds = vec![0.0f64; count];
    let inf = ((w as f64) * (w as f64) + (h as f64) * (h as f64)) * 4.0;
    let mut d = vec![inf; w];
    let mut vv = vec![0i32; w];
    let mut zv = vec![0.0f64; w + 1];
    let mut fv = vec![0.0f64; w];
    for y in 0..h {
        let ro = y * w;
        for x in 0..w {
            if blk[ro + x] != 0 { d[x] = 0.0; ds[ro + x] = 0.0; }
            else { let nxt = d[x] + 1.0; d[x] = nxt; ds[ro + x] = nxt; }
        }
    }
    d.fill(inf);
    for ry in (0..h).rev() {
        let ro = ry * w;
        for x in 0..w {
            if blk[ro + x] != 0 { d[x] = 0.0; }
            else {
                let nxt = d[x] + 1.0; d[x] = nxt;
                let best = ds[ro + x].min(nxt);
                ds[ro + x] = if best >= inf { inf } else { best * best };
            }
        }
    }
    for y in 0..h {
        let ro = y * w;
        fv.copy_from_slice(&ds[ro..ro + w]);
        let mut k: isize = -1;
        for q in 0..w {
            let fq = fv[q];
            if fq >= inf { continue; }
            if k < 0 { k = 0; vv[0] = q as i32; zv[0] = f64::NEG_INFINITY; zv[1] = f64::INFINITY; continue; }
            let qf = q as f64; let qf2 = qf * qf;
            let mut vk = vv[k as usize] as usize; let mut vkf = vk as f64;
            let mut s = ((fq - fv[vk]) + (qf2 - vkf * vkf)) / (2.0 * (qf - vkf));
            while k >= 0 && s <= zv[k as usize] {
                k -= 1;
                if k >= 0 {
                    vk = vv[k as usize] as usize; vkf = vk as f64;
                    s = ((fq - fv[vk]) + (qf2 - vkf * vkf)) / (2.0 * (qf - vkf));
                } else { s = f64::NEG_INFINITY; }
            }
            k += 1; let ku = k as usize;
            vv[ku] = q as i32; zv[ku] = s; zv[ku + 1] = f64::INFINITY;
        }
        if k < 0 { for x in 0..w { ds[ro + x] = f64::INFINITY; } continue; }
        let mut j = 0usize;
        for q in 0..w {
            let qf = q as f64;
            while zv[j + 1] < qf { j += 1; }
            let vk = vv[j] as usize;
            let diff = qf - vk as f64;
            ds[ro + q] = diff * diff + fv[vk];
        }
    }
    ds
}

/* ==================== 2. JPS+ ==================== */
const JPS_CARD: u32 = 2378;
const JPS_DDIFF: u32 = 985;
const JE: usize = 0; const JW: usize = 1; const JS: usize = 2; const JN: usize = 3;
const JSE: usize = 4; const JSW: usize = 5; const JNE: usize = 6; const JNW: usize = 7;
#[inline] fn jps_octile(dx: i64, dy: i64) -> u32 {
    let (ax, ay) = (dx.unsigned_abs(), dy.unsigned_abs());
    if ax < ay { (ax * JPS_DDIFF as u64 + ay * JPS_CARD as u64) as u32 }
    else { (ay * JPS_DDIFF as u64 + ax * JPS_CARD as u64) as u32 }
}
#[inline] fn jps_pass(blk: &[u8], w: i64, h: i64, x: i64, y: i64) -> bool {
    x >= 0 && x < w && y >= 0 && y < h && blk[(y * w + x) as usize] == 0
}
fn bake_jps_table(w: usize, h: usize, blk: &[u8]) -> Vec<i16> {
    let sz = w * h;
    let mut jm = vec![0u8; sz];
    let mut tbl = vec![0i16; sz * 8];
    let (wi, hi) = (w as i64, h as i64);
    for y in 0..hi { for x in 0..wi {
        if !jps_pass(blk, wi, hi, x, y) { continue; }
        let mut m = 0u8;
        let (up, dn, lf, rt) = (jps_pass(blk,wi,hi,x,y-1), jps_pass(blk,wi,hi,x,y+1), jps_pass(blk,wi,hi,x-1,y), jps_pass(blk,wi,hi,x+1,y));
        if lf && ((!jps_pass(blk,wi,hi,x-1,y-1) && up) || (!jps_pass(blk,wi,hi,x-1,y+1) && dn)) { m |= 1; }
        if rt && ((!jps_pass(blk,wi,hi,x+1,y-1) && up) || (!jps_pass(blk,wi,hi,x+1,y+1) && dn)) { m |= 2; }
        if up && ((!jps_pass(blk,wi,hi,x-1,y-1) && lf) || (!jps_pass(blk,wi,hi,x+1,y-1) && rt)) { m |= 4; }
        if dn && ((!jps_pass(blk,wi,hi,x-1,y+1) && lf) || (!jps_pass(blk,wi,hi,x+1,y+1) && rt)) { m |= 8; }
        jm[(y * wi + x) as usize] = m;
    }}
    for y in 0..h {
        let row = y * w;
        let (mut ce, mut se) = (-1i16, false);
        for x in (0..w).rev() {
            let idx = row + x;
            if blk[idx] != 0 { ce = -1; se = false; tbl[(idx<<3)+JE] = 0; }
            else { tbl[(idx<<3)+JE] = if se { ce + 1 } else { -(ce + 1) }; if (jm[idx]&1)!=0 { ce=0; se=true; } else { ce+=1; } }
        }
        let (mut cw, mut sw) = (-1i16, false);
        for x in 0..w {
            let idx = row + x;
            if blk[idx] != 0 { cw = -1; sw = false; tbl[(idx<<3)+JW] = 0; }
            else { tbl[(idx<<3)+JW] = if sw { cw + 1 } else { -(cw + 1) }; if (jm[idx]&2)!=0 { cw=0; sw=true; } else { cw+=1; } }
        }
    }
    for x in 0..w {
        let (mut cs, mut ss) = (-1i16, false);
        for y in (0..h).rev() {
            let idx = y * w + x;
            if blk[idx] != 0 { cs = -1; ss = false; tbl[(idx<<3)+JS] = 0; }
            else { tbl[(idx<<3)+JS] = if ss { cs + 1 } else { -(cs + 1) }; if (jm[idx]&4)!=0 { cs=0; ss=true; } else { cs+=1; } }
        }
        let (mut cn, mut sn) = (-1i16, false);
        for y in 0..h {
            let idx = y * w + x;
            if blk[idx] != 0 { cn = -1; sn = false; tbl[(idx<<3)+JN] = 0; }
            else { tbl[(idx<<3)+JN] = if sn { cn + 1 } else { -(cn + 1) }; if (jm[idx]&8)!=0 { cn=0; sn=true; } else { cn+=1; } }
        }
    }
    let d_dirs = [JSE, JSW, JNE, JNW]; let d_dx = [1i64,-1,1,-1]; let d_dy = [1i64,1,-1,-1];
    let d_h = [JE, JW, JE, JW]; let d_v = [JS, JS, JN, JN];
    for s in 0..4 {
        for ys in 0..h {
            let y = if d_dy[s] > 0 { (h - 1 - ys) as i64 } else { ys as i64 };
            for xs in 0..w {
                let x = if d_dx[s] > 0 { (w - 1 - xs) as i64 } else { xs as i64 };
                let (nx, ny) = (x + d_dx[s], y + d_dy[s]);
                let val = if jps_pass(blk,wi,hi,x,y) && jps_pass(blk,wi,hi,nx,ny) && jps_pass(blk,wi,hi,nx,y) && jps_pass(blk,wi,hi,x,ny) {
                    let nb = ((ny * wi + nx) as usize) << 3;
                    if tbl[nb + d_h[s]] > 0 || tbl[nb + d_v[s]] > 0 { 1 }
                    else { let nd = tbl[nb + d_dirs[s]]; if nd > 0 { nd + 1 } else { nd - 1 } }
                } else { 0 };
                tbl[(((y * wi + x) as usize) << 3) + d_dirs[s]] = val;
            }
        }
    }
    tbl
}

#[inline(always)]
fn jps_relax(
    shift: u32, gen: u32, n: usize,
    cg_s: &[u32], og_s: &mut [u32], g_s: &mut [u32], par_s: &mut [i32], rh: &mut RadixHeap,
    ui: i32, cx: i64, cy: i64, cg: u32, gx: i64, gy: i64, jx: i64, jy: i64,
) {
    let ji = ((jy as usize) << shift) | (jx as usize);
    if ji >= n || cg_s[ji] == gen { return; }
    let ng = cg + jps_octile(jx - cx, jy - cy);
    if og_s[ji] == gen && ng >= g_s[ji] { return; }
    og_s[ji] = gen; g_s[ji] = ng; par_s[ji] = ui;
    rh.push(ji as i32, ng + jps_octile(gx - jx, gy - jy));
}

#[inline(always)]
fn jps_card(
    dir: usize, shift: u32, gen: u32, n: usize,
    tbl: &[i16], cg_s: &[u32], og_s: &mut [u32], g_s: &mut [u32], par_s: &mut [i32], rh: &mut RadixHeap,
    ui: i32, cx: i64, cy: i64, cg: u32, cb: usize, gx: i64, gy: i64,
) {
    let jd = tbl[cb + dir];
    let dx: i64 = if dir == JE { 1 } else if dir == JW { -1 } else { 0 };
    let dy: i64 = if dir == JS { 1 } else if dir == JN { -1 } else { 0 };
    let gs = if dx != 0 { if cy == gy { (gx - cx) * dx } else { 0 } } else { if cx == gx { (gy - cy) * dy } else { 0 } };
    if gs > 0 && gs <= (jd as i64).abs() { jps_relax(shift, gen, n, cg_s, og_s, g_s, par_s, rh, ui, cx, cy, cg, gx, gy, gx, gy); return; }
    if jd > 0 { jps_relax(shift, gen, n, cg_s, og_s, g_s, par_s, rh, ui, cx, cy, cg, gx, gy, cx + dx * jd as i64, cy + dy * jd as i64); }
}

#[inline(always)]
fn jps_diag(
    dir: usize, shift: u32, gen: u32, n: usize,
    tbl: &[i16], cg_s: &[u32], og_s: &mut [u32], g_s: &mut [u32], par_s: &mut [i32], rh: &mut RadixHeap,
    ui: i32, cx: i64, cy: i64, cg: u32, cb: usize, gx: i64, gy: i64,
) {
    let jd = tbl[cb + dir]; if jd == 0 { return; }
    let dx: i64 = if dir == JSE || dir == JNE { 1 } else { -1 };
    let dy: i64 = if dir == JSE || dir == JSW { 1 } else { -1 };
    let (dfx, dfy) = ((gx - cx) * dx, (gy - cy) * dy);
    if dfx > 0 && dfy > 0 {
        let md = dfx.min(dfy);
        if md <= (jd as i64).abs() { jps_relax(shift, gen, n, cg_s, og_s, g_s, par_s, rh, ui, cx, cy, cg, gx, gy, cx + dx * md, cy + dy * md); return; }
    }
    if jd > 0 { jps_relax(shift, gen, n, cg_s, og_s, g_s, par_s, rh, ui, cx, cy, cg, gx, gy, cx + dx * jd as i64, cy + dy * jd as i64); }
}

struct JpsCtx { w: usize, h: usize, mask: usize, shift: u32, blk: Vec<u8>, tbl: Vec<i16>, g: Vec<u32>, og: Vec<u32>, cg: Vec<u32>, par: Vec<i32>, rh: RadixHeap, gen: u32, last_cost: i64 }
impl JpsCtx {
    fn new(w: usize, h: usize, blk: Vec<u8>) -> Self {
        let tbl = bake_jps_table(w, h, &blk); let n = w * h;
        Self { w, h, mask: w - 1, shift: w.trailing_zeros(), blk, tbl, g: vec![0; n], og: vec![0; n], cg: vec![0; n], par: vec![-1; n], rh: RadixHeap::new(512), gen: 0, last_cost: -1 }
    }
    #[inline] fn ddir(dx: i64, dy: i64) -> usize { if dx > 0 { if dy > 0 { JSE } else { JNE } } else { if dy > 0 { JSW } else { JNW } } }
    fn find(&mut self, sx: i64, sy: i64, gx: i64, gy: i64, out: &mut [i32]) -> i64 {
        self.last_cost = -1;
        let n = self.w * self.h;
        assert!(self.blk.len() >= n && self.tbl.len() >= n * 8 && self.g.len() >= n && self.og.len() >= n && self.cg.len() >= n && self.par.len() >= n);
        if self.gen == u32::MAX - 1 { self.og.fill(0); self.cg.fill(0); self.gen = 1; } else { self.gen += 1; }
        let gen = self.gen; let mask = self.mask; let shift = self.shift;
        self.rh.clear();
        let blk = &self.blk[..n]; let tbl = &self.tbl[..n * 8];
        let g_s = &mut self.g[..n]; let og_s = &mut self.og[..n]; let cg_s = &mut self.cg[..n]; let par_s = &mut self.par[..n];
        let rh = &mut self.rh;
        let (si, gi) = (((sy as usize) << shift) | sx as usize, ((gy as usize) << shift) | gx as usize);
        let (wi_g, hi_g) = (self.w as i64, self.h as i64);
        og_s[si] = gen; g_s[si] = 0; par_s[si] = -1;
        rh.push(si as i32, jps_octile(gx - sx, gy - sy));
        let mut found = false;
        while rh.count > 0 {
            let ui = rh.pop(); let u = ui as usize;
            if u >= n || cg_s[u] == gen { continue; }
            cg_s[u] = gen;
            if u == gi { found = true; break; }
            let (cx, cy) = ((u & mask) as i64, (u >> shift) as i64);
            let (cgu, cb, pi) = (g_s[u], u << 3, par_s[u]);
            if pi < 0 {
                jps_card(JE,shift,gen,n,tbl,cg_s,og_s,g_s,par_s,rh,ui,cx,cy,cgu,cb,gx,gy);
                jps_card(JW,shift,gen,n,tbl,cg_s,og_s,g_s,par_s,rh,ui,cx,cy,cgu,cb,gx,gy);
                jps_card(JS,shift,gen,n,tbl,cg_s,og_s,g_s,par_s,rh,ui,cx,cy,cgu,cb,gx,gy);
                jps_card(JN,shift,gen,n,tbl,cg_s,og_s,g_s,par_s,rh,ui,cx,cy,cgu,cb,gx,gy);
                jps_diag(JSE,shift,gen,n,tbl,cg_s,og_s,g_s,par_s,rh,ui,cx,cy,cgu,cb,gx,gy);
                jps_diag(JSW,shift,gen,n,tbl,cg_s,og_s,g_s,par_s,rh,ui,cx,cy,cgu,cb,gx,gy);
                jps_diag(JNE,shift,gen,n,tbl,cg_s,og_s,g_s,par_s,rh,ui,cx,cy,cgu,cb,gx,gy);
                jps_diag(JNW,shift,gen,n,tbl,cg_s,og_s,g_s,par_s,rh,ui,cx,cy,cgu,cb,gx,gy);
                continue;
            }
            let pu = pi as usize;
            let (dx, dy) = ((cx - (pu & mask) as i64).signum(), (cy - (pu >> shift) as i64).signum());
            if dx != 0 && dy != 0 {
                jps_card(if dx>0{JE}else{JW},shift,gen,n,tbl,cg_s,og_s,g_s,par_s,rh,ui,cx,cy,cgu,cb,gx,gy);
                jps_card(if dy>0{JS}else{JN},shift,gen,n,tbl,cg_s,og_s,g_s,par_s,rh,ui,cx,cy,cgu,cb,gx,gy);
                jps_diag(Self::ddir(dx,dy),shift,gen,n,tbl,cg_s,og_s,g_s,par_s,rh,ui,cx,cy,cgu,cb,gx,gy);
            } else if dx != 0 {
                let ah = jps_pass(blk,wi_g,hi_g,cx+dx,cy);
                if ah { jps_card(if dx>0{JE}else{JW},shift,gen,n,tbl,cg_s,og_s,g_s,par_s,rh,ui,cx,cy,cgu,cb,gx,gy); }
                if !jps_pass(blk,wi_g,hi_g,cx-dx,cy-1) && jps_pass(blk,wi_g,hi_g,cx,cy-1) {
                    jps_card(JN,shift,gen,n,tbl,cg_s,og_s,g_s,par_s,rh,ui,cx,cy,cgu,cb,gx,gy);
                    if ah { jps_diag(Self::ddir(dx,-1),shift,gen,n,tbl,cg_s,og_s,g_s,par_s,rh,ui,cx,cy,cgu,cb,gx,gy); }
                }
                if !jps_pass(blk,wi_g,hi_g,cx-dx,cy+1) && jps_pass(blk,wi_g,hi_g,cx,cy+1) {
                    jps_card(JS,shift,gen,n,tbl,cg_s,og_s,g_s,par_s,rh,ui,cx,cy,cgu,cb,gx,gy);
                    if ah { jps_diag(Self::ddir(dx,1),shift,gen,n,tbl,cg_s,og_s,g_s,par_s,rh,ui,cx,cy,cgu,cb,gx,gy); }
                }
            } else {
                let ah = jps_pass(blk,wi_g,hi_g,cx,cy+dy);
                if ah { jps_card(if dy>0{JS}else{JN},shift,gen,n,tbl,cg_s,og_s,g_s,par_s,rh,ui,cx,cy,cgu,cb,gx,gy); }
                if !jps_pass(blk,wi_g,hi_g,cx-1,cy-dy) && jps_pass(blk,wi_g,hi_g,cx-1,cy) {
                    jps_card(JW,shift,gen,n,tbl,cg_s,og_s,g_s,par_s,rh,ui,cx,cy,cgu,cb,gx,gy);
                    if ah { jps_diag(Self::ddir(-1,dy),shift,gen,n,tbl,cg_s,og_s,g_s,par_s,rh,ui,cx,cy,cgu,cb,gx,gy); }
                }
                if !jps_pass(blk,wi_g,hi_g,cx+1,cy-dy) && jps_pass(blk,wi_g,hi_g,cx+1,cy) {
                    jps_card(JE,shift,gen,n,tbl,cg_s,og_s,g_s,par_s,rh,ui,cx,cy,cgu,cb,gx,gy);
                    if ah { jps_diag(Self::ddir(1,dy),shift,gen,n,tbl,cg_s,og_s,g_s,par_s,rh,ui,cx,cy,cgu,cb,gx,gy); }
                }
            }
        }
        if !found { return -1; }
        self.last_cost = g_s[gi] as i64;
        let mut cnt = 0usize; let mut cur = gi as i32;
        while cur >= 0 { cnt += 1; cur = par_s[cur as usize]; }
        let mut wi = cnt * 2; cur = gi as i32;
        while cur >= 0 { wi -= 2; let u = cur as usize; out[wi] = (u & mask) as i32; out[wi+1] = (u >> shift) as i32; cur = par_s[u]; }
        cnt as i64
    }
}

/* ==================== 3. SWAR 4-Way Goal Bounding Bake ==================== */
const GB_EMIN: i16 = 32767;
const GB_EMAX: i16 = -32768;
#[inline] fn swar_seed(np: usize, la: u32, bit: u32, seen: &mut [u32], cur: &mut [u32], own: &mut [u32], front: &mut [i32], fl: &mut usize) {
    if (seen[np] & la) != 0 { return; }
    if cur[np] == 0 { front[*fl] = np as i32; *fl += 1; }
    seen[np] |= la; cur[np] |= bit; own[np] |= bit;
}
#[inline] fn swar_push(np: usize, w: u32, seen: &[u32], nxt: &mut [u32], nf: &mut [i32], nl: &mut usize) {
    let fr = w & !seen[np]; if fr == 0 { return; }
    let prev = nxt[np]; if prev == 0 { nf[*nl] = np as i32; *nl += 1; }
    nxt[np] = prev | fr;
}
fn bake_grid4_swar(w: usize, h: usize, blk: &[u8]) -> Vec<i16> {
    let (total, stride) = (w * h, w + 2); let ps = stride * (h + 2);
    let mut bs = vec![u32::MAX; ps];
    for y in 0..h { for x in 0..w { if blk[y*w+x] == 0 { bs[(y+1)*stride+(x+1)] = 0; } } }
    let (mut so, mut sp) = (Vec::with_capacity(total), Vec::with_capacity(total));
    for ty in (0..h).step_by(4) { for tx in (0..w).step_by(4) {
        for par in 0..2 { for y in ty..(ty+4).min(h) { for x in tx..(tx+4).min(w) {
            if ((x + y) & 1) == par && blk[y*w+x] == 0 { so.push((y*w+x) as i32); sp.push(((y+1)*stride+(x+1)) as i32); }
        }}}
    }}
    let (mut seen, mut cur, mut nxt, mut own) = (vec![0u32; ps], vec![0u32; ps], vec![0u32; ps], vec![0u32; ps]);
    let (mut fa, mut fb) = (vec![0i32; ps], vec![0i32; ps]);
    let mut bounds = vec![0i16; total * 16];
    for c in bounds.chunks_exact_mut(4) { c[0]=GB_EMIN; c[1]=GB_EMAX; c[2]=GB_EMIN; c[3]=GB_EMAX; }
    let sc = so.len();
    for bstart in (0..sc).step_by(8) {
        let bl = (sc - bstart).min(8);
        seen.copy_from_slice(&bs); own.fill(0);
        let (mut mnx, mut mxx, mut mny, mut mxy) = ([GB_EMIN; 32], [GB_EMAX; 32], [GB_EMIN; 32], [GB_EMAX; 32]);
        let mut fl = 0usize;
        for j in 0..bl {
            let s = sp[bstart + j] as usize;
            let sh = (j << 2) as u32; let la = 0xfu32 << sh;
            seen[s] |= la;
            swar_seed(s+1, la, 1<<sh, &mut seen, &mut cur, &mut own, &mut fa, &mut fl);
            swar_seed(s+stride, la, 2<<sh, &mut seen, &mut cur, &mut own, &mut fa, &mut fl);
            swar_seed(s-1, la, 4<<sh, &mut seen, &mut cur, &mut own, &mut fa, &mut fl);
            swar_seed(s-stride, la, 8<<sh, &mut seen, &mut cur, &mut own, &mut fa, &mut fl);
        }
        let mut use_a = true;
        while fl > 0 {
            let mut nl = 0usize;
            let (cf, nf) = if use_a { (&fa[..fl], &mut fb[..]) } else { (&fb[..fl], &mut fa[..]) };
            for &pi in cf {
                let p = pi as usize; let wv = cur[p]; cur[p] = 0;
                swar_push(p+1, wv, &seen, &mut nxt, nf, &mut nl);
                swar_push(p+stride, wv, &seen, &mut nxt, nf, &mut nl);
                swar_push(p-1, wv, &seen, &mut nxt, nf, &mut nl);
                swar_push(p-stride, wv, &seen, &mut nxt, nf, &mut nl);
            }
            for &pi in &nf[..nl] {
                let p = pi as usize; let fr = nxt[p]; nxt[p] = 0;
                let m1 = fr | ((fr & 0x7777_7777) << 1);
                let m2 = m1 | ((m1 & 0x3333_3333) << 2);
                let win = m2 & !((m2 & 0x7777_7777) << 1);
                seen[p] |= ((m2 & 0x8888_8888) >> 3).wrapping_mul(15);
                cur[p] = win; own[p] |= win;
            }
            use_a = !use_a; fl = nl;
        }
        for y in 0..h {
            let rp = (y + 1) * stride + 1; let mut rm = 0u32;
            for x in 0..w {
                let mut fr = own[rp + x] & !rm; if fr == 0 { continue; }
                rm |= fr; let xv = x as i16;
                while fr != 0 { let b = fr.trailing_zeros() as usize; if xv < mnx[b] { mnx[b] = xv; } fr &= fr - 1; }
            }
            if rm != 0 {
                let yv = y as i16; let mut ry = rm;
                while ry != 0 { let b = ry.trailing_zeros() as usize; if yv < mny[b] { mny[b] = yv; } mxy[b] = yv; ry &= ry - 1; }
                for rx in (0..w).rev() {
                    if rm == 0 { break; }
                    let mut hit = own[rp + rx] & rm; if hit == 0 { continue; }
                    rm ^= hit; let xv = rx as i16;
                    while hit != 0 { let b = hit.trailing_zeros() as usize; if xv > mxx[b] { mxx[b] = xv; } hit &= hit - 1; }
                }
            }
        }
        for j in 0..bl {
            let base = (so[bstart + j] as usize) * 4; let sh = j * 4;
            for d in 0..4 {
                let sl = (base + d) << 2; let b = sh + d;
                bounds[sl]=mnx[b]; bounds[sl+1]=mxx[b]; bounds[sl+2]=mny[b]; bounds[sl+3]=mxy[b];
            }
        }
    }
    bounds
}

/* ==================== 4. Multi-Level Louvain ==================== */
struct UCsr { n: usize, off: Vec<u32>, nbr: Vec<u32>, wts: Vec<f64>, loops: Vec<f64> }
fn build_ucsr(n: usize, src: &[u32], dst: &[u32], w: &[f64]) -> UCsr {
    let mut deg = vec![0u32; n]; let mut loops = vec![0.0f64; n];
    for e in 0..src.len() {
        let (u, v) = (src[e] as usize, dst[e] as usize);
        if u == v { loops[u] += w[e]; } else { deg[u] += 1; deg[v] += 1; }
    }
    let mut off = vec![0u32; n + 1]; let mut sum = 0u32;
    for i in 0..n { off[i] = sum; sum += deg[i]; }
    off[n] = sum;
    let (mut nbr, mut ow, mut cur) = (vec![0u32; sum as usize], vec![0.0f64; sum as usize], off[..n].to_vec());
    for e in 0..src.len() {
        let (u, v) = (src[e] as usize, dst[e] as usize); if u == v { continue; }
        let pu = cur[u] as usize; cur[u] += 1; nbr[pu] = v as u32; ow[pu] = w[e];
        let pv = cur[v] as usize; cur[v] += 1; nbr[pv] = u as u32; ow[pv] = w[e];
    }
    UCsr { n, off, nbr, wts: ow, loops }
}
fn louv_mod(g: &UCsr, comm: &[i32], res: f64) -> f64 {
    let (mut tw, mut iw, mut two_m) = (vec![0.0f64; g.n], vec![0.0f64; g.n], 0.0f64);
    for u in 0..g.n {
        let cu = comm[u] as usize; let l2 = g.loops[u] * 2.0; let mut deg = l2; iw[cu] += l2;
        for e in (g.off[u] as usize)..(g.off[u+1] as usize) {
            let w = g.wts[e]; deg += w; if comm[g.nbr[e] as usize] as usize == cu { iw[cu] += w; }
        }
        tw[cu] += deg; two_m += deg;
    }
    if two_m <= 0.0 { return 0.0; }
    let inv = 1.0 / two_m; let mut q = 0.0;
    for c in 0..g.n { if tw[c] > 0.0 { let sh = tw[c] * inv; q += iw[c] * inv - res * sh * sh; } }
    q
}
fn compact_comm(comm: &mut [i32]) -> usize {
    let mut rm = vec![-1i32; comm.len()]; let mut nid = 0i32;
    for c in comm.iter_mut() {
        let ci = *c as usize;
        if rm[ci] >= 0 { *c = rm[ci]; } else { rm[ci] = nid; *c = nid; nid += 1; }
    }
    nid as usize
}
fn louv_level(g: &UCsr, res: f64, comm: &mut [i32]) -> bool {
    let n = g.n;
    let (mut nw, mut tw, mut sc) = (vec![0.0f64; n], vec![0.0f64; n], vec![0.0f64; n]);
    let (mut tv, mut qv, mut iq) = (vec![0i32; n], vec![0i32; n], vec![1u8; n]);
    let mut two_m = 0.0;
    for u in 0..n {
        comm[u] = u as i32; qv[u] = u as i32;
        let mut ws = g.loops[u] * 2.0;
        for e in (g.off[u] as usize)..(g.off[u+1] as usize) { ws += g.wts[e]; }
        nw[u] = ws; tw[u] = ws; two_m += ws;
    }
    if two_m <= 0.0 { return false; }
    let r2m = res / two_m;
    let (mut qh, mut qt, mut pops, mp, mut moved) = (0usize, n, 0usize, n * 32, false);
    while qh < qt && pops < mp {
        let u = qv[qh % n] as usize; qh += 1; iq[u] = 0; pops += 1;
        let co = comm[u] as usize; let ku = nw[u]; tw[co] -= ku;
        let mut tl = 0usize;
        for e in (g.off[u] as usize)..(g.off[u+1] as usize) {
            let ci = comm[g.nbr[e] as usize]; let c = ci as usize;
            if sc[c] == 0.0 { tv[tl] = ci; tl += 1; }
            sc[c] += g.wts[e];
        }
        let fac = ku * r2m; let mut bg = sc[co] - fac * tw[co]; let mut bc = co;
        for t in 0..tl {
            let c = tv[t] as usize; let gn = sc[c] - fac * tw[c];
            if gn > bg + 1e-12 { bg = gn; bc = c; }
        }
        for t in 0..tl { sc[tv[t] as usize] = 0.0; }
        tw[bc] += ku;
        if bc != co {
            let bci = bc as i32; comm[u] = bci; moved = true;
            for e in (g.off[u] as usize)..(g.off[u+1] as usize) {
                let v = g.nbr[e] as usize;
                if comm[v] != bci && iq[v] == 0 { iq[v] = 1; qv[qt % n] = v as i32; qt += 1; }
            }
        }
    }
    moved
}
fn louv_coarse(g: &UCsr, comm: &[i32], cc: usize) -> UCsr {
    let (mut mh, mut mn, mut tv) = (vec![-1i32; cc], vec![-1i32; g.n], vec![0i32; cc]);
    for u in 0..g.n { let c = comm[u] as usize; mn[u] = mh[c]; mh[c] = u as i32; }
    let (mut loops, mut sc, mut off) = (vec![0.0f64; cc], vec![0.0f64; cc], vec![0u32; cc + 1]);
    let (mut on, mut ow) = (Vec::with_capacity(g.nbr.len().max(64)), Vec::with_capacity(g.nbr.len().max(64)));
    for c in 0..cc {
        off[c] = on.len() as u32; let mut tl = 0usize; let mut ui = mh[c];
        while ui >= 0 {
            let u = ui as usize; loops[c] += g.loops[u];
            for e in (g.off[u] as usize)..(g.off[u+1] as usize) {
                let cv = comm[g.nbr[e] as usize]; let cvu = cv as usize; let w = g.wts[e];
                if cvu == c { loops[c] += w * 0.5; }
                else { if sc[cvu] == 0.0 { tv[tl] = cv; tl += 1; } sc[cvu] += w; }
            }
            ui = mn[u];
        }
        for t in 0..tl { let cv = tv[t] as usize; on.push(cv as u32); ow.push(sc[cv]); sc[cv] = 0.0; }
    }
    off[cc] = on.len() as u32;
    UCsr { n: cc, off, nbr: on, wts: ow, loops }
}
fn run_louvain(g: &UCsr) -> (usize, f64, Vec<i32>) {
    let n = g.n; let mut oc: Vec<i32> = (0..n as i32).collect();
    let mut cur_q = louv_mod(g, &oc, 1.0);
    let mut lc0 = vec![0i32; n];
    if !louv_level(g, 1.0, &mut lc0) { return (n, cur_q, oc); }
    let c0 = compact_comm(&mut lc0); let q0 = louv_mod(g, &lc0, 1.0);
    if q0 - cur_q < 1e-6 { return (n, cur_q, oc); }
    oc = lc0; cur_q = q0; let (mut cc, mut lv) = (c0, 1usize);
    if cc > 1 && cc < n {
        let mut cg = louv_coarse(g, &oc, cc);
        while lv < 16 && cg.n > 1 {
            let mut lc = vec![0i32; cg.n];
            if !louv_level(&cg, 1.0, &mut lc) { break; }
            let cnt = compact_comm(&mut lc); let nq = louv_mod(&cg, &lc, 1.0);
            if nq - cur_q < 1e-6 { break; }
            for x in oc.iter_mut() { *x = lc[*x as usize]; }
            cur_q = nq; cc = cnt; lv += 1;
            if cnt >= cg.n || cnt <= 1 { break; }
            cg = louv_coarse(&cg, &lc, cnt);
        }
    }
    (cc, cur_q, oc)
}

/* ==================== 5. Adaptive Shewchuk Delaunay ==================== */
const S_EPS: f64 = 1.1102230246251565e-16;
const S_SPLIT: f64 = 134217729.0;
#[inline] fn two_sum(a: f64, b: f64) -> (f64, f64) { let s = a + b; let bv = s - a; (s, (a - (s - bv)) + (b - bv)) }
#[inline] fn two_diff(a: f64, b: f64) -> (f64, f64) { let s = a - b; let bv = a - s; (s, (a - (s + bv)) + (bv - b)) }
#[inline] fn two_prod(a: f64, b: f64) -> (f64, f64) {
    let p = a * b;
    let ca = S_SPLIT * a; let ah = ca - (ca - a); let al = a - ah;
    let cb = S_SPLIT * b; let bh = cb - (cb - b); let bl = b - bh;
    (p, al * bl - (((p - ah * bh) - al * bh) - ah * bl))
}
fn sum_exp(e: &[f64], f: &[f64], h: &mut [f64]) -> usize {
    let (mut ei, mut fi, mut hi) = (0usize, 0usize, 0usize);
    let (mut en, mut fn_) = (e[0], f[0]);
    let mut q = if (fn_ > en) == (fn_ > -en) { ei += 1; let v = en; en = if ei < e.len() { e[ei] } else { 0.0 }; v }
                else { fi += 1; let v = fn_; fn_ = if fi < f.len() { f[fi] } else { 0.0 }; v };
    if ei < e.len() && fi < f.len() {
        let (qn, hh) = if (fn_ > en) == (fn_ > -en) { ei += 1; let r = two_sum(en, q); en = if ei < e.len() { e[ei] } else { 0.0 }; r }
                       else { fi += 1; let r = two_sum(fn_, q); fn_ = if fi < f.len() { f[fi] } else { 0.0 }; r };
        q = qn; if hh != 0.0 { h[hi] = hh; hi += 1; }
        while ei < e.len() && fi < f.len() {
            let (qn, hh) = if (fn_ > en) == (fn_ > -en) { ei += 1; let r = two_sum(q, en); en = if ei < e.len() { e[ei] } else { 0.0 }; r }
                           else { fi += 1; let r = two_sum(q, fn_); fn_ = if fi < f.len() { f[fi] } else { 0.0 }; r };
            q = qn; if hh != 0.0 { h[hi] = hh; hi += 1; }
        }
    }
    while ei < e.len() { let (qn, hh) = two_sum(q, en); ei += 1; en = if ei < e.len() { e[ei] } else { 0.0 }; q = qn; if hh != 0.0 { h[hi] = hh; hi += 1; } }
    while fi < f.len() { let (qn, hh) = two_sum(q, fn_); fi += 1; fn_ = if fi < f.len() { f[fi] } else { 0.0 }; q = qn; if hh != 0.0 { h[hi] = hh; hi += 1; } }
    if q != 0.0 || hi == 0 { h[hi] = q; hi += 1; }
    hi
}
fn scale_exp(e: &[f64], b: f64, h: &mut [f64]) -> usize {
    let mut hi = 0usize;
    let (mut q, hh) = two_prod(e[0], b); if hh != 0.0 { h[hi] = hh; hi += 1; }
    for &ev in &e[1..] {
        let (p1, p0) = two_prod(ev, b);
        let (s, hh1) = two_sum(q, p0); if hh1 != 0.0 { h[hi] = hh1; hi += 1; }
        let (q2, hh2) = two_sum(p1, s); q = q2; if hh2 != 0.0 { h[hi] = hh2; hi += 1; }
    }
    if q != 0.0 || hi == 0 { h[hi] = q; hi += 1; }
    hi
}
fn two_two_diff(a1: f64, a0: f64, b1: f64, b0: f64) -> [f64; 4] {
    let (i, r0) = two_diff(a0, b0); let (j, y) = two_sum(a1, i); let (x, k) = two_diff(j, b1);
    let (r2, r1) = two_sum(y, k); [r0, r1, r2, x]
}
#[cold] fn orient2d_exact(ax: f64, ay: f64, bx: f64, by: f64, cx: f64, cy: f64) -> f64 {
    let (p1,p0) = two_prod(ax,by); let (q1,q0) = two_prod(ax,cy); let a = two_two_diff(p1,p0,q1,q0);
    let (p1,p0) = two_prod(bx,cy); let (q1,q0) = two_prod(bx,ay); let b = two_two_diff(p1,p0,q1,q0);
    let (p1,p0) = two_prod(cx,ay); let (q1,q0) = two_prod(cx,by); let c = two_two_diff(p1,p0,q1,q0);
    let (mut ab, mut d) = ([0.0; 8], [0.0; 12]);
    let abl = sum_exp(&a, &b, &mut ab); let dl = sum_exp(&ab[..abl], &c, &mut d); d[dl - 1]
}
#[inline] fn orient2d(ax: f64, ay: f64, bx: f64, by: f64, cx: f64, cy: f64) -> f64 {
    let (dl, dr) = ((ax - cx) * (by - cy), (ay - cy) * (bx - cx));
    let (det, ds) = (dl - dr, dl.abs() + dr.abs());
    if det.abs() >= (3.0 + 16.0 * S_EPS) * S_EPS * ds { det } else { orient2d_exact(ax, ay, bx, by, cx, cy) }
}
#[cold] fn incircle_exact(ax: f64, ay: f64, bx: f64, by: f64, cx: f64, cy: f64, dx: f64, dy: f64) -> f64 {
    let (p1,p0)=two_prod(ax,by); let (q1,q0)=two_prod(bx,ay); let ab=two_two_diff(p1,p0,q1,q0);
    let (p1,p0)=two_prod(bx,cy); let (q1,q0)=two_prod(cx,by); let bc=two_two_diff(p1,p0,q1,q0);
    let (p1,p0)=two_prod(cx,dy); let (q1,q0)=two_prod(dx,cy); let cd=two_two_diff(p1,p0,q1,q0);
    let (p1,p0)=two_prod(dx,ay); let (q1,q0)=two_prod(ax,dy); let da=two_two_diff(p1,p0,q1,q0);
    let (p1,p0)=two_prod(ax,cy); let (q1,q0)=two_prod(cx,ay); let mut ac=two_two_diff(p1,p0,q1,q0);
    let (p1,p0)=two_prod(bx,dy); let (q1,q0)=two_prod(dx,by); let mut bd=two_two_diff(p1,p0,q1,q0);
    let (mut t1, mut cda, mut dab, mut abc, mut bcd) = ([0.0;8],[0.0;12],[0.0;12],[0.0;12],[0.0;12]);
    let l1 = sum_exp(&cd, &da, &mut t1); let cdal = sum_exp(&t1[..l1], &ac, &mut cda);
    let l1 = sum_exp(&da, &ab, &mut t1); let dabl = sum_exp(&t1[..l1], &bd, &mut dab);
    for x in &mut ac { *x = -*x; } for x in &mut bd { *x = -*x; }
    let l1 = sum_exp(&ab, &bc, &mut t1); let abcl = sum_exp(&t1[..l1], &ac, &mut abc);
    let l1 = sum_exp(&bc, &cd, &mut t1); let bcdl = sum_exp(&t1[..l1], &bd, &mut bcd);
    let (mut t16, mut t32a, mut t32b) = ([0.0;16],[0.0;32],[0.0;32]);
    let (mut adet, mut bdet, mut cdet, mut ddet) = ([0.0;64],[0.0;64],[0.0;64],[0.0;64]);
    let s1 = scale_exp(&bcd[..bcdl], ax, &mut t16); let s2 = scale_exp(&t16[..s1], ax, &mut t32a);
    let s3 = scale_exp(&bcd[..bcdl], ay, &mut t16); let s4 = scale_exp(&t16[..s3], ay, &mut t32b);
    let la = sum_exp(&t32a[..s2], &t32b[..s4], &mut adet);
    let s1 = scale_exp(&cda[..cdal], -bx, &mut t16); let s2 = scale_exp(&t16[..s1], bx, &mut t32a);
    let s3 = scale_exp(&cda[..cdal], -by, &mut t16); let s4 = scale_exp(&t16[..s3], by, &mut t32b);
    let lb = sum_exp(&t32a[..s2], &t32b[..s4], &mut bdet);
    let s1 = scale_exp(&dab[..dabl], cx, &mut t16); let s2 = scale_exp(&t16[..s1], cx, &mut t32a);
    let s3 = scale_exp(&dab[..dabl], cy, &mut t16); let s4 = scale_exp(&t16[..s3], cy, &mut t32b);
    let lc = sum_exp(&t32a[..s2], &t32b[..s4], &mut cdet);
    let s1 = scale_exp(&abc[..abcl], -dx, &mut t16); let s2 = scale_exp(&t16[..s1], dx, &mut t32a);
    let s3 = scale_exp(&abc[..abcl], -dy, &mut t16); let s4 = scale_exp(&t16[..s3], dy, &mut t32b);
    let ld = sum_exp(&t32a[..s2], &t32b[..s4], &mut ddet);
    let (mut ab2, mut cd2, mut fin) = ([0.0;128],[0.0;128],[0.0;256]);
    let lab = sum_exp(&adet[..la], &bdet[..lb], &mut ab2);
    let lcd = sum_exp(&cdet[..lc], &ddet[..ld], &mut cd2);
    let fl = sum_exp(&ab2[..lab], &cd2[..lcd], &mut fin); fin[fl - 1]
}
#[inline] fn in_circle2d(ax: f64, ay: f64, bx: f64, by: f64, cx: f64, cy: f64, px: f64, py: f64) -> f64 {
    let (dx, dy, ex, ey, fx, fy) = (ax-px, ay-py, bx-px, by-py, cx-px, cy-py);
    let (ap, bp, cp) = (dx*dx+dy*dy, ex*ex+ey*ey, fx*fx+fy*fy);
    let (eycp, bpfy, excp, bpfx, exfy, eyfx) = (ey*cp, bp*fy, ex*cp, bp*fx, ex*fy, ey*fx);
    let det = dx*(eycp - bpfy) - dy*(excp - bpfx) + ap*(exfy - eyfx);
    let perm = (eycp.abs()+bpfy.abs())*dx.abs() + (excp.abs()+bpfx.abs())*dy.abs() + (exfy.abs()+eyfx.abs())*ap;
    if det.abs() >= (10.0 + 96.0 * S_EPS) * S_EPS * perm { det } else { incircle_exact(ax,ay,bx,by,cx,cy,px,py) }
}
#[inline] fn d_hash(dx: f64, dy: f64, hs: usize, hm: usize) -> usize {
    let s = dx.abs() + dy.abs(); if s == 0.0 { return 0; }
    let p = dx / s; let pa = (if dy >= 0.0 { 1.0 - p } else { 3.0 + p }) * 0.25;
    let raw = pa * hs as f64;
    if raw <= 0.0 || !raw.is_finite() { 0 } else { (raw as usize) & hm }
}
fn legalize(mut a: usize, coords: &[f64], tris: &mut [u32], he: &mut [i32], ht: &mut [u32], estk: &mut Vec<i32>) {
    estk.clear();
    loop {
        let bi = he[a];
        if bi == -1 { if let Some(v) = estk.pop() { a = v as usize; continue; } else { break; } }
        let b = bi as usize;
        let (am, bm) = (a % 3, b % 3);
        let (ap, an, bp) = (if am==0{a+2}else{a-1}, if am==2{a-2}else{a+1}, if bm==0{b+2}else{b-1});
        let (p0, pa, pb, p1) = (tris[ap] as usize, tris[a] as usize, tris[an] as usize, tris[bp] as usize);
        if in_circle2d(coords[p0*2],coords[p0*2+1],coords[pa*2],coords[pa*2+1],coords[pb*2],coords[pb*2+1],coords[p1*2],coords[p1*2+1]) > 0.0 {
            tris[b] = p0 as u32; tris[a] = p1 as u32;
            let (hbp, hap) = (he[bp], he[ap]);
            he[a] = hbp; if hbp != -1 { he[hbp as usize] = a as i32; }
            he[b] = hap; if hap != -1 { he[hap as usize] = b as i32; }
            he[ap] = bp as i32; he[bp] = ap as i32;
            if hbp == -1 { ht[p1] = a as u32; }
            if hap == -1 { ht[p0] = b as u32; }
            estk.push((if bm==2{b-2}else{b+1}) as i32);
        } else {
            if let Some(v) = estk.pop() { a = v as usize; } else { break; }
        }
    }
}
fn run_delaunay(coords: &[f64]) -> (Vec<u32>, Vec<i32>, Vec<u32>) {
    let n = coords.len() / 2;
    let (mut min_x, mut min_y, mut max_x, mut max_y) = (f64::INFINITY, f64::INFINITY, f64::NEG_INFINITY, f64::NEG_INFINITY);
    for i in 0..n {
        let (x, y) = (coords[i*2], coords[i*2+1]);
        if x < min_x { min_x = x; } if y < min_y { min_y = y; }
        if x > max_x { max_x = x; } if y > max_y { max_y = y; }
    }
    let (mx, my) = (min_x*0.5 + max_x*0.5, min_y*0.5 + max_y*0.5);
    let (mut u0, mut u1, mut u2, mut md) = (0usize, 0usize, 0usize, f64::INFINITY);
    for i in 0..n { let (dx, dy) = (coords[i*2]-mx, coords[i*2+1]-my); let d = dx*dx+dy*dy; if d < md { u0 = i; md = d; } }
    let (p0x, p0y) = (coords[u0*2], coords[u0*2+1]); md = f64::INFINITY;
    for i in 0..n { if i==u0 { continue; } let (dx, dy) = (coords[i*2]-p0x, coords[i*2+1]-p0y); let d = dx*dx+dy*dy; if d < md && d > 0.0 { u1 = i; md = d; } }
    let (mut p1x, mut p1y) = (coords[u1*2], coords[u1*2+1]);
    let (dx10, dy10) = (p1x-p0x, p1y-p0y); let bl10 = dx10*dx10 + dy10*dy10; let mut mr = f64::INFINITY;
    for i in 0..n {
        if i==u0 || i==u1 { continue; }
        let (ix, iy) = (coords[i*2], coords[i*2+1]);
        if orient2d(p0x,p0y,p1x,p1y,ix,iy) == 0.0 { continue; }
        let (ex, ey) = (ix-p0x, iy-p0y); let cl = ex*ex+ey*ey; let det = dx10*ey - dy10*ex;
        if det == 0.0 { continue; }
        let d = 0.5 / det; let (rx, ry) = ((ey*bl10 - dy10*cl)*d, (dx10*cl - ex*bl10)*d);
        let r = rx*rx + ry*ry; if r.is_finite() && r < mr { u2 = i; mr = r; }
    }
    let (mut p2x, mut p2y) = (coords[u2*2], coords[u2*2+1]);
    if orient2d(p0x,p0y,p1x,p1y,p2x,p2y) < 0.0 { std::mem::swap(&mut u1, &mut u2); std::mem::swap(&mut p1x, &mut p2x); std::mem::swap(&mut p1y, &mut p2y); }
    let (cdx, cdy, cex, cey) = (p1x-p0x, p1y-p0y, p2x-p0x, p2y-p0y);
    let (cbl, ccl, cdet) = (cdx*cdx+cdy*cdy, cex*cex+cey*cey, cdx*cey - cdy*cex);
    let (cx, cy) = (p0x + (cey*cbl - cdy*ccl)*(0.5/cdet), p0y + (cdx*ccl - cex*cbl)*(0.5/cdet));
    let mut dists = vec![0.0f64; n];
    for i in 0..n { let (dx, dy) = (coords[i*2]-cx, coords[i*2+1]-cy); dists[i] = dx*dx+dy*dy; }
    let ord = radix_sort_f64_perm(&dists);
    let tcap = (2*n - 5) * 3;
    let hs = (((n as f64).sqrt() as usize) + 1).max(4).next_power_of_two(); let hm = hs - 1;
    let (mut hp, mut hn, mut ht) = (vec![0u32; n], vec![0u32; n], vec![0u32; n]);
    let (mut hh, mut tris, mut he, mut estk) = (vec![-1i32; hs], vec![0u32; tcap], vec![-1i32; tcap], Vec::with_capacity(512));
    let mut hstart = u0;
    hn[u0]=u1 as u32; hn[u1]=u2 as u32; hn[u2]=u0 as u32;
    hp[u0]=u2 as u32; hp[u1]=u0 as u32; hp[u2]=u1 as u32;
    ht[u0]=0; ht[u1]=1; ht[u2]=2;
    hh[d_hash(p0x-cx,p0y-cy,hs,hm)]=u0 as i32; hh[d_hash(p1x-cx,p1y-cy,hs,hm)]=u1 as i32; hh[d_hash(p2x-cx,p2y-cy,hs,hm)]=u2 as i32;
    tris[0]=u0 as u32; tris[1]=u1 as u32; tris[2]=u2 as u32;
    let mut tlen = 3usize; let (mut prev_x, mut prev_y) = (f64::NAN, f64::NAN);
    for &oi in &ord {
        let i = oi as usize; if i==u0||i==u1||i==u2 { continue; }
        let (px, py) = (coords[i*2], coords[i*2+1]);
        if px == prev_x && py == prev_y { continue; }
        prev_x = px; prev_y = py;
        let key = d_hash(px-cx, py-cy, hs, hm); let mut si = -1i64;
        for j in 0..hs { let cand = hh[(key + j) & hm]; if cand != -1 && cand as u32 != hn[cand as usize] { si = cand as i64; break; } }
        let st = if si < 0 { hstart } else { si as usize };
        let e0 = hp[st] as usize; let mut e = e0; let mut q; let mut ok = true;
        loop {
            q = hn[e] as usize;
            if orient2d(px,py,coords[e*2],coords[e*2+1],coords[q*2],coords[q*2+1]) < 0.0 { break; }
            e = q; if q == e0 { ok = false; break; }
        }
        if !ok { continue; }
        let mut t = tlen; tris[t]=e as u32; tris[t+1]=i as u32; tris[t+2]=q as u32; tlen += 3;
        let hte = ht[e] as i32; he[t]=-1; he[t+1]=-1; he[t+2]=hte;
        if hte != -1 { he[hte as usize] = (t+2) as i32; }
        ht[e]=t as u32; ht[i]=(t+1) as u32;
        legalize(t+2, coords, &mut tris, &mut he, &mut ht, &mut estk);
        let (mut hzs, mut hze) = (e, q);
        loop {
            let nxt = hn[hze] as usize;
            if orient2d(px,py,coords[hze*2],coords[hze*2+1],coords[nxt*2],coords[nxt*2+1]) >= 0.0 { break; }
            t = tlen; tris[t]=hze as u32; tris[t+1]=i as u32; tris[t+2]=nxt as u32; tlen += 3;
            let (hti, htn) = (ht[i] as i32, ht[hze] as i32);
            he[t]=hti; if hti != -1 { he[hti as usize] = t as i32; }
            he[t+1]=-1; he[t+2]=htn; if htn != -1 { he[htn as usize] = (t+2) as i32; }
            ht[i]=(t+1) as u32; legalize(t+2, coords, &mut tris, &mut he, &mut ht, &mut estk);
            hn[hze]=hze as u32; hze = nxt;
        }
        if e == e0 {
            loop {
                let prv = hp[hzs] as usize;
                if orient2d(px,py,coords[prv*2],coords[prv*2+1],coords[hzs*2],coords[hzs*2+1]) >= 0.0 { break; }
                t = tlen; tris[t]=prv as u32; tris[t+1]=i as u32; tris[t+2]=hzs as u32; tlen += 3;
                let (hts, htp) = (ht[hzs] as i32, ht[prv] as i32);
                he[t]=-1; he[t+1]=hts; if hts != -1 { he[hts as usize] = (t+1) as i32; }
                he[t+2]=htp; if htp != -1 { he[htp as usize] = (t+2) as i32; }
                ht[prv]=t as u32; legalize(t+2, coords, &mut tris, &mut he, &mut ht, &mut estk);
                hn[hzs]=hzs as u32; hzs = prv;
            }
        }
        hstart = hzs; hp[i]=hzs as u32; hn[hzs]=i as u32; hn[i]=hze as u32; hp[hze]=i as u32;
        hh[key]=i as i32; hh[d_hash(coords[hzs*2]-cx,coords[hzs*2+1]-cy,hs,hm)]=hzs as i32;
    }
    let mut hlen = 1usize; let mut ce = hn[hstart] as usize; while ce != hstart { hlen += 1; ce = hn[ce] as usize; }
    let mut hull = Vec::with_capacity(hlen);
    ce = hstart; for _ in 0..hlen { hull.push(ce as u32); ce = hn[ce] as usize; }
    tris.truncate(tlen);
    he.truncate(tlen);
    (tris, he, hull)
}

fn emit(label: &str, mode: &str, s: &mut [u64], chk: u64) {
    s.sort_unstable(); let r = s.len();
    println!("{{\"lang\":\"{}\",\"mode\":\"{}\",\"median_ns\":{},\"p95_ns\":{},\"p99_ns\":{},\"checksum\":{}}}",
             label, mode, s[r/2], s[((r-1)*95)/100], s[((r-1)*99)/100], chk);
}

fn main() {
    let args: Vec<String> = env::args().collect();
    let (mut mode, mut reps) = (String::from("grid-edt"), 1usize);
    let mut i = 1;
    while i + 1 < args.len() {
        if args[i] == "--mode" { mode = args[i+1].clone(); }
        else if args[i] == "--reps" { reps = args[i+1].parse().unwrap_or(1).max(1); }
        i += 2;
    }
    let label = if cfg!(feature = "chk") { "rust-chk" } else { "rust" };
    let mut samples = Vec::with_capacity(reps);

    if mode == "grid-edt" {
        let (w, h, n) = (256usize, 256usize, 65536usize);
        let mut blk = vec![0u8; n]; let mut rng = Prng::new(SEED);
        for b in &mut blk { if rng.int(7) == 0 { *b = 1; } }
        let warm = edt_2d_sq(&blk, w, h);
        let mut chk = fnv_mix(FNV0, warm.len() as u64);
        for &v in &warm { chk = fnv_mix(chk, v.to_bits()); }
        for _ in 0..reps { let t0 = Instant::now(); let res = edt_2d_sq(&blk, w, h); samples.push(t0.elapsed().as_nanos() as u64); black_box(res); }
        emit(label, &mode, &mut samples, chk); return;
    }

    if mode == "jps-plus-open" || mode == "jps-plus-maze" {
        let (w, h, n) = (256usize, 256usize, 65536usize);
        let mut blk = vec![0u8; n];
        if mode == "jps-plus-maze" {
            for y in 0..(h-16) { blk[y*w+64] = 1; }
            for y in 16..h { blk[y*w+128] = 1; }
            for y in 0..(h-16) { blk[y*w+192] = 1; }
        }
        let mut ctx = JpsCtx::new(w, h, blk);
        let mut out = vec![-1i32; n * 2];
        let cnt = ctx.find(0, 0, 255, 255, &mut out);
        let mut chk = fnv_mix(fnv_mix(FNV0, cnt as u64), ctx.last_cost as u64);
        for idx in 0..(cnt as usize * 2) { chk = fnv_mix(chk, out[idx] as u32 as u64); }
        for _ in 0..reps {
            let t0 = Instant::now();
            for _ in 0..1000 { black_box(ctx.find(0, 0, 255, 255, &mut out)); }
            samples.push(t0.elapsed().as_nanos() as u64);
        }
        emit(label, &mode, &mut samples, chk); return;
    }

    if mode == "goal-bounds-bake64" {
        let (w, h, n) = (64usize, 64usize, 4096usize);
        let mut blk = vec![0u8; n];
        for y in 0..54 { blk[y*w+16] = 1; }
        for y in 10..64 { blk[y*w+32] = 1; }
        for y in 0..54 { blk[y*w+48] = 1; }
        let warm = bake_grid4_swar(w, h, &blk);
        let mut chk = fnv_mix(FNV0, warm.len() as u64);
        for &v in &warm { chk = fnv_mix(chk, v as u16 as u64); }
        for _ in 0..reps { let t0 = Instant::now(); let res = bake_grid4_swar(w, h, &blk); samples.push(t0.elapsed().as_nanos() as u64); black_box(res); }
        emit(label, &mode, &mut samples, chk); return;
    }

    if mode == "louvain" {
        let n = 2000usize; let mut rng = Prng::new(SEED);
        let (mut src, mut dst, mut wts) = (Vec::with_capacity(30000), Vec::with_capacity(30000), Vec::with_capacity(30000));
        for cl in 0..20usize {
            let base = cl * 100;
            for u in 0..100usize { for _ in 0..12 {
                let v = rng.int(100) as usize;
                if u != v { src.push((base+u) as u32); dst.push((base+v) as u32); wts.push(2.0); }
            }}
        }
        for _ in 0..1000 { let (u, v) = (rng.int(n as u32), rng.int(n as u32)); if u != v { src.push(u); dst.push(v); wts.push(0.25); } }
        let g = build_ucsr(n, &src, &dst, &wts);
        let (wc, wq, wcomm) = run_louvain(&g);
        let mut chk = fnv_mix(fnv_mix(FNV0, wc as u64), (wq * 10000.0 + 0.5) as u64);
        for &cid in &wcomm { chk = fnv_mix(chk, cid as u32 as u64); }
        for _ in 0..reps { let t0 = Instant::now(); let res = run_louvain(&g); samples.push(t0.elapsed().as_nanos() as u64); black_box(res); }
        emit(label, &mode, &mut samples, chk); return;
    }

    let n = 50000usize; let mut rng = Prng::new(SEED);
    let mut coords = Vec::with_capacity(n * 2);
    for _ in 0..(n * 2) { coords.push(rng.float() * 10000.0); }
    let (wtris, _whe, whull) = run_delaunay(&coords);
    let mut chk = fnv_mix(fnv_mix(FNV0, wtris.len() as u64), whull.len() as u64);
    for &tv in &wtris { chk = fnv_mix(chk, tv as u64); }
    for &hv in &whull { chk = fnv_mix(chk, hv as u64); }
    for _ in 0..reps { let t0 = Instant::now(); let res = run_delaunay(&coords); samples.push(t0.elapsed().as_nanos() as u64); black_box(res); }
    emit(label, "delaunay", &mut samples, chk);
}
