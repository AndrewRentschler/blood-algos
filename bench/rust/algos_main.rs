use std::env;
use std::time::Instant;

const SEED: u32 = 0x71c9_208d;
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
        assert!(node < cap);
        self.values[node] = val; self.keys[node] = key;
        let b = Self::bucket(key, self.min_key);
        self.next[node] = self.heads[b]; self.heads[b] = node as i32;
        if key < self.bucket_min[b] { self.bucket_min[b] = key; }
        self.mask |= 1u64 << b; self.count += 1;
    }
    #[inline(never)] fn pull(&mut self) {
        let b = self.mask.trailing_zeros() as usize;
        let head = self.heads[b];
        let mn = self.bucket_min[b];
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

struct MinHeap4 { prios: Vec<f64>, keys: Vec<i32> }
impl MinHeap4 {
    fn new(cap: usize) -> Self { Self { prios: Vec::with_capacity(cap.max(16)), keys: Vec::with_capacity(cap.max(16)) } }
    fn clear(&mut self) { self.prios.clear(); self.keys.clear(); }
    fn push(&mut self, key: i32, prio: f64) {
        let mut s = self.keys.len(); self.keys.push(key); self.prios.push(prio);
        while s > 0 { let p = (s - 1) >> 2; if prio >= self.prios[p] { break; } self.keys[s] = self.keys[p]; self.prios[s] = self.prios[p]; s = p; }
        self.keys[s] = key; self.prios[s] = prio;
    }
    fn pop(&mut self) -> i32 {
        let top = self.keys[0]; let n = self.keys.len() - 1;
        let k = self.keys.pop().unwrap(); let p = self.prios.pop().unwrap();
        if n > 0 {
            let (mut pos, full) = (0usize, if n >= 5 { (n - 1) >> 2 } else { 0 });
            while pos < full {
                let c0 = (pos << 2) + 1; if c0 + 3 >= n { break; }
                let a = c0 + ((self.prios[c0+1] < self.prios[c0]) as usize);
                let b = c0 + 2 + ((self.prios[c0+3] < self.prios[c0+2]) as usize);
                let ch = if self.prios[b] < self.prios[a] { b } else { a };
                if p <= self.prios[ch] { self.keys[pos] = k; self.prios[pos] = p; return top; }
                self.keys[pos] = self.keys[ch]; self.prios[pos] = self.prios[ch]; pos = ch;
            }
            let c0 = (pos << 2) + 1;
            if c0 < n {
                let (mut best, mut bp) = (c0, self.prios[c0]);
                for i in 1..4 { if c0 + i < n && self.prios[c0+i] < bp { best = c0+i; bp = self.prios[best]; } }
                if bp < p { self.keys[pos] = self.keys[best]; self.prios[pos] = bp; pos = best; }
            }
            self.keys[pos] = k; self.prios[pos] = p;
        }
        top
    }
}

