#include <math.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

#define SEED 0x71c9208du
#define FNV0 0xcbf29ce484222325ull

static inline uint64_t now_ns(void) {
#ifdef __APPLE__
    return clock_gettime_nsec_np(CLOCK_UPTIME_RAW);
#else
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (uint64_t)ts.tv_sec * 1000000000ull + (uint64_t)ts.tv_nsec;
#endif
}
static inline uint64_t fnv_mix(uint64_t h, uint64_t v) { return (h ^ v) * 0x100000001b3ull; }
static inline uint64_t f64_bits(double v) { uint64_t b; memcpy(&b, &v, 8); return b; }
static int cmp_u64(const void *a, const void *b) {
    uint64_t x = *(const uint64_t *)a, y = *(const uint64_t *)b;
    return (x > y) - (x < y);
}

typedef struct { uint32_t s0, s1, s2, s3; } Prng;
static inline uint32_t rotl32(uint32_t x, int k) { return (x << k) | (x >> (32 - k)); }
static uint32_t splitmix32(uint32_t *state) {
    uint32_t z = (*state += 0x9e3779b9u);
    z = (z ^ (z >> 16)) * 0x85ebca6bu;
    z = (z ^ (z >> 13)) * 0xc2b2ae35u;
    return z ^ (z >> 16);
}
static Prng prng_new(uint32_t seed) {
    uint32_t st = seed;
    Prng r = { splitmix32(&st), splitmix32(&st), splitmix32(&st), splitmix32(&st) };
    if ((r.s0 | r.s1 | r.s2 | r.s3) == 0) r.s0 = 1u;
    return r;
}
static inline uint32_t prng_u32(Prng *r) {
    uint32_t res = rotl32(r->s1 * 5u, 7) * 9u;
    uint32_t t = r->s1 << 9;
    r->s2 ^= r->s0; r->s3 ^= r->s1; r->s1 ^= r->s2; r->s0 ^= r->s3;
    r->s2 ^= t; r->s3 = rotl32(r->s3, 11);
    return res;
}
static inline double prng_float(Prng *r) { return (double)prng_u32(r) * 2.3283064365386963e-10; }
static inline uint32_t prng_int(Prng *r, uint32_t bound) {
    uint64_t span = 0x100000000ull, limit = span - (span % (uint64_t)bound);
    for (;;) { uint64_t v = prng_u32(r); if (v < limit) return (uint32_t)(v % (uint64_t)bound); }
}

typedef struct {
    int32_t heads[33];
    uint32_t bucket_min[33];
    int32_t *values, *next;
    uint32_t *keys;
    size_t used, cap, count;
    int32_t free_head;
    uint32_t min_key;
    uint64_t mask;
} RadixHeap;

static inline size_t bucket_for(uint32_t key, uint32_t last_min) {
    uint32_t d = key ^ last_min;
    return d == 0 ? 0 : (size_t)(32 - __builtin_clz(d));
}
static RadixHeap rh_new(size_t cap) {
    if (cap < 16) cap = 16;
    RadixHeap h = {0};
    for (int i = 0; i < 33; i++) { h.heads[i] = -1; h.bucket_min[i] = 0xffffffffu; }
    h.values = malloc(cap * 4); h.keys = malloc(cap * 4); h.next = malloc(cap * 4);
    h.cap = cap; h.free_head = -1;
    return h;
}
static void rh_clear(RadixHeap *h) {
    for (int i = 0; i < 33; i++) { h->heads[i] = -1; h->bucket_min[i] = 0xffffffffu; }
    h->used = 0; h->free_head = -1; h->count = 0; h->min_key = 0; h->mask = 0;
}
static inline void rh_push(RadixHeap *h, int32_t val, uint32_t key) {
    size_t node;
    if (h->free_head != -1) { node = (size_t)h->free_head; h->free_head = h->next[node]; }
    else {
        if (h->used >= h->cap) {
            h->cap *= 2;
            h->values = realloc(h->values, h->cap * 4);
            h->keys = realloc(h->keys, h->cap * 4);
            h->next = realloc(h->next, h->cap * 4);
        }
        node = h->used++;
    }
    h->values[node] = val; h->keys[node] = key;
    size_t b = bucket_for(key, h->min_key);
    h->next[node] = h->heads[b]; h->heads[b] = (int32_t)node;
    if (key < h->bucket_min[b]) h->bucket_min[b] = key;
    h->mask |= 1ull << b; h->count++;
}
static inline int32_t rh_pop(RadixHeap *h) {
    if (h->count == 0) return -1;
    if (h->heads[0] == -1) {
        size_t b = (size_t)__builtin_ctzll(h->mask);
        int32_t head = h->heads[b];
        uint32_t mn = h->bucket_min[b];
        h->heads[b] = -1; h->bucket_min[b] = 0xffffffffu; h->mask &= ~(1ull << b);
        h->min_key = mn;
        for (int32_t s = head; s != -1; ) {
            int32_t nxt = h->next[s];
            uint32_t ck = h->keys[s];
            size_t dst = bucket_for(ck, mn);
            h->next[s] = h->heads[dst]; h->heads[dst] = s;
            if (ck < h->bucket_min[dst]) h->bucket_min[dst] = ck;
            h->mask |= 1ull << dst;
            s = nxt;
        }
    }
    int32_t node = h->heads[0], nxt = h->next[node];
    h->heads[0] = nxt; if (nxt == -1) { h->bucket_min[0] = 0xffffffffu; h->mask &= ~1ull; }
    int32_t v = h->values[node];
    h->next[node] = h->free_head; h->free_head = node; h->count--;
    return v;
}

static inline uint32_t f64_hi(double v) {
    uint64_t b = f64_bits(v);
    uint64_t m = (b >> 63) ? ~0ull : 0x8000000000000000ull;
    return (uint32_t)((b ^ m) >> 32);
}
static int32_t *radix_sort_f64_perm(const double *vals, size_t n) {
    uint32_t *k = malloc(n * 4), *c = calloc(5120, 4);
    for (size_t i = 0; i < n; i++) {
        uint32_t h = f64_hi(vals[i]); k[i] = h;
        c[h & 2047]++; c[2048 + ((h >> 11) & 2047)]++; c[4096 + (h >> 22)]++;
    }
    uint32_t s0 = 0, s1 = 0, s2 = 0;
    for (size_t i = 0; i < 2048; i++) {
        uint32_t t0 = c[i]; c[i] = s0; s0 += t0;
        uint32_t t1 = c[2048+i]; c[2048+i] = s1; s1 += t1;
        if (i < 1024) { uint32_t t2 = c[4096+i]; c[4096+i] = s2; s2 += t2; }
    }
    int32_t *a = malloc(n * 4), *b = malloc(n * 4);
    for (size_t i = 0; i < n; i++) a[c[k[i] & 2047]++] = (int32_t)i;
    for (size_t i = 0; i < n; i++) { int32_t id = a[i]; b[c[2048 + ((k[id] >> 11) & 2047)]++] = id; }
    for (size_t i = 0; i < n; i++) { int32_t id = b[i]; a[c[4096 + (k[id] >> 22)]++] = id; }
    for (size_t i = 0; i < n; ) {
        uint32_t rh = k[a[i]]; size_t j = i + 1;
        while (j < n && k[a[j]] == rh) j++;
        for (size_t p = i + 1; p < j; p++) {
            int32_t id = a[p]; double kv = vals[id]; size_t q = p;
            while (q > i && vals[a[q - 1]] > kv) { a[q] = a[q - 1]; q--; }
            a[q] = id;
        }
        i = j;
    }
    free(b); free(c); free(k); return a;
}

