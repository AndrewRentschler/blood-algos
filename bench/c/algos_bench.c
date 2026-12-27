#include <math.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

#define SEED 0x71c9208du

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

typedef struct { double *prios; int32_t *keys; size_t len, cap; } MinHeap4;
static MinHeap4 mh_new(size_t cap) {
    if (cap < 16) cap = 16;
    MinHeap4 h = { malloc(cap * 8), malloc(cap * 4), 0, cap };
    return h;
}
static inline void mh_push(MinHeap4 *h, int32_t key, double prio) {
    if (h->len >= h->cap) { h->cap *= 2; h->prios = realloc(h->prios, h->cap * 8); h->keys = realloc(h->keys, h->cap * 4); }
    size_t s = h->len++;
    while (s > 0) {
        size_t p = (s - 1) >> 2;
        if (prio >= h->prios[p]) break;
        h->keys[s] = h->keys[p]; h->prios[s] = h->prios[p]; s = p;
    }
    h->keys[s] = key; h->prios[s] = prio;
}
static inline int32_t mh_pop(MinHeap4 *h) {
    int32_t top = h->keys[0];
    size_t n = --h->len;
    if (n > 0) {
        int32_t k = h->keys[n]; double p = h->prios[n];
        size_t pos = 0, full = n >= 5 ? (n - 1) >> 2 : 0;
        while (pos < full) {
            size_t c0 = (pos << 2) + 1;
            if (c0 + 3 >= n) break;
            size_t a = c0 + (h->prios[c0+1] < h->prios[c0]);
            size_t b = c0 + 2 + (h->prios[c0+3] < h->prios[c0+2]);
            size_t ch = h->prios[b] < h->prios[a] ? b : a;
            if (p <= h->prios[ch]) { h->keys[pos] = k; h->prios[pos] = p; return top; }
            h->keys[pos] = h->keys[ch]; h->prios[pos] = h->prios[ch]; pos = ch;
        }
        size_t c0 = (pos << 2) + 1;
        if (c0 < n) {
            size_t best = c0; double bp = h->prios[c0];
            for (size_t i = 1; i < 4 && c0 + i < n; i++) if (h->prios[c0+i] < bp) { best = c0+i; bp = h->prios[best]; }
            if (bp < p) { h->keys[pos] = h->keys[best]; h->prios[pos] = bp; pos = best; }
        }
        h->keys[pos] = k; h->prios[pos] = p;
    }
    return top;
}

static inline uint32_t manhattan(int64_t x0, int64_t y0, int64_t x1, int64_t y1) {
    return (uint32_t)(llabs(x1 - x0) + llabs(y1 - y0));
}

static uint32_t uf_find(int32_t *p, uint32_t x) {
    while ((uint32_t)p[x] != x) { uint32_t gp = (uint32_t)p[p[x]]; p[x] = (int32_t)gp; x = gp; }
    return x;
}
static int uf_union(int32_t *p, uint8_t *rk, size_t *groups, uint32_t a, uint32_t b) {
    uint32_t ra = uf_find(p, a), rb = uf_find(p, b);
    if (ra == rb) return 0;
    if (rk[ra] < rk[rb]) p[ra] = (int32_t)rb;
    else { p[rb] = (int32_t)ra; if (rk[ra] == rk[rb]) rk[ra]++; }
    (*groups)--; return 1;
}