#[inline] fn manhattan(x0: i64, y0: i64, x1: i64, y1: i64) -> u32 { ((x1 - x0).abs() + (y1 - y0).abs()) as u32 }
#[inline] fn uf_find(p: &mut [i32], mut x: usize) -> usize {
    while p[x] as usize != x { let gp = p[p[x] as usize]; p[x] = gp; x = gp as usize; } x
}
#[inline] fn uf_union(p: &mut [i32], rk: &mut [u8], g: &mut usize, a: usize, b: usize) -> bool {
    let (ra, rb) = (uf_find(p, a), uf_find(p, b));
    if ra == rb { return false; }
    if rk[ra] < rk[rb] { p[ra] = rb as i32; } else { p[rb] = ra as i32; if rk[ra] == rk[rb] { rk[ra] += 1; } }
    *g -= 1; true
}
#[inline] fn f64_hi(v: f64) -> u32 {
    let b = v.to_bits(); let m = if (b >> 63) != 0 { !0u64 } else { 0x8000_0000_0000_0000u64 }; ((b ^ m) >> 32) as u32
}
fn radix_sort_f64(vals: &[f64]) -> Vec<i32> {
    let n = vals.len();
    let (mut k, mut c) = (vec![0u32; n], vec![0u32; 5120]);
    for i in 0..n { let h = f64_hi(vals[i]); k[i] = h; c[(h & 2047) as usize] += 1; c[2048 + ((h >> 11) & 2047) as usize] += 1; c[4096 + (h >> 22) as usize] += 1; }
    let (mut s0, mut s1, mut s2) = (0u32, 0u32, 0u32);
    for i in 0..2048 {
        let t0 = c[i]; c[i] = s0; s0 += t0;
        let t1 = c[2048+i]; c[2048+i] = s1; s1 += t1;
        if i < 1024 { let t2 = c[4096+i]; c[4096+i] = s2; s2 += t2; }
    }
    let (mut a, mut b) = (vec![0i32; n], vec![0i32; n]);
    for i in 0..n { let bi = (k[i] & 2047) as usize; a[c[bi] as usize] = i as i32; c[bi] += 1; }
    for &id in &a { let bi = 2048 + ((k[id as usize] >> 11) & 2047) as usize; b[c[bi] as usize] = id; c[bi] += 1; }
    for &id in &b { let bi = 4096 + (k[id as usize] >> 22) as usize; a[c[bi] as usize] = id; c[bi] += 1; }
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

fn emit(label: &str, mode: &str, s: &mut [u64], chk: u64) {
    s.sort(); let r = s.len();
    println!("{{\"lang\":\"{label}\",\"mode\":\"{mode}\",\"median_ns\":{},\"p95_ns\":{},\"p99_ns\":{},\"checksum\":{chk}}}",
             s[r/2], s[((r-1)*95)/100], s[((r-1)*99)/100]);
}

fn main() {
    let args: Vec<String> = env::args().collect();
    let (mut mode, mut reps, mut i) = ("astar-radix".to_string(), 21usize, 1usize);
    while i + 1 < args.len() {
        match args[i].as_str() { "--mode" => mode = args[i+1].clone(), "--reps" => reps = args[i+1].parse().unwrap(), _ => {} }
        i += 2;
    }
    if reps == 0 { reps = 1; }
    let label = if cfg!(feature = "chk") { "rust-chk" } else { "rust" };
    let mut samples = Vec::with_capacity(reps);
    let mut chk = 0u64;

    if mode == "astar-radix" || mode == "astar-heap" {
        let (w, h, n) = (256usize, 256usize, 256usize * 256usize);
        let mut blk = vec![0u8; n];
        for y in 0..(h-16) { blk[y*w + 64] = 1; }
        for y in 16..h { blk[y*w + 128] = 1; }
        for y in 0..(h-16) { blk[y*w + 192] = 1; }
        let (mut g, mut seen, mut closed, mut par, mut out, mut gen) = (vec![0u32; n], vec![0u32; n], vec![0u32; n], vec![0i32; n], vec![0i32; n], 0u32);
        let (mut rh, mut mh, ur) = (RadixHeap::new(1024), MinHeap4::new(1024), mode == "astar-radix");
        for r in 0..=reps {
            let t0 = Instant::now();
            gen += 1; rh.clear(); mh.clear();
            let goal = 255 * w + 255;
            seen[0] = gen; g[0] = 0; par[0] = -1;
            if ur { rh.push(0, manhattan(0, 0, 255, 255)); } else { mh.push(0, manhattan(0, 0, 255, 255) as f64); }
            let mut found = false;
            assert!(blk.len() == n && g.len() == n && seen.len() == n && closed.len() == n && par.len() == n);
            let (blk_s, g_s, seen_s, closed_s, par_s) = (&blk[..n], &mut g[..n], &mut seen[..n], &mut closed[..n], &mut par[..n]);
            while if ur { rh.count > 0 } else { !mh.keys.is_empty() } {
                let u = (if ur { rh.pop() } else { mh.pop() }) as usize;
                if u >= n || closed_s[u] == gen { continue; }
                closed_s[u] = gen; if u == goal { found = true; break; }
                let (ux, uy, ng) = (u & 255, u >> 8, g_s[u] + 1);
                let mut nb = [0usize; 4]; let mut nc = 0;
                if ux + 1 < w { nb[nc] = u + 1; nc += 1; } if ux > 0 { nb[nc] = u - 1; nc += 1; }
                if uy + 1 < h { nb[nc] = u + w; nc += 1; } if uy > 0 { nb[nc] = u - w; nc += 1; }
                for &v in &nb[..nc] {
                    if v < n && blk_s[v] == 0 && closed_s[v] != gen && (seen_s[v] != gen || ng < g_s[v]) {
                        seen_s[v] = gen; g_s[v] = ng; par_s[v] = u as i32;
                        let f = ng + manhattan((v & 255) as i64, (v >> 8) as i64, 255, 255);
                        if ur { rh.push(v as i32, f); } else { mh.push(v as i32, f as f64); }
                    }
                }
            }
            let len = if found { (g[goal] + 1) as usize } else { 0 };
            if found { let (mut wi, mut c) = (len, goal as i32); while c >= 0 && wi > 0 { wi -= 1; out[wi] = c; c = par[c as usize]; } }
            let dt = t0.elapsed().as_nanos() as u64;
            if r > 0 {
                samples.push(dt);
                if r == 1 {
                    chk = fnv_mix(0xcbf29ce484222325, len as u64);
                    for &x in &out[..len] { chk = fnv_mix(chk, x as u32 as u64); }
                }
            }
        }
        emit(label, &mode, &mut samples, chk); return;
    }

    if mode == "hex-bfs" || mode == "hex-weighted" {
        let (rad, stride) = (128i64, 512usize); let sz = stride * (rad * 2 + 1) as usize;
        let (mut dist, mut cf, mut q, mut seen, mut costs, mut gen) = (vec![-1i32; sz], vec![-1i32; sz], vec![0i32; sz], vec![0u32; sz], vec![0u32; sz], 0u32);
        let blocked = vec![0u8; sz];
        let mut rng = Prng::new(SEED);
        for c in &mut costs { *c = 1 + rng.int(10); }
        let mut rh = RadixHeap::new(1024);
        let is_w = mode == "hex-weighted";
        let nrad = -rad;
        for r in 0..=reps {
            let t0 = Instant::now();
            gen += 1; let gidx = ((rad as usize) << 9) | (rad as usize);
            seen[gidx] = gen; dist[gidx] = 0; cf[gidx] = -1;
            let mut cnt = 0u64;
            assert!(dist.len() == sz && cf.len() == sz && q.len() == sz && seen.len() == sz && blocked.len() == sz && costs.len() == sz);
            let (dist_s, cf_s, q_s, seen_s, blk_s, costs_s) = (&mut dist[..sz], &mut cf[..sz], &mut q[..sz], &mut seen[..sz], &blocked[..sz], &costs[..sz]);
            if !is_w {
                let (mut qh, mut qt) = (0usize, 1usize); q_s[0] = gidx as i32;
                while qh < qt {
                    let idx = q_s[qh] as usize; qh += 1;
                    if idx >= sz { break; }
                    let (cq, cr, nd) = ((idx & 511) as i64 - rad, (idx >> 9) as i64 - rad, dist_s[idx] + 1);
                    let cqr = cq + cr;
                    if cq < rad && cqr < rad { let ni = idx + 1; if ni < sz && seen_s[ni] != gen && blk_s[ni] == 0 { seen_s[ni]=gen; dist_s[ni]=nd; cf_s[ni]=idx as i32; if qt < sz { q_s[qt]=ni as i32; qt += 1; } } }
                    if cq < rad && cr > nrad { let ni = idx + 1 - stride; if ni < sz && seen_s[ni] != gen && blk_s[ni] == 0 { seen_s[ni]=gen; dist_s[ni]=nd; cf_s[ni]=idx as i32; if qt < sz { q_s[qt]=ni as i32; qt += 1; } } }
                    if cr > nrad && cqr > nrad { let ni = idx - stride; if ni < sz && seen_s[ni] != gen && blk_s[ni] == 0 { seen_s[ni]=gen; dist_s[ni]=nd; cf_s[ni]=idx as i32; if qt < sz { q_s[qt]=ni as i32; qt += 1; } } }
                    if cq > nrad && cqr > nrad { let ni = idx - 1; if ni < sz && seen_s[ni] != gen && blk_s[ni] == 0 { seen_s[ni]=gen; dist_s[ni]=nd; cf_s[ni]=idx as i32; if qt < sz { q_s[qt]=ni as i32; qt += 1; } } }
                    if cq > nrad && cr < rad { let ni = idx + stride - 1; if ni < sz && seen_s[ni] != gen && blk_s[ni] == 0 { seen_s[ni]=gen; dist_s[ni]=nd; cf_s[ni]=idx as i32; if qt < sz { q_s[qt]=ni as i32; qt += 1; } } }
                    if cr < rad && cqr < rad { let ni = idx + stride; if ni < sz && seen_s[ni] != gen && blk_s[ni] == 0 { seen_s[ni]=gen; dist_s[ni]=nd; cf_s[ni]=idx as i32; if qt < sz { q_s[qt]=ni as i32; qt += 1; } } }
                }
                cnt = qt as u64;
            } else {
                rh.clear(); rh.push(gidx as i32, 0);
                while rh.count > 0 {
                    let idx = rh.pop() as usize; let cd = rh.min_key;
                    if idx >= sz || cd as i32 != dist_s[idx] { continue; }
                    cnt += 1;
                    let (cq, cr) = ((idx & 511) as i64 - rad, (idx >> 9) as i64 - rad);
                    let cqr = cq + cr;
                    if cq < rad && cqr < rad { let ni = idx + 1; if ni < sz { let nd = cd + costs_s[ni]; if seen_s[ni] != gen || (nd as i32) < dist_s[ni] { seen_s[ni]=gen; dist_s[ni]=nd as i32; cf_s[ni]=idx as i32; rh.push(ni as i32, nd); } } }
                    if cq < rad && cr > nrad { let ni = idx + 1 - stride; if ni < sz { let nd = cd + costs_s[ni]; if seen_s[ni] != gen || (nd as i32) < dist_s[ni] { seen_s[ni]=gen; dist_s[ni]=nd as i32; cf_s[ni]=idx as i32; rh.push(ni as i32, nd); } } }
                    if cr > nrad && cqr > nrad { let ni = idx - stride; if ni < sz { let nd = cd + costs_s[ni]; if seen_s[ni] != gen || (nd as i32) < dist_s[ni] { seen_s[ni]=gen; dist_s[ni]=nd as i32; cf_s[ni]=idx as i32; rh.push(ni as i32, nd); } } }
                    if cq > nrad && cqr > nrad { let ni = idx - 1; if ni < sz { let nd = cd + costs_s[ni]; if seen_s[ni] != gen || (nd as i32) < dist_s[ni] { seen_s[ni]=gen; dist_s[ni]=nd as i32; cf_s[ni]=idx as i32; rh.push(ni as i32, nd); } } }
                    if cq > nrad && cr < rad { let ni = idx + stride - 1; if ni < sz { let nd = cd + costs_s[ni]; if seen_s[ni] != gen || (nd as i32) < dist_s[ni] { seen_s[ni]=gen; dist_s[ni]=nd as i32; cf_s[ni]=idx as i32; rh.push(ni as i32, nd); } } }
                    if cr < rad && cqr < rad { let ni = idx + stride; if ni < sz { let nd = cd + costs_s[ni]; if seen_s[ni] != gen || (nd as i32) < dist_s[ni] { seen_s[ni]=gen; dist_s[ni]=nd as i32; cf_s[ni]=idx as i32; rh.push(ni as i32, nd); } } }
                }
            }
            let dt = t0.elapsed().as_nanos() as u64;
            if r > 0 {
                samples.push(dt);
                if r == 1 {
                    chk = fnv_mix(0xcbf29ce484222325, cnt);
                    for q in -rad..=rad {
                        for rc in -rad..=rad {
                            let dval: i64 = if q.abs() <= rad && rc.abs() <= rad && (-q - rc).abs() <= rad {
                                let ci = (((rc + rad) as usize) << 9) | ((q + rad) as usize);
                                if seen[ci] == gen { dist[ci] as u32 as i64 } else { -1 }
                            } else { -1 };
                            chk = fnv_mix(chk, dval as u64);
                        }
                    }
                }
            }
        }
        emit(label, &mode, &mut samples, chk); return;
    }

    if mode == "union-find" {
        let (n, m) = (200_000usize, 500_000usize);
        let mut rng = Prng::new(SEED);
        let (mut ea, mut eb) = (Vec::with_capacity(m), Vec::with_capacity(m));
        for _ in 0..m { ea.push(rng.int(n as u32) as usize); eb.push(rng.int(n as u32) as usize); }
        let (mut par, mut rk) = (vec![0i32; n], vec![0u8; n]);
        for r in 0..=reps {
            let t0 = Instant::now();
            for i in 0..n { par[i] = i as i32; rk[i] = 0; }
            let (mut groups, mut merges) = (n, 0u64);
            for i in 0..m { if uf_union(&mut par, &mut rk, &mut groups, ea[i], eb[i]) { merges += 1; } }
            let dt = t0.elapsed().as_nanos() as u64;
            if r > 0 {
                samples.push(dt);
                if r == 1 {
                    chk = fnv_mix(fnv_mix(0xcbf29ce484222325, merges), groups as u64);
                    let mut remap = vec![-1i32; n];
                    let mut next_cid = 0i32;
                    for i in 0..n {
                        let root = uf_find(&mut par, i);
                        let mut cid = remap[root];
                        if cid < 0 { cid = next_cid; next_cid += 1; remap[root] = cid; }
                        chk = fnv_mix(chk, cid as u32 as u64);
                    }
                }
            }
        }
        emit(label, &mode, &mut samples, chk); return;
    }

    let (v, deg) = (50_000usize, 5usize); let e = v * deg;
    let mut rng = Prng::new(SEED);
    let (mut off, mut tgt, mut src, mut wts) = (Vec::with_capacity(v+1), Vec::with_capacity(e), Vec::with_capacity(e), Vec::with_capacity(e));
    off.push(0u32);
    for u in 0..v {
        for _ in 0..deg { src.push(u as u32); tgt.push(rng.int(v as u32)); wts.push((1 + rng.int(100)) as f64 * 0.25); }
        off.push(tgt.len() as u32);
    }

    if mode == "tarjan-scc" {
        for r in 0..=reps {
            let t0 = Instant::now();
            let (mut disc, mut low, mut st, mut co) = (vec![-1i32; v], vec![0i32; v], vec![0i32; v], vec![-1i32; v]);
            let (mut os, mut cn, mut ce) = (vec![0u8; v], vec![0u32; v], vec![0u32; v]);
            let (mut ser, mut stt, mut nc) = (0i32, 0usize, 0u64);
            for root in 0..v {
                if disc[root] != -1 { continue; }
                disc[root] = ser; low[root] = ser; ser += 1; st[stt] = root as i32; stt += 1; os[root] = 1;
                cn[0] = root as u32; ce[0] = off[root]; let mut ct = 1usize;
                while ct > 0 {
                    let top = ct - 1; let (u, ei, ee) = (cn[top] as usize, ce[top], off[cn[top] as usize + 1]);
                    if ei < ee {
                        ce[top] = ei + 1; let w = tgt[ei as usize] as usize;
                        if w >= v { continue; }
                        if disc[w] == -1 { disc[w] = ser; low[w] = ser; ser += 1; st[stt] = w as i32; stt += 1; os[w] = 1; cn[ct] = w as u32; ce[ct] = off[w]; ct += 1; }
                        else if os[w] == 1 && disc[w] < low[u] { low[u] = disc[w]; }
                    } else {
                        ct -= 1;
                        if low[u] == disc[u] {
                            let cid = nc as i32; nc += 1;
                            while stt > 0 { stt -= 1; let x = st[stt] as usize; os[x] = 0; co[x] = cid; if x == u { break; } }
                        }
                        if ct > 0 && low[u] < low[cn[ct-1] as usize] { low[cn[ct-1] as usize] = low[u]; }
                    }
                }
            }
            drop(disc); drop(low); drop(st); drop(os); drop(cn); drop(ce);
            let dt = t0.elapsed().as_nanos() as u64;
            if r > 0 {
                samples.push(dt);
                if r == 1 {
                    chk = fnv_mix(fnv_mix(0xcbf29ce484222325, nc), v as u64);
                    for &x in &co { chk = fnv_mix(chk, x as u32 as u64); }
                }
            }
        }
        emit(label, &mode, &mut samples, chk); return;
    }

    if mode == "dijkstra" {
        let (mut heads, mut prev, mut next, mut bkt, mut keys) = ([-1i32; 65], vec![-1i32; v], vec![-1i32; v], vec![255u8; v], vec![0u64; v]);
        let (mut dist, mut par) = (vec![f64::INFINITY; v], vec![-1i32; v]);
        for r in 0..=reps {
            let t0 = Instant::now();
            heads.fill(-1); dist.fill(f64::INFINITY); par.fill(-1); bkt.fill(255);
            let (mut count, mut min_key, mut mask_lo, mut mask_hi) = (1usize, 0u64, 1u64, 0u8);
            assert!(prev.len() == v && next.len() == v && bkt.len() == v && keys.len() == v && dist.len() == v && par.len() == v && off.len() > v && tgt.len() == e && wts.len() == e);
            let (prev_s, next_s, bkt_s, keys_s, dist_s, par_s) = (&mut prev[..v], &mut next[..v], &mut bkt[..v], &mut keys[..v], &mut dist[..v], &mut par[..v]);
            let (off_s, tgt_s, wts_s) = (&off[..=v], &tgt[..e], &wts[..e]);
            dist_s[0] = 0.0; keys_s[0] = 0; prev_s[0] = -1; next_s[0] = -1; heads[0] = 0; bkt_s[0] = 0;
            while count > 0 {
                if heads[0] == -1 {
                    let b = if mask_lo != 0 { mask_lo.trailing_zeros() as usize } else { 64 };
                    let head = heads[b]; heads[b] = -1;
                    if b < 64 { mask_lo &= !(1u64 << b); } else { mask_hi = 0; }
                    let (mut s, mut mn) = (head, u64::MAX);
                    while s != -1 { let si = s as usize; if si >= v { break; } if keys_s[si] < mn { mn = keys_s[si]; } s = next_s[si]; }
                    min_key = mn;
                    let mut s = head;
                    while s != -1 {
                        let si = s as usize; if si >= v { break; }
                        let nxt = next_s[si];
                        let db = (64 - (keys_s[si] ^ mn).leading_zeros()) as usize;
                        let oh = heads[db];
                        prev_s[si] = -1; next_s[si] = oh; if oh != -1 && (oh as usize) < v { prev_s[oh as usize] = s; }
                        heads[db] = s; bkt_s[si] = db as u8;
                        if db < 64 { mask_lo |= 1u64 << db; } else { mask_hi = 1; }
                        s = nxt;
                    }
                }
                let ui = heads[0]; let u = ui as usize;
                if u >= v { break; }
                let unxt = next_s[u]; heads[0] = unxt;
                if unxt != -1 && (unxt as usize) < v { prev_s[unxt as usize] = -1; } else { mask_lo &= !1u64; }
                bkt_s[u] = 254; count -= 1;
                let du = dist_s[u];
                let (e0, e1) = (off_s[u] as usize, off_s[u + 1] as usize);
                if e1 > e { break; }
                for ei in e0..e1 {
                    let w = tgt_s[ei] as usize; if w >= v || bkt_s[w] == 254 { continue; }
                    let nd = du + wts_s[ei];
                    if nd < dist_s[w] {
                        dist_s[w] = nd; par_s[w] = ui;
                        let nk = if nd == 0.0 { 0u64 } else { nd.to_bits() };
                        keys_s[w] = nk;
                        let wb = bkt_s[w];
                        if wb != 255 {
                            let (pw, nw) = (prev_s[w], next_s[w]);
                            if pw != -1 && (pw as usize) < v { next_s[pw as usize] = nw; } else if (wb as usize) < 65 { heads[wb as usize] = nw; }
                            if nw != -1 && (nw as usize) < v { prev_s[nw as usize] = pw; }
                            if pw == -1 && nw == -1 { if wb < 64 { mask_lo &= !(1u64 << wb); } else { mask_hi = 0; } }
                        } else { count += 1; }
                        let db = (64 - (nk ^ min_key).leading_zeros()) as usize;
                        let oh = heads[db];
                        prev_s[w] = -1; next_s[w] = oh; if oh != -1 && (oh as usize) < v { prev_s[oh as usize] = w as i32; }
                        heads[db] = w as i32; bkt_s[w] = db as u8;
                        if db < 64 { mask_lo |= 1u64 << db; } else { mask_hi = 1; }
                    }
                }
            }
            let _ = mask_hi;
            let dt = t0.elapsed().as_nanos() as u64;
            if r > 0 {
                samples.push(dt);
                if r == 1 {
                    chk = 0xcbf29ce484222325;
                    for &d in &dist {
                        let bits = if d.is_finite() { d.to_bits() } else { 0x7ff0_0000_0000_0000u64 };
                        chk = fnv_mix(chk, bits);
                    }
                }
            }
        }
        emit(label, &mode, &mut samples, chk); return;
    }

    for r in 0..=reps {
        let t0 = Instant::now();
        let (groups, tw, out_edges) = {
            let (mut hi_all, mut c_idx) = (Vec::with_capacity(e), Vec::with_capacity(e));
            let (mut min_hi, mut max_hi) = (u32::MAX, 0u32);
            for i in 0..e {
                if src[i] != tgt[i] && wts[i].is_finite() {
                    let h = f64_hi(wts[i]);
                    if h < min_hi { min_hi = h; }
                    if h > max_hi { max_hi = h; }
                    hi_all.push(h); c_idx.push(i as u32);
                }
            }
            let cn = c_idx.len();
            let (mut par, mut rk) = ((0..v as i32).collect::<Vec<_>>(), vec![0u8; v]);
            let (mut groups, mut tw) = (v, 0.0f64);
            let mut out_edges: Vec<u32> = Vec::with_capacity(v.saturating_sub(1));
            let span = max_hi.wrapping_sub(min_hi);
            if cn <= 64 || span == 0 {
                let wb: Vec<f64> = c_idx.iter().map(|&idx| wts[idx as usize]).collect();
                let ord = radix_sort_f64(&wb);
                for k in ord {
                    if groups <= 1 { break; }
                    let oe = c_idx[k as usize] as usize;
                    if uf_union(&mut par, &mut rk, &mut groups, src[oe] as usize, tgt[oe] as usize) { out_edges.push(oe as u32); tw += wts[oe]; }
                }
            } else {
                let sh = if span < 256 { 0u32 } else { 24 - span.leading_zeros() };
                let num_b = (((max_hi - min_hi) >> sh) as usize) + 1;
                let (mut counts, mut starts, mut ends) = (vec![0u32; num_b], vec![0u32; num_b], vec![0u32; num_b]);
                for &h in &hi_all { counts[((h - min_hi) >> sh) as usize] += 1; }
                let mut off_b = 0u32;
                for b in 0..num_b { let c = counts[b]; starts[b] = off_b; counts[b] = off_b; off_b += c; ends[b] = off_b; }
                let mut bucketed = vec![0u32; cn];
                for i in 0..cn { let b = ((hi_all[i] - min_hi) >> sh) as usize; bucketed[counts[b] as usize] = c_idx[i]; counts[b] += 1; }
                let (mut fe, mut fw) = (Vec::with_capacity(cn / 4 + 64), Vec::with_capacity(cn / 4 + 64));
                for b in 0..num_b {
                    if groups <= 1 { break; }
                    let (lo, hi) = (starts[b] as usize, ends[b] as usize);
                    if lo == hi { continue; }
                    fe.clear(); fw.clear();
                    let (mut first_w, mut all_eq) = (0.0f64, true);
                    for p in lo..hi {
                        let oe = bucketed[p] as usize;
                        if uf_find(&mut par, src[oe] as usize) != uf_find(&mut par, tgt[oe] as usize) {
                            let ew = wts[oe];
                            if fe.is_empty() { first_w = ew; } else if ew != first_w { all_eq = false; }
                            fe.push(oe as u32); fw.push(ew);
                        }
                    }
                    if fe.is_empty() { continue; }
                    if all_eq {
                        for i in 0..fe.len() {
                            if groups <= 1 { break; }
                            let oe = fe[i] as usize;
                            if uf_union(&mut par, &mut rk, &mut groups, src[oe] as usize, tgt[oe] as usize) { out_edges.push(oe as u32); tw += fw[i]; }
                        }
                    } else {
                        let ord = radix_sort_f64(&fw);
                        for k in ord {
                            if groups <= 1 { break; }
                            let ki = k as usize; let oe = fe[ki] as usize;
                            if uf_union(&mut par, &mut rk, &mut groups, src[oe] as usize, tgt[oe] as usize) { out_edges.push(oe as u32); tw += fw[ki]; }
                        }
                    }
                }
            }
            (groups, tw, out_edges)
        };
        let dt = t0.elapsed().as_nanos() as u64;
        if r > 0 {
            samples.push(dt);
            if r == 1 {
                chk = fnv_mix(fnv_mix(fnv_mix(0xcbf29ce484222325, groups as u64), out_edges.len() as u64), tw.to_bits());
                for &oe in &out_edges { chk = fnv_mix(chk, oe as u64); }
            }
        }
    }
    emit(label, &mode, &mut samples, chk);
}