/* ==================== 1. Felzenszwalb-Huttenlocher 2D Squared EDT ==================== */
static double *edt_2d_sq(const uint8_t *restrict blk, size_t w, size_t h) {
    size_t count = w * h;
    double *restrict ds = calloc(count, sizeof(double));
    double inf = ((double)w * (double)w + (double)h * (double)h) * 4.0;
    double *restrict d = malloc(w * sizeof(double));
    int32_t *restrict vv = malloc(w * sizeof(int32_t));
    double *restrict zv = malloc((w + 1) * sizeof(double));
    double *restrict fv = malloc(w * sizeof(double));
    for (size_t x = 0; x < w; x++) d[x] = inf;
    for (size_t y = 0; y < h; y++) {
        size_t ro = y * w;
        for (size_t x = 0; x < w; x++) {
            if (blk[ro + x]) { d[x] = 0.0; ds[ro + x] = 0.0; }
            else { double nxt = d[x] + 1.0; d[x] = nxt; ds[ro + x] = nxt; }
        }
    }
    for (size_t x = 0; x < w; x++) d[x] = inf;
    for (size_t ry = h; ry > 0; ry--) {
        size_t ro = (ry - 1) * w;
        for (size_t x = 0; x < w; x++) {
            if (blk[ro + x]) { d[x] = 0.0; }
            else {
                double nxt = d[x] + 1.0; d[x] = nxt;
                double cur = ds[ro + x];
                double best = cur < nxt ? cur : nxt;
                ds[ro + x] = best >= inf ? inf : best * best;
            }
        }
    }
    for (size_t y = 0; y < h; y++) {
        size_t ro = y * w;
        memcpy(fv, ds + ro, w * sizeof(double));
        int64_t k = -1;
        for (size_t q = 0; q < w; q++) {
            double fq = fv[q];
            if (fq >= inf) continue;
            if (k < 0) { k = 0; vv[0] = (int32_t)q; zv[0] = -INFINITY; zv[1] = INFINITY; continue; }
            double qf = (double)q, qf2 = qf * qf;
            size_t vk = (size_t)vv[k]; double vkf = (double)vk;
            double s = ((fq - fv[vk]) + (qf2 - vkf * vkf)) / (2.0 * (qf - vkf));
            while (k >= 0 && s <= zv[k]) {
                k--;
                if (k >= 0) {
                    vk = (size_t)vv[k]; vkf = (double)vk;
                    s = ((fq - fv[vk]) + (qf2 - vkf * vkf)) / (2.0 * (qf - vkf));
                } else s = -INFINITY;
            }
            k++; vv[k] = (int32_t)q; zv[k] = s; zv[k + 1] = INFINITY;
        }
        if (k < 0) { for (size_t x = 0; x < w; x++) ds[ro + x] = INFINITY; continue; }
        size_t j = 0;
        for (size_t q = 0; q < w; q++) {
            double qf = (double)q;
            while (zv[j + 1] < qf) j++;
            size_t vk = (size_t)vv[j];
            double diff = qf - (double)vk;
            ds[ro + q] = diff * diff + fv[vk];
        }
    }
    free(d); free(vv); free(zv); free(fv);
    return ds;
}

/* ==================== 2. JPS+ (MovingAI no-corner-cutting 2378/3363 + RadixHeap) ==================== */
#define JPS_CARD 2378u
#define JPS_DDIFF 985u
enum { JE=0, JW=1, JS=2, JN=3, JSE=4, JSW=5, JNE=6, JNW=7 };
static inline uint32_t jps_octile(int64_t dx, int64_t dy) {
    uint64_t ax = (uint64_t)(dx < 0 ? -dx : dx), ay = (uint64_t)(dy < 0 ? -dy : dy);
    return ax < ay ? (uint32_t)(ax * JPS_DDIFF + ay * JPS_CARD) : (uint32_t)(ay * JPS_DDIFF + ax * JPS_CARD);
}
static inline int64_t jps_sgn(int64_t v) { return (v > 0) - (v < 0); }
static inline int jps_pass(const uint8_t *blk, int64_t w, int64_t h, int64_t x, int64_t y) {
    return x >= 0 && x < w && y >= 0 && y < h && blk[(size_t)(y * w + x)] == 0;
}
static int16_t *bake_jps_table(size_t w, size_t h, const uint8_t *blk) {
    size_t sz = w * h;
    uint8_t *jm = calloc(sz, 1);
    int16_t *tbl = calloc(sz * 8, sizeof(int16_t));
    int64_t wi = (int64_t)w, hi = (int64_t)h;
    for (int64_t y = 0; y < hi; y++) for (int64_t x = 0; x < wi; x++) {
        if (!jps_pass(blk, wi, hi, x, y)) continue;
        uint8_t m = 0;
        int up = jps_pass(blk, wi, hi, x, y-1), dn = jps_pass(blk, wi, hi, x, y+1);
        int lf = jps_pass(blk, wi, hi, x-1, y), rt = jps_pass(blk, wi, hi, x+1, y);
        if (lf && ((!jps_pass(blk,wi,hi,x-1,y-1) && up) || (!jps_pass(blk,wi,hi,x-1,y+1) && dn))) m |= 1;
        if (rt && ((!jps_pass(blk,wi,hi,x+1,y-1) && up) || (!jps_pass(blk,wi,hi,x+1,y+1) && dn))) m |= 2;
        if (up && ((!jps_pass(blk,wi,hi,x-1,y-1) && lf) || (!jps_pass(blk,wi,hi,x+1,y-1) && rt))) m |= 4;
        if (dn && ((!jps_pass(blk,wi,hi,x-1,y+1) && lf) || (!jps_pass(blk,wi,hi,x+1,y+1) && rt))) m |= 8;
        jm[(size_t)(y * wi + x)] = m;
    }
    for (size_t y = 0; y < h; y++) {
        size_t row = y * w;
        int16_t ce = -1; int se = 0;
        for (size_t rx = w; rx > 0; rx--) {
            size_t idx = row + rx - 1;
            if (blk[idx]) { ce = -1; se = 0; tbl[(idx<<3)+JE] = 0; }
            else { tbl[(idx<<3)+JE] = se ? (int16_t)(ce+1) : (int16_t)-(ce+1); if (jm[idx]&1) { ce=0; se=1; } else ce++; }
        }
        int16_t cw = -1; int sw = 0;
        for (size_t x = 0; x < w; x++) {
            size_t idx = row + x;
            if (blk[idx]) { cw = -1; sw = 0; tbl[(idx<<3)+JW] = 0; }
            else { tbl[(idx<<3)+JW] = sw ? (int16_t)(cw+1) : (int16_t)-(cw+1); if (jm[idx]&2) { cw=0; sw=1; } else cw++; }
        }
    }
    for (size_t x = 0; x < w; x++) {
        int16_t cs = -1; int ss = 0;
        for (size_t ry = h; ry > 0; ry--) {
            size_t idx = (ry - 1) * w + x;
            if (blk[idx]) { cs = -1; ss = 0; tbl[(idx<<3)+JS] = 0; }
            else { tbl[(idx<<3)+JS] = ss ? (int16_t)(cs+1) : (int16_t)-(cs+1); if (jm[idx]&4) { cs=0; ss=1; } else cs++; }
        }
        int16_t cn = -1; int sn = 0;
        for (size_t y = 0; y < h; y++) {
            size_t idx = y * w + x;
            if (blk[idx]) { cn = -1; sn = 0; tbl[(idx<<3)+JN] = 0; }
            else { tbl[(idx<<3)+JN] = sn ? (int16_t)(cn+1) : (int16_t)-(cn+1); if (jm[idx]&8) { cn=0; sn=1; } else cn++; }
        }
    }
    const int d_dirs[4] = {JSE, JSW, JNE, JNW}, d_dx[4] = {1,-1,1,-1}, d_dy[4] = {1,1,-1,-1};
    const int d_h[4] = {JE, JW, JE, JW}, d_v[4] = {JS, JS, JN, JN};
    for (int s = 0; s < 4; s++) {
        for (size_t ys = 0; ys < h; ys++) {
            int64_t y = d_dy[s] > 0 ? (int64_t)(h - 1 - ys) : (int64_t)ys;
            for (size_t xs = 0; xs < w; xs++) {
                int64_t x = d_dx[s] > 0 ? (int64_t)(w - 1 - xs) : (int64_t)xs;
                int64_t nx = x + d_dx[s], ny = y + d_dy[s];
                int16_t val = 0;
                if (jps_pass(blk,wi,hi,x,y) && jps_pass(blk,wi,hi,nx,ny) && jps_pass(blk,wi,hi,nx,y) && jps_pass(blk,wi,hi,x,ny)) {
                    size_t nb = ((size_t)(ny * wi + nx)) << 3;
                    if (tbl[nb + d_h[s]] > 0 || tbl[nb + d_v[s]] > 0) val = 1;
                    else { int16_t nd = tbl[nb + d_dirs[s]]; val = nd > 0 ? (int16_t)(nd + 1) : (int16_t)(nd - 1); }
                }
                tbl[(((size_t)(y * wi + x)) << 3) + d_dirs[s]] = val;
            }
        }
    }
    free(jm); return tbl;
}