static inline uint32_t f64_hi(double v) {
    uint64_t b; memcpy(&b, &v, 8);
    uint64_t m = (b >> 63) ? ~0ull : 0x8000000000000000ull;
    return (uint32_t)((b ^ m) >> 32);
}
static int32_t *radix_sort_f64(const double *vals, size_t n) {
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

static void emit(const char *mode, uint64_t *s, size_t reps, uint64_t chk) {
    qsort(s, reps, 8, cmp_u64);
    printf("{\"lang\":\"c\",\"mode\":\"%s\",\"median_ns\":%llu,\"p95_ns\":%llu,\"p99_ns\":%llu,\"checksum\":%llu}\n",
           mode, (unsigned long long)s[reps/2], (unsigned long long)s[((reps-1)*95)/100],
           (unsigned long long)s[((reps-1)*99)/100], (unsigned long long)chk);
}

int main(int argc, char **argv) {
    const char *mode = "astar-radix"; size_t reps = 21;
    for (int i = 1; i + 1 < argc; i += 2) {
        if (!strcmp(argv[i], "--mode")) mode = argv[i+1];
        else if (!strcmp(argv[i], "--reps")) reps = strtoull(argv[i+1], NULL, 10);
    }
    if (reps == 0) reps = 1;
    uint64_t *samples = malloc(reps * 8), chk = 0;

    if (!strcmp(mode, "astar-radix") || !strcmp(mode, "astar-heap")) {
        size_t w = 256, h = 256, n = w * h;
        uint8_t *blk = calloc(n, 1);
        for (size_t y = 0; y < h - 16; y++) blk[y*w + 64] = 1;
        for (size_t y = 16; y < h; y++) blk[y*w + 128] = 1;
        for (size_t y = 0; y < h - 16; y++) blk[y*w + 192] = 1;
        uint32_t *g = malloc(n * 4), *seen = calloc(n, 4), *closed = calloc(n, 4), gen = 0;
        int32_t *par = malloc(n * 4), *out = malloc(n * 4);
        RadixHeap rh = rh_new(1024); MinHeap4 mh = mh_new(1024);
        int ur = !strcmp(mode, "astar-radix");
        for (size_t r = 0; r <= reps; r++) {
            uint64_t t0 = now_ns();
            gen++; rh_clear(&rh); mh.len = 0;
            size_t goal = 255 * w + 255;
            seen[0] = gen; g[0] = 0; par[0] = -1;
            if (ur) rh_push(&rh, 0, manhattan(0, 0, 255, 255)); else mh_push(&mh, 0, manhattan(0, 0, 255, 255));
            int found = 0;
            while (ur ? rh.count > 0 : mh.len > 0) {
                size_t u = (size_t)(ur ? rh_pop(&rh) : mh_pop(&mh));
                if (closed[u] == gen) continue;
                closed[u] = gen; if (u == goal) { found = 1; break; }
                size_t ux = u % w, uy = u / w; uint32_t ng = g[u] + 1;
                size_t nb[4]; int nc = 0;
                if (ux + 1 < w) nb[nc++] = u + 1;
                if (ux > 0) nb[nc++] = u - 1;
                if (uy + 1 < h) nb[nc++] = u + w;
                if (uy > 0) nb[nc++] = u - w;
                for (int i = 0; i < nc; i++) {
                    size_t v = nb[i];
                    if (!blk[v] && closed[v] != gen && (seen[v] != gen || ng < g[v])) {
                        seen[v] = gen; g[v] = ng; par[v] = (int32_t)u;
                        uint32_t f = ng + manhattan((int64_t)(v%w), (int64_t)(v/w), 255, 255);
                        if (ur) rh_push(&rh, (int32_t)v, f); else mh_push(&mh, (int32_t)v, (double)f);
                    }
                }
            }
            size_t len = found ? g[goal] + 1 : 0;
            if (found) { size_t wi = len; for (int32_t c = (int32_t)goal; c >= 0 && wi > 0; c = par[c]) out[--wi] = c; }
            uint64_t dt = now_ns() - t0;
            if (r > 0) {
                samples[r-1] = dt;
                if (r == 1) {
                    chk = fnv_mix(0xcbf29ce484222325ull, len);
                    for (size_t k = 0; k < len; k++) chk = fnv_mix(chk, (uint64_t)(uint32_t)out[k]);
                }
            }
        }
        emit(mode, samples, reps, chk); return 0;
    }

    if (!strcmp(mode, "hex-bfs") || !strcmp(mode, "hex-weighted")) {
        int64_t rad = 128; size_t span = (size_t)(rad*2+1), stride = 512, sz = stride * span;
        int32_t *dist = malloc(sz * 4), *cf = malloc(sz * 4), *q = malloc(sz * 4);
        uint32_t *seen = calloc(sz, 4), *costs = malloc(sz * 4), gen = 0;
        uint8_t *blocked = calloc(sz, 1);
        Prng rng = prng_new(SEED);
        for (size_t i = 0; i < sz; i++) costs[i] = 1u + prng_int(&rng, 10u);
        RadixHeap rh = rh_new(1024);
        int is_w = !strcmp(mode, "hex-weighted");
        for (size_t r = 0; r <= reps; r++) {
            uint64_t t0 = now_ns();
            gen++; size_t cnt = 0;
            size_t gidx = ((size_t)rad << 9) | (size_t)rad;
            seen[gidx] = gen; dist[gidx] = 0; cf[gidx] = -1;
            if (!is_w) {
                size_t qh = 0, qt = 1; q[0] = (int32_t)gidx;
                int64_t nrad = -rad;
                while (qh < qt) {
                    size_t idx = (size_t)q[qh++];
                    int64_t cq = (int64_t)(idx & 511) - rad, cr = (int64_t)(idx >> 9) - rad, cqr = cq + cr;
                    int32_t nd = dist[idx] + 1;
                    if (cq < rad && cqr < rad) { size_t ni = idx + 1; if (seen[ni] != gen && !blocked[ni]) { seen[ni]=gen; dist[ni]=nd; cf[ni]=(int32_t)idx; q[qt++]=(int32_t)ni; } }
                    if (cq < rad && cr > nrad) { size_t ni = idx + 1 - stride; if (seen[ni] != gen && !blocked[ni]) { seen[ni]=gen; dist[ni]=nd; cf[ni]=(int32_t)idx; q[qt++]=(int32_t)ni; } }
                    if (cr > nrad && cqr > nrad) { size_t ni = idx - stride; if (seen[ni] != gen && !blocked[ni]) { seen[ni]=gen; dist[ni]=nd; cf[ni]=(int32_t)idx; q[qt++]=(int32_t)ni; } }
                    if (cq > nrad && cqr > nrad) { size_t ni = idx - 1; if (seen[ni] != gen && !blocked[ni]) { seen[ni]=gen; dist[ni]=nd; cf[ni]=(int32_t)idx; q[qt++]=(int32_t)ni; } }
                    if (cq > nrad && cr < rad) { size_t ni = idx + stride - 1; if (seen[ni] != gen && !blocked[ni]) { seen[ni]=gen; dist[ni]=nd; cf[ni]=(int32_t)idx; q[qt++]=(int32_t)ni; } }
                    if (cr < rad && cqr < rad) { size_t ni = idx + stride; if (seen[ni] != gen && !blocked[ni]) { seen[ni]=gen; dist[ni]=nd; cf[ni]=(int32_t)idx; q[qt++]=(int32_t)ni; } }
                }
                cnt = qt;
            } else {
                rh_clear(&rh); rh_push(&rh, (int32_t)gidx, 0);
                int64_t nrad = -rad;
                while (rh.count > 0) {
                    size_t idx = (size_t)rh_pop(&rh); uint32_t cd = rh.min_key;
                    if ((int32_t)cd != dist[idx]) continue;
                    cnt++;
                    int64_t cq = (int64_t)(idx & 511) - rad, cr = (int64_t)(idx >> 9) - rad, cqr = cq + cr;
                    if (cq < rad && cqr < rad) { size_t ni = idx + 1; uint32_t nd = cd + costs[ni]; if (seen[ni] != gen || (int32_t)nd < dist[ni]) { seen[ni]=gen; dist[ni]=(int32_t)nd; cf[ni]=(int32_t)idx; rh_push(&rh,(int32_t)ni,nd); } }
                    if (cq < rad && cr > nrad) { size_t ni = idx + 1 - stride; uint32_t nd = cd + costs[ni]; if (seen[ni] != gen || (int32_t)nd < dist[ni]) { seen[ni]=gen; dist[ni]=(int32_t)nd; cf[ni]=(int32_t)idx; rh_push(&rh,(int32_t)ni,nd); } }
                    if (cr > nrad && cqr > nrad) { size_t ni = idx - stride; uint32_t nd = cd + costs[ni]; if (seen[ni] != gen || (int32_t)nd < dist[ni]) { seen[ni]=gen; dist[ni]=(int32_t)nd; cf[ni]=(int32_t)idx; rh_push(&rh,(int32_t)ni,nd); } }
                    if (cq > nrad && cqr > nrad) { size_t ni = idx - 1; uint32_t nd = cd + costs[ni]; if (seen[ni] != gen || (int32_t)nd < dist[ni]) { seen[ni]=gen; dist[ni]=(int32_t)nd; cf[ni]=(int32_t)idx; rh_push(&rh,(int32_t)ni,nd); } }
                    if (cq > nrad && cr < rad) { size_t ni = idx + stride - 1; uint32_t nd = cd + costs[ni]; if (seen[ni] != gen || (int32_t)nd < dist[ni]) { seen[ni]=gen; dist[ni]=(int32_t)nd; cf[ni]=(int32_t)idx; rh_push(&rh,(int32_t)ni,nd); } }
                    if (cr < rad && cqr < rad) { size_t ni = idx + stride; uint32_t nd = cd + costs[ni]; if (seen[ni] != gen || (int32_t)nd < dist[ni]) { seen[ni]=gen; dist[ni]=(int32_t)nd; cf[ni]=(int32_t)idx; rh_push(&rh,(int32_t)ni,nd); } }
                }
            }
            uint64_t dt = now_ns() - t0;
            if (r > 0) {
                samples[r-1] = dt;
                if (r == 1) {
                    chk = fnv_mix(0xcbf29ce484222325ull, cnt);
                    for (int64_t q = -rad; q <= rad; q++)
                        for (int64_t rc = -rad; rc <= rad; rc++) {
                            int64_t dval = -1;
                            if (llabs(q) <= rad && llabs(rc) <= rad && llabs(-q - rc) <= rad) {
                                size_t ci = ((size_t)(rc + rad) << 9) | (size_t)(q + rad);
                                if (seen[ci] == gen) dval = (int64_t)(uint32_t)dist[ci];
                            }
                            chk = fnv_mix(chk, (uint64_t)dval);
                        }
                }
            }
        }
        emit(mode, samples, reps, chk); return 0;
    }

    if (!strcmp(mode, "union-find")) {
        size_t n = 200000, m = 500000;
        Prng rng = prng_new(SEED);
        uint32_t *ea = malloc(m * 4), *eb = malloc(m * 4);
        for (size_t i = 0; i < m; i++) { ea[i] = prng_int(&rng, (uint32_t)n); eb[i] = prng_int(&rng, (uint32_t)n); }
        int32_t *par = malloc(n * 4); uint8_t *rk = malloc(n);
        for (size_t r = 0; r <= reps; r++) {
            uint64_t t0 = now_ns();
            for (size_t i = 0; i < n; i++) { par[i] = (int32_t)i; rk[i] = 0; }
            size_t groups = n, merges = 0;
            for (size_t i = 0; i < m; i++) merges += (size_t)uf_union(par, rk, &groups, ea[i], eb[i]);
            uint64_t dt = now_ns() - t0;
            if (r > 0) {
                samples[r-1] = dt;
                if (r == 1) {
                    chk = fnv_mix(fnv_mix(0xcbf29ce484222325ull, merges), groups);
                    int32_t *remap = malloc(n * 4);
                    for (size_t i = 0; i < n; i++) remap[i] = -1;
                    int32_t next_cid = 0;
                    for (size_t i = 0; i < n; i++) {
                        uint32_t root = uf_find(par, (uint32_t)i);
                        int32_t cid = remap[root];
                        if (cid < 0) { cid = next_cid++; remap[root] = cid; }
                        chk = fnv_mix(chk, (uint64_t)(uint32_t)cid);
                    }
                    free(remap);
                }
            }
        }
        emit(mode, samples, reps, chk); return 0;
    }

    size_t v = 50000, deg = 5, e = v * deg;
    Prng rng = prng_new(SEED);
    uint32_t *off = malloc((v+1)*4), *tgt = malloc(e*4), *src = malloc(e*4);
    double *wts = malloc(e*8);
    off[0] = 0;
    for (size_t u = 0; u < v; u++) {
        for (size_t j = 0; j < deg; j++) {
            size_t idx = u*deg + j;
            src[idx] = (uint32_t)u; tgt[idx] = prng_int(&rng, (uint32_t)v);
            wts[idx] = (double)(1u + prng_int(&rng, 100u)) * 0.25;
        }
        off[u+1] = (uint32_t)((u+1)*deg);
    }

    if (!strcmp(mode, "tarjan-scc")) {
        for (size_t r = 0; r <= reps; r++) {
            uint64_t t0 = now_ns();
            int32_t *disc = calloc(v, 4), *low = calloc(v, 4), *st = calloc(v, 4), *co = calloc(v, 4);
            uint8_t *os = calloc(v, 1);
            uint32_t *cn = calloc(v, 4), *ce = calloc(v, 4);
            for (size_t i = 0; i < v; i++) { disc[i] = -1; co[i] = -1; }
            int32_t ser = 0; size_t stt = 0, nc = 0;
            for (size_t root = 0; root < v; root++) {
                if (disc[root] != -1) continue;
                disc[root] = low[root] = ser++; st[stt++] = (int32_t)root; os[root] = 1;
                cn[0] = (uint32_t)root; ce[0] = off[root]; size_t ct = 1;
                while (ct > 0) {
                    size_t top = ct - 1; uint32_t u = cn[top], ei = ce[top], ee = off[u+1];
                    if (ei < ee) {
                        ce[top] = ei + 1; uint32_t w = tgt[ei];
                        if (w >= v) continue;
                        if (disc[w] == -1) { disc[w] = low[w] = ser++; st[stt++] = (int32_t)w; os[w] = 1; cn[ct] = w; ce[ct] = off[w]; ct++; }
                        else if (os[w] && disc[w] < low[u]) low[u] = disc[w];
                    } else {
                        ct--;
                        if (low[u] == disc[u]) {
                            int32_t cid = (int32_t)nc++;
                            while (stt > 0) { int32_t x = st[--stt]; os[x] = 0; co[x] = cid; if ((uint32_t)x == u) break; }
                        }
                        if (ct > 0 && low[u] < low[cn[ct-1]]) low[cn[ct-1]] = low[u];
                    }
                }
            }
            free(disc); free(low); free(st); free(os); free(cn); free(ce);
            uint64_t dt = now_ns() - t0;
            if (r > 0) {
                samples[r-1] = dt;
                if (r == 1) {
                    chk = fnv_mix(fnv_mix(0xcbf29ce484222325ull, nc), v);
                    for (size_t i = 0; i < v; i++) chk = fnv_mix(chk, (uint64_t)(uint32_t)co[i]);
                }
            }
            free(co);
        }
        emit(mode, samples, reps, chk); return 0;
    }

    if (!strcmp(mode, "dijkstra")) {
        int32_t heads[65];
        int32_t *prev = malloc(v * 4), *next = malloc(v * 4);
        uint8_t *bkt = malloc(v);
        uint64_t *keys = malloc(v * 8);
        double *dist = malloc(v * 8); int32_t *par = malloc(v * 4);
        for (size_t r = 0; r <= reps; r++) {
            uint64_t t0 = now_ns();
            for (int i = 0; i < 65; i++) heads[i] = -1;
            for (size_t i = 0; i < v; i++) { dist[i] = INFINITY; par[i] = -1; bkt[i] = 255; }
            size_t count = 1; uint64_t min_key = 0, mask_lo = 1ull; uint8_t mask_hi = 0;
            dist[0] = 0.0; keys[0] = 0; prev[0] = -1; next[0] = -1; heads[0] = 0; bkt[0] = 0;
            while (count > 0) {
                if (heads[0] == -1) {
                    size_t b = mask_lo ? (size_t)__builtin_ctzll(mask_lo) : 64;
                    int32_t head = heads[b]; heads[b] = -1;
                    if (b < 64) mask_lo &= ~(1ull << b); else mask_hi = 0;
                    uint64_t mn = ~0ull;
                    for (int32_t s = head; s != -1; s = next[s]) if (keys[s] < mn) mn = keys[s];
                    min_key = mn;
                    for (int32_t s = head; s != -1; ) {
                        int32_t nxt = next[s];
                        uint64_t xr = keys[s] ^ mn;
                        size_t db = xr ? (size_t)(64 - __builtin_clzll(xr)) : 0;
                        int32_t oh = heads[db];
                        prev[s] = -1; next[s] = oh; if (oh != -1) prev[oh] = s;
                        heads[db] = s; bkt[s] = (uint8_t)db;
                        if (db < 64) mask_lo |= 1ull << db; else mask_hi = 1;
                        s = nxt;
                    }
                }
                int32_t ui = heads[0]; uint32_t u = (uint32_t)ui;
                int32_t unxt = next[u]; heads[0] = unxt;
                if (unxt != -1) prev[unxt] = -1; else mask_lo &= ~1ull;
                bkt[u] = 254; count--;
                double du = dist[u];
                for (uint32_t ei = off[u]; ei < off[u+1]; ei++) {
                    uint32_t w = tgt[ei]; if (w >= v || bkt[w] == 254) continue;
                    double nd = du + wts[ei];
                    if (nd < dist[w]) {
                        dist[w] = nd; par[w] = ui;
                        uint64_t nk = 0; if (nd != 0.0) memcpy(&nk, &nd, 8);
                        keys[w] = nk;
                        uint8_t wb = bkt[w];
                        if (wb != 255) {
                            int32_t pw = prev[w], nw = next[w];
                            if (pw != -1) next[pw] = nw; else heads[wb] = nw;
                            if (nw != -1) prev[nw] = pw;
                            if (pw == -1 && nw == -1) { if (wb < 64) mask_lo &= ~(1ull << wb); else mask_hi = 0; }
                        } else count++;
                        uint64_t xr = nk ^ min_key;
                        size_t db = xr ? (size_t)(64 - __builtin_clzll(xr)) : 0;
                        int32_t oh = heads[db];
                        prev[w] = -1; next[w] = oh; if (oh != -1) prev[oh] = (int32_t)w;
                        heads[db] = (int32_t)w; bkt[w] = (uint8_t)db;
                        if (db < 64) mask_lo |= 1ull << db; else mask_hi = 1;
                    }
                }
            }
            (void)mask_hi;
            uint64_t dt = now_ns() - t0;
            if (r > 0) {
                samples[r-1] = dt;
                if (r == 1) {
                    chk = 0xcbf29ce484222325ull;
                    for (size_t i = 0; i < v; i++) {
                        uint64_t bits = 0x7ff0000000000000ull;
                        if (isfinite(dist[i])) memcpy(&bits, &dist[i], 8);
                        chk = fnv_mix(chk, bits);
                    }
                }
            }
        }
        free(prev); free(next); free(bkt); free(keys); free(dist); free(par);
        emit(mode, samples, reps, chk); return 0;
    }

    for (size_t r = 0; r <= reps; r++) {
        uint64_t t0 = now_ns();
        uint32_t *hi_all = malloc(e*4), *c_idx = malloc(e*4); size_t cn = 0;
        uint32_t min_hi = 0xffffffffu, max_hi = 0;
        for (size_t i = 0; i < e; i++) {
            if (src[i] != tgt[i] && isfinite(wts[i])) {
                uint32_t h = f64_hi(wts[i]);
                if (h < min_hi) min_hi = h;
                if (h > max_hi) max_hi = h;
                hi_all[cn] = h; c_idx[cn] = (uint32_t)i; cn++;
            }
        }
        int32_t *par = malloc(v*4); uint8_t *rk = calloc(v, 1);
        for (size_t i = 0; i < v; i++) par[i] = (int32_t)i;
        size_t groups = v, taken = 0; double tw = 0.0;
        uint32_t *out_edges = malloc((v > 0 ? v - 1 : 1) * 4);
        uint32_t span = max_hi - min_hi;
        if (cn <= 64 || span == 0) {
            double *wb = malloc(cn*8);
            for (size_t i = 0; i < cn; i++) wb[i] = wts[c_idx[i]];
            int32_t *ord = radix_sort_f64(wb, cn);
            for (size_t i = 0; i < cn && groups > 1; i++) {
                uint32_t oe = c_idx[ord[i]];
                if (uf_union(par, rk, &groups, src[oe], tgt[oe])) { out_edges[taken++] = oe; tw += wts[oe]; }
            }
            free(wb); free(ord);
        } else {
            uint32_t sh = span < 256u ? 0u : (uint32_t)(24 - __builtin_clz(span));
            size_t num_b = (size_t)((max_hi - min_hi) >> sh) + 1;
            uint32_t *counts = calloc(num_b, 4), *starts = malloc(num_b*4), *ends = malloc(num_b*4);
            for (size_t i = 0; i < cn; i++) counts[(hi_all[i] - min_hi) >> sh]++;
            uint32_t off_b = 0;
            for (size_t b = 0; b < num_b; b++) { uint32_t c = counts[b]; starts[b] = off_b; counts[b] = off_b; off_b += c; ends[b] = off_b; }
            uint32_t *bucketed = malloc(cn*4);
            for (size_t i = 0; i < cn; i++) { size_t b = (hi_all[i] - min_hi) >> sh; bucketed[counts[b]++] = c_idx[i]; }
            uint32_t *fe = malloc(cn*4); double *fw = malloc(cn*8);
            for (size_t b = 0; b < num_b && groups > 1; b++) {
                size_t lo = starts[b], hi = ends[b];
                if (lo == hi) continue;
                size_t fn = 0; double first_w = 0.0; int all_eq = 1;
                for (size_t p = lo; p < hi; p++) {
                    uint32_t oe = bucketed[p];
                    if (uf_find(par, src[oe]) != uf_find(par, tgt[oe])) {
                        double ew = wts[oe];
                        if (fn == 0) first_w = ew; else if (ew != first_w) all_eq = 0;
                        fe[fn] = oe; fw[fn] = ew; fn++;
                    }
                }
                if (fn == 0) continue;
                if (all_eq) {
                    for (size_t i = 0; i < fn && groups > 1; i++) {
                        uint32_t oe = fe[i];
                        if (uf_union(par, rk, &groups, src[oe], tgt[oe])) { out_edges[taken++] = oe; tw += fw[i]; }
                    }
                } else {
                    int32_t *ord = radix_sort_f64(fw, fn);
                    for (size_t i = 0; i < fn && groups > 1; i++) {
                        int32_t k = ord[i]; uint32_t oe = fe[k];
                        if (uf_union(par, rk, &groups, src[oe], tgt[oe])) { out_edges[taken++] = oe; tw += fw[k]; }
                    }
                    free(ord);
                }
            }
            free(counts); free(starts); free(ends); free(bucketed); free(fe); free(fw);
        }
        free(hi_all); free(c_idx); free(par); free(rk);
        uint64_t dt = now_ns() - t0;
        if (r > 0) {
            samples[r-1] = dt;
            if (r == 1) {
                uint64_t wb = 0; memcpy(&wb, &tw, 8);
                chk = fnv_mix(fnv_mix(fnv_mix(0xcbf29ce484222325ull, groups), taken), wb);
                for (size_t i = 0; i < taken; i++) chk = fnv_mix(chk, (uint64_t)out_edges[i]);
            }
        }
        free(out_edges);
    }
    emit(mode, samples, reps, chk);
    return 0;
}