typedef struct {
    size_t w, h, n, mask, shift;
    const uint8_t *blk;
    int16_t *tbl;
    uint32_t *g, *og, *cg;
    int32_t *par;
    RadixHeap rh;
    uint32_t gen;
    int64_t last_cost;
} JpsCtx;

static inline void jps_relax(JpsCtx *c, int32_t ui, int64_t cx, int64_t cy, uint32_t cg, int64_t gx, int64_t gy, int64_t jx, int64_t jy) {
    size_t ji = ((size_t)jy << c->shift) | (size_t)jx;
    if (c->cg[ji] == c->gen) return;
    uint32_t ng = cg + jps_octile(jx - cx, jy - cy);
    if (c->og[ji] == c->gen && ng >= c->g[ji]) return;
    c->og[ji] = c->gen; c->g[ji] = ng; c->par[ji] = ui;
    rh_push(&c->rh, (int32_t)ji, ng + jps_octile(gx - jx, gy - jy));
}
static inline void jps_card(JpsCtx *c, int dir, int32_t ui, int64_t cx, int64_t cy, uint32_t cg, size_t cbase, int64_t gx, int64_t gy) {
    int16_t jd = c->tbl[cbase + (size_t)dir];
    int64_t dx = dir == JE ? 1 : (dir == JW ? -1 : 0);
    int64_t dy = dir == JS ? 1 : (dir == JN ? -1 : 0);
    int64_t gs = dx ? (cy == gy ? (gx - cx) * dx : 0) : (cx == gx ? (gy - cy) * dy : 0);
    int64_t ajd = jd < 0 ? -(int64_t)jd : (int64_t)jd;
    if (gs > 0 && gs <= ajd) { jps_relax(c, ui, cx, cy, cg, gx, gy, gx, gy); return; }
    if (jd > 0) jps_relax(c, ui, cx, cy, cg, gx, gy, cx + dx * jd, cy + dy * jd);
}
static inline void jps_diag(JpsCtx *c, int dir, int32_t ui, int64_t cx, int64_t cy, uint32_t cg, size_t cbase, int64_t gx, int64_t gy) {
    int16_t jd = c->tbl[cbase + (size_t)dir];
    if (jd == 0) return;
    int64_t dx = (dir == JSE || dir == JNE) ? 1 : -1;
    int64_t dy = (dir == JSE || dir == JSW) ? 1 : -1;
    int64_t dfx = (gx - cx) * dx, dfy = (gy - cy) * dy;
    int64_t ajd = jd < 0 ? -(int64_t)jd : (int64_t)jd;
    if (dfx > 0 && dfy > 0) {
        int64_t md = dfx < dfy ? dfx : dfy;
        if (md <= ajd) { jps_relax(c, ui, cx, cy, cg, gx, gy, cx + dx * md, cy + dy * md); return; }
    }
    if (jd > 0) jps_relax(c, ui, cx, cy, cg, gx, gy, cx + dx * jd, cy + dy * jd);
}
static inline int jps_ddir(int64_t dx, int64_t dy) { return dx > 0 ? (dy > 0 ? JSE : JNE) : (dy > 0 ? JSW : JNW); }
static int64_t jps_find(JpsCtx *c, int64_t sx, int64_t sy, int64_t gx, int64_t gy, int32_t *out) {
    c->last_cost = -1;
    if (++c->gen == 0xfffffffeu) { memset(c->og, 0, c->n * 4); memset(c->cg, 0, c->n * 4); c->gen = 1; }
    rh_clear(&c->rh);
    size_t si = ((size_t)sy << c->shift) | (size_t)sx, gi = ((size_t)gy << c->shift) | (size_t)gx;
    c->og[si] = c->gen; c->g[si] = 0; c->par[si] = -1;
    rh_push(&c->rh, (int32_t)si, jps_octile(gx - sx, gy - sy));
    int found = 0;
    int64_t wi_g = (int64_t)c->w, hi_g = (int64_t)c->h;
    while (c->rh.count > 0) {
        int32_t ui = rh_pop(&c->rh); size_t u = (size_t)ui;
        if (c->cg[u] == c->gen) continue;
        c->cg[u] = c->gen;
        if (u == gi) { found = 1; break; }
        int64_t cx = (int64_t)(u & c->mask), cy = (int64_t)(u >> c->shift);
        uint32_t cgu = c->g[u]; size_t cb = u << 3; int32_t pi = c->par[u];
        if (pi < 0) {
            jps_card(c,JE,ui,cx,cy,cgu,cb,gx,gy); jps_card(c,JW,ui,cx,cy,cgu,cb,gx,gy);
            jps_card(c,JS,ui,cx,cy,cgu,cb,gx,gy); jps_card(c,JN,ui,cx,cy,cgu,cb,gx,gy);
            jps_diag(c,JSE,ui,cx,cy,cgu,cb,gx,gy); jps_diag(c,JSW,ui,cx,cy,cgu,cb,gx,gy);
            jps_diag(c,JNE,ui,cx,cy,cgu,cb,gx,gy); jps_diag(c,JNW,ui,cx,cy,cgu,cb,gx,gy);
            continue;
        }
        size_t pu = (size_t)pi;
        int64_t dx = jps_sgn(cx - (int64_t)(pu & c->mask)), dy = jps_sgn(cy - (int64_t)(pu >> c->shift));
        if (dx && dy) {
            jps_card(c, dx>0?JE:JW, ui,cx,cy,cgu,cb,gx,gy);
            jps_card(c, dy>0?JS:JN, ui,cx,cy,cgu,cb,gx,gy);
            jps_diag(c, jps_ddir(dx,dy), ui,cx,cy,cgu,cb,gx,gy);
        } else if (dx) {
            int ah = jps_pass(c->blk,wi_g,hi_g,cx+dx,cy);
            if (ah) jps_card(c, dx>0?JE:JW, ui,cx,cy,cgu,cb,gx,gy);
            if (!jps_pass(c->blk,wi_g,hi_g,cx-dx,cy-1) && jps_pass(c->blk,wi_g,hi_g,cx,cy-1)) {
                jps_card(c,JN,ui,cx,cy,cgu,cb,gx,gy); if (ah) jps_diag(c,jps_ddir(dx,-1),ui,cx,cy,cgu,cb,gx,gy);
            }
            if (!jps_pass(c->blk,wi_g,hi_g,cx-dx,cy+1) && jps_pass(c->blk,wi_g,hi_g,cx,cy+1)) {
                jps_card(c,JS,ui,cx,cy,cgu,cb,gx,gy); if (ah) jps_diag(c,jps_ddir(dx,1),ui,cx,cy,cgu,cb,gx,gy);
            }
        } else {
            int ah = jps_pass(c->blk,wi_g,hi_g,cx,cy+dy);
            if (ah) jps_card(c, dy>0?JS:JN, ui,cx,cy,cgu,cb,gx,gy);
            if (!jps_pass(c->blk,wi_g,hi_g,cx-1,cy-dy) && jps_pass(c->blk,wi_g,hi_g,cx-1,cy)) {
                jps_card(c,JW,ui,cx,cy,cgu,cb,gx,gy); if (ah) jps_diag(c,jps_ddir(-1,dy),ui,cx,cy,cgu,cb,gx,gy);
            }
            if (!jps_pass(c->blk,wi_g,hi_g,cx+1,cy-dy) && jps_pass(c->blk,wi_g,hi_g,cx+1,cy)) {
                jps_card(c,JE,ui,cx,cy,cgu,cb,gx,gy); if (ah) jps_diag(c,jps_ddir(1,dy),ui,cx,cy,cgu,cb,gx,gy);
            }
        }
    }
    if (!found) return -1;
    c->last_cost = (int64_t)c->g[gi];
    size_t cnt = 0;
    for (int32_t cur = (int32_t)gi; cur >= 0; cur = c->par[cur]) cnt++;
    size_t wi = cnt * 2;
    for (int32_t cur = (int32_t)gi; cur >= 0; cur = c->par[cur]) {
        wi -= 2; out[wi] = (int32_t)((size_t)cur & c->mask); out[wi+1] = (int32_t)((size_t)cur >> c->shift);
    }
    return (int64_t)cnt;
}

/* ==================== 3. SWAR 4-Way Goal Bounding Bake (64x64) ==================== */
#define GB_EMIN 32767
#define GB_EMAX (-32768)
static inline size_t swar_seed(size_t np, uint32_t la, uint32_t bit, uint32_t *seen, uint32_t *cur, uint32_t *own, int32_t *front, size_t fl) {
    if (seen[np] & la) return fl;
    if (cur[np] == 0) front[fl++] = (int32_t)np;
    seen[np] |= la; cur[np] |= bit; own[np] |= bit; return fl;
}
static inline size_t swar_push(size_t np, uint32_t w, const uint32_t *seen, uint32_t *nxt, int32_t *nf, size_t nl) {
    uint32_t fresh = w & ~seen[np];
    if (!fresh) return nl;
    uint32_t prev = nxt[np];
    if (!prev) nf[nl++] = (int32_t)np;
    nxt[np] = prev | fresh; return nl;
}
static int16_t *bake_grid4_swar(size_t w, size_t h, const uint8_t *blk) {
    size_t total = w * h, stride = w + 2, ps = stride * (h + 2);
    uint32_t *bs = malloc(ps * 4);
    for (size_t i = 0; i < ps; i++) bs[i] = 0xffffffffu;
    for (size_t y = 0; y < h; y++) for (size_t x = 0; x < w; x++) if (!blk[y*w+x]) bs[(y+1)*stride+(x+1)] = 0;
    int32_t *so = malloc(total * 4), *sp = malloc(total * 4); size_t sc = 0;
    for (size_t ty = 0; ty < h; ty += 4) for (size_t tx = 0; tx < w; tx += 4)
        for (size_t par = 0; par < 2; par++)
            for (size_t y = ty; y < ty + 4 && y < h; y++)
                for (size_t x = tx; x < tx + 4 && x < w; x++)
                    if (((x + y) & 1) == par && !blk[y*w+x]) { so[sc] = (int32_t)(y*w+x); sp[sc] = (int32_t)((y+1)*stride+(x+1)); sc++; }
    uint32_t *seen = malloc(ps*4), *cur = calloc(ps,4), *nxt = calloc(ps,4), *own = malloc(ps*4);
    int32_t *fa = malloc(ps*4), *fb = malloc(ps*4);
    size_t blen = total * 16;
    int16_t *bounds = malloc(blen * 2);
    for (size_t i = 0; i < blen; i += 4) { bounds[i]=GB_EMIN; bounds[i+1]=GB_EMAX; bounds[i+2]=GB_EMIN; bounds[i+3]=GB_EMAX; }
    int16_t mnx[32], mxx[32], mny[32], mxy[32];
    for (size_t bstart = 0; bstart < sc; bstart += 8) {
        size_t bl = sc - bstart < 8 ? sc - bstart : 8;
        memcpy(seen, bs, ps * 4); memset(own, 0, ps * 4);
        for (int i = 0; i < 32; i++) { mnx[i]=GB_EMIN; mxx[i]=GB_EMAX; mny[i]=GB_EMIN; mxy[i]=GB_EMAX; }
        size_t fl = 0;
        for (size_t j = 0; j < bl; j++) {
            size_t s = (size_t)sp[bstart + j];
            uint32_t sh = (uint32_t)(j << 2), la = 0xfu << sh;
            seen[s] |= la;
            fl = swar_seed(s+1, la, 1u<<sh, seen, cur, own, fa, fl);
            fl = swar_seed(s+stride, la, 2u<<sh, seen, cur, own, fa, fl);
            fl = swar_seed(s-1, la, 4u<<sh, seen, cur, own, fa, fl);
            fl = swar_seed(s-stride, la, 8u<<sh, seen, cur, own, fa, fl);
        }
        int use_a = 1;
        while (fl > 0) {
            size_t nl = 0;
            int32_t *cf = use_a ? fa : fb, *nf = use_a ? fb : fa;
            for (size_t i = 0; i < fl; i++) {
                size_t p = (size_t)cf[i]; uint32_t wv = cur[p]; cur[p] = 0;
                nl = swar_push(p+1, wv, seen, nxt, nf, nl);
                nl = swar_push(p+stride, wv, seen, nxt, nf, nl);
                nl = swar_push(p-1, wv, seen, nxt, nf, nl);
                nl = swar_push(p-stride, wv, seen, nxt, nf, nl);
            }
            for (size_t i = 0; i < nl; i++) {
                size_t p = (size_t)nf[i]; uint32_t fr = nxt[p]; nxt[p] = 0;
                uint32_t m1 = fr | ((fr & 0x77777777u) << 1);
                uint32_t m2 = m1 | ((m1 & 0x33333333u) << 2);
                uint32_t win = m2 & ~((m2 & 0x77777777u) << 1);
                seen[p] |= (((m2 & 0x88888888u) >> 3) * 15u);
                cur[p] = win; own[p] |= win;
            }
            use_a = !use_a; fl = nl;
        }
        for (size_t y = 0; y < h; y++) {
            size_t rp = (y + 1) * stride + 1; uint32_t rm = 0;
            for (size_t x = 0; x < w; x++) {
                uint32_t fr = own[rp + x] & ~rm; if (!fr) continue;
                rm |= fr; int16_t xv = (int16_t)x;
                while (fr) { int b = __builtin_ctz(fr); if (xv < mnx[b]) mnx[b] = xv; fr &= fr - 1; }
            }
            if (rm) {
                int16_t yv = (int16_t)y; uint32_t ry = rm;
                while (ry) { int b = __builtin_ctz(ry); if (yv < mny[b]) mny[b] = yv; mxy[b] = yv; ry &= ry - 1; }
                for (size_t rx = w; rx > 0 && rm; ) {
                    rx--; uint32_t hit = own[rp + rx] & rm; if (!hit) continue;
                    rm ^= hit; int16_t xv = (int16_t)rx;
                    while (hit) { int b = __builtin_ctz(hit); if (xv > mxx[b]) mxx[b] = xv; hit &= hit - 1; }
                }
            }
        }
        for (size_t j = 0; j < bl; j++) {
            size_t base = (size_t)so[bstart + j] * 4, sh = j * 4;
            for (size_t d = 0; d < 4; d++) {
                size_t sl = (base + d) << 2, b = sh + d;
                bounds[sl]=mnx[b]; bounds[sl+1]=mxx[b]; bounds[sl+2]=mny[b]; bounds[sl+3]=mxy[b];
            }
        }
    }
    free(bs); free(so); free(sp); free(seen); free(cur); free(nxt); free(own); free(fa); free(fb);
    return bounds;
}

/* ==================== 4. Multi-Level Louvain Modularity ==================== */
typedef struct { size_t n, m; uint32_t *off, *nbr; double *wts, *loops; } UCsr;
static void ucsr_free(UCsr *g) { free(g->off); free(g->nbr); free(g->wts); free(g->loops); }
static UCsr build_ucsr(size_t n, const uint32_t *src, const uint32_t *dst, const double *w, size_t m) {
    uint32_t *deg = calloc(n, 4); double *loops = calloc(n, 8);
    for (size_t e = 0; e < m; e++) {
        uint32_t u = src[e], v = dst[e];
        if (u == v) loops[u] += w[e]; else { deg[u]++; deg[v]++; }
    }
    uint32_t *off = malloc((n + 1) * 4), sum = 0;
    for (size_t i = 0; i < n; i++) { off[i] = sum; sum += deg[i]; }
    off[n] = sum;
    uint32_t *nbr = malloc(sum * 4), *cur = malloc(n * 4); double *ow = malloc(sum * 8);
    memcpy(cur, off, n * 4);
    for (size_t e = 0; e < m; e++) {
        uint32_t u = src[e], v = dst[e]; if (u == v) continue;
        uint32_t pu = cur[u]++; nbr[pu] = v; ow[pu] = w[e];
        uint32_t pv = cur[v]++; nbr[pv] = u; ow[pv] = w[e];
    }
    free(deg); free(cur);
    return (UCsr){ n, sum, off, nbr, ow, loops };
}
static double louv_mod(const UCsr *g, const int32_t *comm, double res) {
    size_t n = g->n; double *tw = calloc(n, 8), *iw = calloc(n, 8), two_m = 0.0;
    for (size_t u = 0; u < n; u++) {
        int32_t cu = comm[u]; double l2 = g->loops[u] * 2.0, deg = l2; iw[cu] += l2;
        for (uint32_t e = g->off[u]; e < g->off[u+1]; e++) {
            double w = g->wts[e]; deg += w; if (comm[g->nbr[e]] == cu) iw[cu] += w;
        }
        tw[cu] += deg; two_m += deg;
    }
    double q = 0.0;
    if (two_m > 0.0) {
        double inv = 1.0 / two_m;
        for (size_t c = 0; c < n; c++) if (tw[c] > 0.0) { double sh = tw[c] * inv; q += iw[c] * inv - res * sh * sh; }
    }
    free(tw); free(iw); return q;
}
static size_t compact_comm(int32_t *comm, size_t n) {
    int32_t *rm = malloc(n * 4), nid = 0;
    for (size_t i = 0; i < n; i++) rm[i] = -1;
    for (size_t i = 0; i < n; i++) {
        int32_t c = comm[i];
        if (rm[c] >= 0) comm[i] = rm[c]; else { rm[c] = nid; comm[i] = nid++; }
    }
    free(rm); return (size_t)nid;
}
static int louv_level(const UCsr *g, double res, int32_t *comm) {
    size_t n = g->n;
    double *nw = malloc(n*8), *tw = malloc(n*8), *sc = calloc(n, 8), two_m = 0.0;
    int32_t *tv = malloc(n*4), *qv = malloc(n*4); uint8_t *iq = malloc(n);
    for (size_t u = 0; u < n; u++) {
        comm[u] = (int32_t)u; qv[u] = (int32_t)u; iq[u] = 1;
        double ws = g->loops[u] * 2.0;
        for (uint32_t e = g->off[u]; e < g->off[u+1]; e++) ws += g->wts[e];
        nw[u] = ws; tw[u] = ws; two_m += ws;
    }
    if (two_m <= 0.0) { free(nw); free(tw); free(sc); free(tv); free(qv); free(iq); return 0; }
    double r2m = res / two_m;
    size_t qh = 0, qt = n, pops = 0, mp = n * 32; int moved = 0;
    while (qh < qt && pops < mp) {
        size_t u = (size_t)qv[qh % n]; qh++; iq[u] = 0; pops++;
        size_t co = (size_t)comm[u]; double ku = nw[u]; tw[co] -= ku;
        size_t tl = 0;
        for (uint32_t e = g->off[u]; e < g->off[u+1]; e++) {
            int32_t ci = comm[g->nbr[e]];
            if (sc[ci] == 0.0) tv[tl++] = ci;
            sc[ci] += g->wts[e];
        }
        double fac = ku * r2m, bg = sc[co] - fac * tw[co]; size_t bc = co;
        for (size_t t = 0; t < tl; t++) {
            size_t c = (size_t)tv[t]; double gn = sc[c] - fac * tw[c];
            if (gn > bg + 1e-12) { bg = gn; bc = c; }
        }
        for (size_t t = 0; t < tl; t++) sc[tv[t]] = 0.0;
        tw[bc] += ku;
        if (bc != co) {
            int32_t bci = (int32_t)bc; comm[u] = bci; moved = 1;
            for (uint32_t e = g->off[u]; e < g->off[u+1]; e++) {
                size_t v = g->nbr[e];
                if (comm[v] != bci && !iq[v]) { iq[v] = 1; qv[qt % n] = (int32_t)v; qt++; }
            }
        }
    }
    free(nw); free(tw); free(sc); free(tv); free(qv); free(iq); return moved;
}
static UCsr louv_coarse(const UCsr *g, const int32_t *comm, size_t cc) {
    size_t n = g->n;
    int32_t *mh = malloc(cc*4), *mn = malloc(n*4), *tv = malloc(cc*4);
    for (size_t i = 0; i < cc; i++) mh[i] = -1;
    for (size_t u = 0; u < n; u++) { int32_t c = comm[u]; mn[u] = mh[c]; mh[c] = (int32_t)u; }
    double *loops = calloc(cc, 8), *sc = calloc(cc, 8);
    uint32_t *off = malloc((cc + 1) * 4);
    size_t cap = g->m > 64 ? g->m : 64, len = 0;
    uint32_t *on = malloc(cap * 4); double *ow = malloc(cap * 8);
    for (size_t c = 0; c < cc; c++) {
        off[c] = (uint32_t)len; size_t tl = 0;
        for (int32_t ui = mh[c]; ui >= 0; ui = mn[ui]) {
            loops[c] += g->loops[ui];
            for (uint32_t e = g->off[ui]; e < g->off[ui+1]; e++) {
                int32_t cv = comm[g->nbr[e]]; double w = g->wts[e];
                if ((size_t)cv == c) loops[c] += w * 0.5;
                else { if (sc[cv] == 0.0) tv[tl++] = cv; sc[cv] += w; }
            }
        }
        if (len + tl > cap) { while (len + tl > cap) cap *= 2; on = realloc(on, cap*4); ow = realloc(ow, cap*8); }
        for (size_t t = 0; t < tl; t++) { int32_t cv = tv[t]; on[len] = (uint32_t)cv; ow[len] = sc[cv]; sc[cv] = 0.0; len++; }
    }
    off[cc] = (uint32_t)len;
    free(mh); free(mn); free(tv); free(sc);
    return (UCsr){ cc, len, off, on, ow, loops };
}
static int32_t *run_louvain(const UCsr *g, size_t *out_cnt, double *out_q) {
    size_t n = g->n; int32_t *oc = malloc(n*4), *lc0 = malloc(n*4);
    for (size_t i = 0; i < n; i++) oc[i] = (int32_t)i;
    double cur_q = louv_mod(g, oc, 1.0);
    if (!louv_level(g, 1.0, lc0)) { *out_cnt = n; *out_q = cur_q; free(lc0); return oc; }
    size_t c0 = compact_comm(lc0, n); double q0 = louv_mod(g, lc0, 1.0);
    if (q0 - cur_q < 1e-6) { *out_cnt = n; *out_q = cur_q; free(lc0); return oc; }
    free(oc); oc = lc0; cur_q = q0; size_t cc = c0, lv = 1;
    if (cc > 1 && cc < n) {
        UCsr cg = louv_coarse(g, oc, cc);
        while (lv < 16 && cg.n > 1) {
            int32_t *lc = malloc(cg.n * 4);
            if (!louv_level(&cg, 1.0, lc)) { free(lc); break; }
            size_t cnt = compact_comm(lc, cg.n); double nq = louv_mod(&cg, lc, 1.0);
            if (nq - cur_q < 1e-6) { free(lc); break; }
            for (size_t i = 0; i < n; i++) oc[i] = lc[oc[i]];
            cur_q = nq; cc = cnt; lv++;
            if (cnt >= cg.n || cnt <= 1) { free(lc); break; }
            UCsr ng = louv_coarse(&cg, lc, cnt); free(lc); ucsr_free(&cg); cg = ng;
        }
        ucsr_free(&cg);
    }
    *out_cnt = cc; *out_q = cur_q;
    return oc;
}

/* ==================== 5. Adaptive Shewchuk Delaunay Triangulation ==================== */
static const double S_EPS = 1.1102230246251565e-16;
static const double S_SPLIT = 134217729.0;
static inline void two_sum(double a, double b, double *x, double *y) {
    double s = a + b, bv = s - a; *x = s; *y = (a - (s - bv)) + (b - bv);
}
static inline void two_diff(double a, double b, double *x, double *y) {
    double s = a - b, bv = a - s; *x = s; *y = (a - (s + bv)) + (bv - b);
}
static inline void two_prod(double a, double b, double *x, double *y) {
    double p = a * b;
    double ca = S_SPLIT * a, ah = ca - (ca - a), al = a - ah;
    double cb = S_SPLIT * b, bh = cb - (cb - b), bl = b - bh;
    *x = p; *y = al * bl - (((p - ah * bh) - al * bh) - ah * bl);
}
static int sum_exp(int elen, const double *e, int flen, const double *f, double *h) {
    double Q, Qnew, hh, en = e[0], fn = f[0]; int ei = 0, fi = 0, hi = 0;
    if ((fn > en) == (fn > -en)) { Q = en; en = ++ei < elen ? e[ei] : 0.0; }
    else { Q = fn; fn = ++fi < flen ? f[fi] : 0.0; }
    if (ei < elen && fi < flen) {
        if ((fn > en) == (fn > -en)) { two_sum(en, Q, &Qnew, &hh); en = ++ei < elen ? e[ei] : 0.0; }
        else { two_sum(fn, Q, &Qnew, &hh); fn = ++fi < flen ? f[fi] : 0.0; }
        Q = Qnew; if (hh != 0.0) h[hi++] = hh;
        while (ei < elen && fi < flen) {
            if ((fn > en) == (fn > -en)) { two_sum(Q, en, &Qnew, &hh); en = ++ei < elen ? e[ei] : 0.0; }
            else { two_sum(Q, fn, &Qnew, &hh); fn = ++fi < flen ? f[fi] : 0.0; }
            Q = Qnew; if (hh != 0.0) h[hi++] = hh;
        }
    }
    while (ei < elen) { two_sum(Q, en, &Qnew, &hh); en = ++ei < elen ? e[ei] : 0.0; Q = Qnew; if (hh != 0.0) h[hi++] = hh; }
    while (fi < flen) { two_sum(Q, fn, &Qnew, &hh); fn = ++fi < flen ? f[fi] : 0.0; Q = Qnew; if (hh != 0.0) h[hi++] = hh; }
    if (Q != 0.0 || hi == 0) h[hi++] = Q;
    return hi;
}
static int scale_exp(int elen, const double *e, double b, double *h) {
    double Q, sum, p1, p0, hh; int hi = 0;
    two_prod(e[0], b, &Q, &hh); if (hh != 0.0) h[hi++] = hh;
    for (int i = 1; i < elen; i++) {
        two_prod(e[i], b, &p1, &p0);
        two_sum(Q, p0, &sum, &hh); if (hh != 0.0) h[hi++] = hh;
        two_sum(p1, sum, &Q, &hh); if (hh != 0.0) h[hi++] = hh;
    }
    if (Q != 0.0 || hi == 0) h[hi++] = Q;
    return hi;
}
static double exp_est(int n, const double *e) { double s = e[0]; for (int i = 1; i < n; i++) s += e[i]; return s; }
static void two_two_diff(double a1, double a0, double b1, double b0, double r[4]) {
    double x, y, i, j, k;
    two_diff(a0, b0, &i, &r[0]); two_sum(a1, i, &j, &y); two_diff(j, b1, &x, &k);
    two_sum(y, k, &r[2], &r[1]); r[3] = x;
}
static double orient2d_exact(double ax, double ay, double bx, double by, double cx, double cy) {
    double p1, p0, q1, q0, a[4], b[4], c[4], ab[8], d[12];
    two_prod(ax, by, &p1, &p0); two_prod(ax, cy, &q1, &q0); two_two_diff(p1, p0, q1, q0, a);
    two_prod(bx, cy, &p1, &p0); two_prod(bx, ay, &q1, &q0); two_two_diff(p1, p0, q1, q0, b);
    two_prod(cx, ay, &p1, &p0); two_prod(cx, by, &q1, &q0); two_two_diff(p1, p0, q1, q0, c);
    int abl = sum_exp(4, a, 4, b, ab);
    int dl = sum_exp(abl, ab, 4, c, d);
    return d[dl - 1];
}
static inline double orient2d(double ax, double ay, double bx, double by, double cx, double cy) {
    double dl = (ax - cx) * (by - cy), dr = (ay - cy) * (bx - cx), det = dl - dr;
    double ds = fabs(dl) + fabs(dr);
    if (fabs(det) >= (3.0 + 16.0 * S_EPS) * S_EPS * ds) return det;
    return orient2d_exact(ax, ay, bx, by, cx, cy);
}
static double incircle_exact(double ax, double ay, double bx, double by, double cx, double cy, double dx, double dy) {
    double p1, p0, q1, q0, ab[4], bc[4], cd[4], da[4], ac[4], bd[4];
    two_prod(ax,by,&p1,&p0); two_prod(bx,ay,&q1,&q0); two_two_diff(p1,p0,q1,q0,ab);
    two_prod(bx,cy,&p1,&p0); two_prod(cx,by,&q1,&q0); two_two_diff(p1,p0,q1,q0,bc);
    two_prod(cx,dy,&p1,&p0); two_prod(dx,cy,&q1,&q0); two_two_diff(p1,p0,q1,q0,cd);
    two_prod(dx,ay,&p1,&p0); two_prod(ax,dy,&q1,&q0); two_two_diff(p1,p0,q1,q0,da);
    two_prod(ax,cy,&p1,&p0); two_prod(cx,ay,&q1,&q0); two_two_diff(p1,p0,q1,q0,ac);
    two_prod(bx,dy,&p1,&p0); two_prod(dx,by,&q1,&q0); two_two_diff(p1,p0,q1,q0,bd);
    double t1[8], cda[12], dab[12], abc[12], bcd[12], t16[16], t32a[32], t32b[32], adet[64], bdet[64], cdet[64], ddet[64], ab2[128], cd2[128], fin[256];
    int l1 = sum_exp(4,cd,4,da,t1); int cdal = sum_exp(l1,t1,4,ac,cda);
    l1 = sum_exp(4,da,4,ab,t1); int dabl = sum_exp(l1,t1,4,bd,dab);
    for (int i=0;i<4;i++) { ac[i]=-ac[i]; bd[i]=-bd[i]; }
    l1 = sum_exp(4,ab,4,bc,t1); int abcl = sum_exp(l1,t1,4,ac,abc);
    l1 = sum_exp(4,bc,4,cd,t1); int bcdl = sum_exp(l1,t1,4,bd,bcd);
    int la = sum_exp(scale_exp(scale_exp(bcdl,bcd,ax,t16),t16,ax,t32a), t32a, scale_exp(scale_exp(bcdl,bcd,ay,t16),t16,ay,t32b), t32b, adet);
    int lb = sum_exp(scale_exp(scale_exp(cdal,cda,-bx,t16),t16,bx,t32a), t32a, scale_exp(scale_exp(cdal,cda,-by,t16),t16,by,t32b), t32b, bdet);
    int lc = sum_exp(scale_exp(scale_exp(dabl,dab,cx,t16),t16,cx,t32a), t32a, scale_exp(scale_exp(dabl,dab,cy,t16),t16,cy,t32b), t32b, cdet);
    int ld = sum_exp(scale_exp(scale_exp(abcl,abc,-dx,t16),t16,dx,t32a), t32a, scale_exp(scale_exp(abcl,abc,-dy,t16),t16,dy,t32b), t32b, ddet);
    int fl = sum_exp(sum_exp(la,adet,lb,bdet,ab2), ab2, sum_exp(lc,cdet,ld,ddet,cd2), cd2, fin);
    (void)exp_est; return fin[fl - 1];
}
static inline double in_circle2d(double ax, double ay, double bx, double by, double cx, double cy, double px, double py) {
    double dx = ax - px, dy = ay - py, ex = bx - px, ey = by - py, fx = cx - px, fy = cy - py;
    double ap = dx*dx + dy*dy, bp = ex*ex + ey*ey, cp = fx*fx + fy*fy;
    double eycp = ey*cp, bpfy = bp*fy, excp = ex*cp, bpfx = bp*fx, exfy = ex*fy, eyfx = ey*fx;
    double det = dx*(eycp - bpfy) - dy*(excp - bpfx) + ap*(exfy - eyfx);
    double perm = (fabs(eycp)+fabs(bpfy))*fabs(dx) + (fabs(excp)+fabs(bpfx))*fabs(dy) + (fabs(exfy)+fabs(eyfx))*ap;
    if (fabs(det) >= (10.0 + 96.0 * S_EPS) * S_EPS * perm) return det;
    return incircle_exact(ax, ay, bx, by, cx, cy, px, py);
}
static inline size_t d_hash(double dx, double dy, size_t hs, size_t hm) {
    double s = fabs(dx) + fabs(dy); if (s == 0.0) return 0;
    double p = dx / s;
    double pa = (dy >= 0.0 ? 1.0 - p : 3.0 + p) * 0.25;
    double raw = pa * (double)hs;
    return (raw <= 0.0 || !isfinite(raw)) ? 0 : ((size_t)raw & hm);
}
static void legalize(size_t a, const double *restrict coords, uint32_t *restrict tris, int32_t *restrict he, uint32_t *restrict ht, int32_t *estk) {
    size_t sp = 0;
    for (;;) {
        int32_t bi = he[a];
        if (bi == -1) { if (!sp) break; a = (size_t)estk[--sp]; continue; }
        size_t b = (size_t)bi;
        size_t am = a % 3, ap = am == 0 ? a + 2 : a - 1, an = am == 2 ? a - 2 : a + 1;
        size_t bm = b % 3, bp = bm == 0 ? b + 2 : b - 1;
        size_t p0 = tris[ap], pa = tris[a], pb = tris[an], p1 = tris[bp];
        if (in_circle2d(coords[p0*2],coords[p0*2+1],coords[pa*2],coords[pa*2+1],coords[pb*2],coords[pb*2+1],coords[p1*2],coords[p1*2+1]) > 0.0) {
            tris[b] = (uint32_t)p0; tris[a] = (uint32_t)p1;
            int32_t hbp = he[bp], hap = he[ap];
            he[a] = hbp; if (hbp != -1) he[hbp] = (int32_t)a;
            he[b] = hap; if (hap != -1) he[hap] = (int32_t)b;
            he[ap] = (int32_t)bp; he[bp] = (int32_t)ap;
            if (hbp == -1) ht[p1] = (uint32_t)a;
            if (hap == -1) ht[p0] = (uint32_t)b;
            estk[sp++] = (int32_t)(bm == 2 ? b - 2 : b + 1);
        } else {
            if (!sp) break; a = (size_t)estk[--sp];
        }
    }
}
typedef struct { uint32_t *tris; int32_t *he; uint32_t *hull; size_t tlen; size_t hlen; } DelaunayOut;
static DelaunayOut run_delaunay(const double *coords, size_t n) {
    double min_x = INFINITY, min_y = INFINITY, max_x = -INFINITY, max_y = -INFINITY;
    for (size_t i = 0; i < n; i++) {
        double x = coords[i*2], y = coords[i*2+1];
        if (x < min_x) min_x = x; if (y < min_y) min_y = y;
        if (x > max_x) max_x = x; if (y > max_y) max_y = y;
    }
    double mx = min_x*0.5 + max_x*0.5, my = min_y*0.5 + max_y*0.5;
    size_t u0 = 0, u1 = 0, u2 = 0; double md = INFINITY;
    for (size_t i = 0; i < n; i++) { double dx = coords[i*2]-mx, dy = coords[i*2+1]-my, d = dx*dx+dy*dy; if (d < md) { u0 = i; md = d; } }
    double p0x = coords[u0*2], p0y = coords[u0*2+1]; md = INFINITY;
    for (size_t i = 0; i < n; i++) { if (i==u0) continue; double dx = coords[i*2]-p0x, dy = coords[i*2+1]-p0y, d = dx*dx+dy*dy; if (d < md && d > 0.0) { u1 = i; md = d; } }
    double p1x = coords[u1*2], p1y = coords[u1*2+1], dx10 = p1x - p0x, dy10 = p1y - p0y, bl10 = dx10*dx10 + dy10*dy10;
    double mr = INFINITY;
    for (size_t i = 0; i < n; i++) {
        if (i==u0 || i==u1) continue;
        double ix = coords[i*2], iy = coords[i*2+1];
        if (orient2d(p0x,p0y,p1x,p1y,ix,iy) == 0.0) continue;
        double ex = ix - p0x, ey = iy - p0y, cl = ex*ex + ey*ey, det = dx10*ey - dy10*ex;
        if (det == 0.0) continue;
        double d = 0.5 / det, rx = (ey*bl10 - dy10*cl)*d, ry = (dx10*cl - ex*bl10)*d, r = rx*rx + ry*ry;
        if (isfinite(r) && r < mr) { u2 = i; mr = r; }
    }
    double p2x = coords[u2*2], p2y = coords[u2*2+1];
    if (orient2d(p0x,p0y,p1x,p1y,p2x,p2y) < 0.0) {
        size_t t = u1; u1 = u2; u2 = t;
        double tx = p1x; p1x = p2x; p2x = tx; double ty = p1y; p1y = p2y; p2y = ty;
    }
    double cdx = p1x-p0x, cdy = p1y-p0y, cex = p2x-p0x, cey = p2y-p0y;
    double cbl = cdx*cdx+cdy*cdy, ccl = cex*cex+cey*cey, cdet = cdx*cey - cdy*cex;
    double cx = p0x + (cey*cbl - cdy*ccl)*(0.5/cdet), cy = p0y + (cdx*ccl - cex*cbl)*(0.5/cdet);
    double *dists = malloc(n * 8);
    for (size_t i = 0; i < n; i++) { double dx = coords[i*2]-cx, dy = coords[i*2+1]-cy; dists[i] = dx*dx+dy*dy; }
    int32_t *ord = radix_sort_f64_perm(dists, n);
    size_t max_t = 2*n - 5, tcap = max_t * 3;
    size_t rn = (size_t)sqrt((double)n) + 1, hs = 4; while (hs < rn) hs <<= 1; size_t hm = hs - 1;
    uint32_t *hp = calloc(n,4), *hn = calloc(n,4), *ht = calloc(n,4), *tris = malloc(tcap*4);
    int32_t *hh = malloc(hs*4), *he = malloc(tcap*4), *estk = malloc(tcap*4);
    for (size_t i = 0; i < hs; i++) hh[i] = -1;
    for (size_t i = 0; i < tcap; i++) he[i] = -1;
    size_t hstart = u0;
    hn[u0]=(uint32_t)u1; hn[u1]=(uint32_t)u2; hn[u2]=(uint32_t)u0;
    hp[u0]=(uint32_t)u2; hp[u1]=(uint32_t)u0; hp[u2]=(uint32_t)u1;
    ht[u0]=0; ht[u1]=1; ht[u2]=2;
    hh[d_hash(p0x-cx,p0y-cy,hs,hm)]=(int32_t)u0;
    hh[d_hash(p1x-cx,p1y-cy,hs,hm)]=(int32_t)u1;
    hh[d_hash(p2x-cx,p2y-cy,hs,hm)]=(int32_t)u2;
    tris[0]=(uint32_t)u0; tris[1]=(uint32_t)u1; tris[2]=(uint32_t)u2;
    size_t tlen = 3; double prev_x = NAN, prev_y = NAN;
    for (size_t k = 0; k < n; k++) {
        size_t i = (size_t)ord[k]; if (i==u0||i==u1||i==u2) continue;
        double px = coords[i*2], py = coords[i*2+1];
        if (px == prev_x && py == prev_y) continue;
        prev_x = px; prev_y = py;
        size_t key = d_hash(px-cx, py-cy, hs, hm); int64_t si = -1;
        for (size_t j = 0; j < hs; j++) {
            int32_t cand = hh[(key + j) & hm];
            if (cand != -1 && (uint32_t)cand != hn[cand]) { si = cand; break; }
        }
        size_t st = si < 0 ? hstart : (size_t)si, e0 = hp[st], e = e0, q;
        int ok = 1;
        for (;;) {
            q = hn[e];
            if (orient2d(px,py,coords[e*2],coords[e*2+1],coords[q*2],coords[q*2+1]) < 0.0) break;
            e = q; if (q == e0) { ok = 0; break; }
        }
        if (!ok) continue;
        size_t t = tlen; tris[t]=(uint32_t)e; tris[t+1]=(uint32_t)i; tris[t+2]=(uint32_t)q; tlen += 3;
        int32_t hte = (int32_t)ht[e]; he[t]=-1; he[t+1]=-1; he[t+2]=hte;
        if (hte != -1) he[hte] = (int32_t)(t+2);
        ht[e]=(uint32_t)t; ht[i]=(uint32_t)(t+1);
        legalize(t+2, coords, tris, he, ht, estk);
        size_t hzs = e, hze = q;
        for (;;) {
            size_t nxt = hn[hze];
            if (orient2d(px,py,coords[hze*2],coords[hze*2+1],coords[nxt*2],coords[nxt*2+1]) >= 0.0) break;
            t = tlen; tris[t]=(uint32_t)hze; tris[t+1]=(uint32_t)i; tris[t+2]=(uint32_t)nxt; tlen += 3;
            int32_t hti = (int32_t)ht[i], htn = (int32_t)ht[hze];
            he[t]=hti; if (hti!=-1) he[hti]=(int32_t)t;
            he[t+1]=-1; he[t+2]=htn; if (htn!=-1) he[htn]=(int32_t)(t+2);
            ht[i]=(uint32_t)(t+1); legalize(t+2, coords, tris, he, ht, estk);
            hn[hze]=(uint32_t)hze; hze = nxt;
        }
        if (e == e0) {
            for (;;) {
                size_t prv = hp[hzs];
                if (orient2d(px,py,coords[prv*2],coords[prv*2+1],coords[hzs*2],coords[hzs*2+1]) >= 0.0) break;
                t = tlen; tris[t]=(uint32_t)prv; tris[t+1]=(uint32_t)i; tris[t+2]=(uint32_t)hzs; tlen += 3;
                int32_t hts = (int32_t)ht[hzs], htp = (int32_t)ht[prv];
                he[t]=-1; he[t+1]=hts; if (hts!=-1) he[hts]=(int32_t)(t+1);
                he[t+2]=htp; if (htp!=-1) he[htp]=(int32_t)(t+2);
                ht[prv]=(uint32_t)t; legalize(t+2, coords, tris, he, ht, estk);
                hn[hzs]=(uint32_t)hzs; hzs = prv;
            }
        }
        hstart = hzs; hp[i]=(uint32_t)hzs; hn[hzs]=(uint32_t)i; hn[i]=(uint32_t)hze; hp[hze]=(uint32_t)i;
        hh[key]=(int32_t)i; hh[d_hash(coords[hzs*2]-cx,coords[hzs*2+1]-cy,hs,hm)]=(int32_t)hzs;
    }
    size_t hlen = 1; for (size_t ce = hn[hstart]; ce != hstart; ce = hn[ce]) hlen++;
    uint32_t *hull = malloc(hlen * 4);
    size_t ce = hstart;
    for (size_t i = 0; i < hlen; i++) { hull[i] = (uint32_t)ce; ce = hn[ce]; }
    free(dists); free(ord); free(hp); free(hn); free(ht); free(hh); free(estk);
    DelaunayOut out = { tris, he, hull, tlen, hlen };
    return out;
}

static void emit(const char *mode, uint64_t *s, size_t reps, uint64_t chk) {
    qsort(s, reps, 8, cmp_u64);
    printf("{\"lang\":\"c\",\"mode\":\"%s\",\"median_ns\":%llu,\"p95_ns\":%llu,\"p99_ns\":%llu,\"checksum\":%llu}\n",
           mode, (unsigned long long)s[reps/2], (unsigned long long)s[((reps-1)*95)/100],
           (unsigned long long)s[((reps-1)*99)/100], (unsigned long long)chk);
}

int main(int argc, char **argv) {
    const char *mode = "grid-edt"; size_t reps = 1;
    for (int i = 1; i + 1 < argc; i += 2) {
        if (!strcmp(argv[i], "--mode")) mode = argv[i+1];
        else if (!strcmp(argv[i], "--reps")) reps = strtoull(argv[i+1], NULL, 10);
    }
    if (reps == 0) reps = 1;
    uint64_t *samples = malloc(reps * 8), chk = 0;

    if (!strcmp(mode, "grid-edt")) {
        size_t w = 256, h = 256, n = w * h; uint8_t *blk = calloc(n, 1); Prng rng = prng_new(SEED);
        for (size_t i = 0; i < n; i++) if (prng_int(&rng, 7) == 0) blk[i] = 1;
        double *warm = edt_2d_sq(blk, w, h);
        chk = fnv_mix(FNV0, n);
        for (size_t i = 0; i < n; i++) chk = fnv_mix(chk, f64_bits(warm[i]));
        free(warm);
        volatile uint64_t sink = 0;
        for (size_t r = 0; r < reps; r++) {
            uint64_t t0 = now_ns(); double *o = edt_2d_sq(blk, w, h); samples[r] = now_ns() - t0; sink += f64_bits(o[n / 2]); free(o);
        }
        (void)sink; emit(mode, samples, reps, chk); return 0;
    }

    if (!strcmp(mode, "jps-plus-open") || !strcmp(mode, "jps-plus-maze")) {
        size_t w = 256, h = 256, n = w * h; uint8_t *blk = calloc(n, 1);
        if (!strcmp(mode, "jps-plus-maze")) {
            for (size_t y = 0; y < h-16; y++) blk[y*w+64] = 1;
            for (size_t y = 16; y < h; y++) blk[y*w+128] = 1;
            for (size_t y = 0; y < h-16; y++) blk[y*w+192] = 1;
        }
        JpsCtx ctx = { w, h, n, w - 1, (size_t)__builtin_ctzll(w), blk, bake_jps_table(w, h, blk), calloc(n,4), calloc(n,4), calloc(n,4), malloc(n*4), rh_new(512), 0, -1 };
        int32_t *out = malloc(n * 2 * 4);
        int64_t cnt = jps_find(&ctx, 0, 0, 255, 255, out);
        chk = fnv_mix(fnv_mix(FNV0, (uint64_t)cnt), (uint64_t)ctx.last_cost);
        for (int64_t i = 0; i < cnt * 2; i++) chk = fnv_mix(chk, (uint64_t)(uint32_t)out[i]);
        volatile int64_t sink = 0;
        for (size_t r = 0; r < reps; r++) {
            int64_t acc = 0;
            uint64_t t0 = now_ns();
            for (int k = 0; k < 1000; k++) acc += jps_find(&ctx, 0, 0, 255, 255, out);
            samples[r] = now_ns() - t0;
            sink += acc;
        }
        (void)sink; emit(mode, samples, reps, chk); return 0;
    }

    if (!strcmp(mode, "goal-bounds-bake64")) {
        size_t w = 64, h = 64, n = w * h; uint8_t *blk = calloc(n, 1);
        for (size_t y = 0; y < 54; y++) blk[y*w+16] = 1;
        for (size_t y = 10; y < 64; y++) blk[y*w+32] = 1;
        for (size_t y = 0; y < 54; y++) blk[y*w+48] = 1;
        int16_t *warm = bake_grid4_swar(w, h, blk); size_t blen = n * 16;
        chk = fnv_mix(FNV0, blen);
        for (size_t i = 0; i < blen; i++) chk = fnv_mix(chk, (uint64_t)(uint16_t)warm[i]);
        free(warm);
        volatile uint64_t sink = 0;
        for (size_t r = 0; r < reps; r++) {
            uint64_t t0 = now_ns(); int16_t *b = bake_grid4_swar(w, h, blk); samples[r] = now_ns() - t0; sink += (uint64_t)(uint16_t)b[0]; free(b);
        }
        (void)sink; emit(mode, samples, reps, chk); return 0;
    }

    if (!strcmp(mode, "louvain")) {
        size_t n = 2000; Prng rng = prng_new(SEED);
        uint32_t *src = malloc(30000*4), *dst = malloc(30000*4); double *wts = malloc(30000*8); size_t m = 0;
        for (size_t cl = 0; cl < 20; cl++) {
            size_t base = cl * 100;
            for (size_t u = 0; u < 100; u++) for (int k = 0; k < 12; k++) {
                size_t v = prng_int(&rng, 100);
                if (u != v) { src[m]=(uint32_t)(base+u); dst[m]=(uint32_t)(base+v); wts[m]=2.0; m++; }
            }
        }
        for (int k = 0; k < 1000; k++) {
            uint32_t u = prng_int(&rng, (uint32_t)n), v = prng_int(&rng, (uint32_t)n);
            if (u != v) { src[m]=u; dst[m]=v; wts[m]=0.25; m++; }
        }
        UCsr g = build_ucsr(n, src, dst, wts, m);
        size_t wc = 0; double wq = 0.0; int32_t *wcomm = run_louvain(&g, &wc, &wq);
        chk = fnv_mix(fnv_mix(FNV0, wc), (uint64_t)(wq * 10000.0 + 0.5));
        for (size_t i = 0; i < n; i++) chk = fnv_mix(chk, (uint64_t)(uint32_t)wcomm[i]);
        free(wcomm);
        volatile size_t sink = 0;
        for (size_t r = 0; r < reps; r++) {
            uint64_t t0 = now_ns(); size_t c = 0; double q = 0.0; int32_t *cm = run_louvain(&g, &c, &q); samples[r] = now_ns() - t0; sink += c ^ (size_t)(uint32_t)cm[n/2]; free(cm);
        }
        (void)sink; emit(mode, samples, reps, chk); return 0;
    }

    size_t n = 50000; Prng rng = prng_new(SEED);
    double *coords = malloc(n * 2 * 8);
    for (size_t i = 0; i < n * 2; i++) coords[i] = prng_float(&rng) * 10000.0;
    DelaunayOut warm = run_delaunay(coords, n);
    chk = fnv_mix(fnv_mix(FNV0, warm.tlen), warm.hlen);
    for (size_t i = 0; i < warm.tlen; i++) chk = fnv_mix(chk, warm.tris[i]);
    for (size_t i = 0; i < warm.hlen; i++) chk = fnv_mix(chk, warm.hull[i]);
    free(warm.tris); free(warm.he); free(warm.hull);
    volatile uint64_t sink = 0;
    for (size_t r = 0; r < reps; r++) {
        uint64_t t0 = now_ns();
        DelaunayOut res = run_delaunay(coords, n);
        samples[r] = now_ns() - t0;
        sink ^= res.tlen ^ res.hlen;
        free(res.tris); free(res.he); free(res.hull);
    }
    (void)sink; emit("delaunay", samples, reps, chk); return 0;
}
