#include <math.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

#define DATA_SEED 0x71c9208du
#define QUERY_SEED 0x423af5d1u
#define NODE_SIZE 16u
#define TWO_PI 6.28318530717958647692
#define MIN_SUBNORMAL 4.9406564584124654e-324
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
static uint64_t hash_i32_slice(uint64_t h, const int32_t *xs, size_t count) {
    h = fnv_mix(h, (uint64_t)count);
    for (size_t i = 0; i < count; i++) h = fnv_mix(h, (uint64_t)(uint32_t)xs[i]);
    return h;
}
static int cmp_i32(const void *a, const void *b) {
    int32_t x = *(const int32_t *)a, y = *(const int32_t *)b;
    return (x > y) - (x < y);
}
static uint64_t hash_i32_sorted(uint64_t h, int32_t *xs, size_t count) {
    qsort(xs, count, sizeof(int32_t), cmp_i32);
    return hash_i32_slice(h, xs, count);
}
static int cmp_u64(const void *a, const void *b) {
    uint64_t x = *(const uint64_t *)a, y = *(const uint64_t *)b;
    return (x > y) - (x < y);
}

typedef struct { uint32_t s0, s1, s2, s3; int has_spare; double spare; } Prng;
static uint32_t split_mix_next(uint32_t *z) {
    *z += 0x9e3779b9u;
    uint32_t t = *z;
    t = (t ^ (t >> 16)) * 0x85ebca6bu;
    t = (t ^ (t >> 13)) * 0xc2b2ae35u;
    return t ^ (t >> 16);
}
static inline uint32_t rotl32(uint32_t x, uint32_t k) { return (x << k) | (x >> (32u - k)); }
static Prng prng_new(uint32_t seed) {
    uint32_t z = seed;
    Prng r = { split_mix_next(&z), split_mix_next(&z), split_mix_next(&z), split_mix_next(&z), 0, 0.0 };
    return r;
}
static uint32_t prng_next_u32(Prng *r) {
    uint32_t res = rotl32(r->s1 * 5u, 7u) * 9u, t = r->s1 << 9;
    r->s2 ^= r->s0; r->s3 ^= r->s1; r->s1 ^= r->s2; r->s0 ^= r->s3;
    r->s2 ^= t; r->s3 = rotl32(r->s3, 11u);
    return res;
}
static double prng_next_float(Prng *r) { return (double)prng_next_u32(r) * 2.3283064365386963e-10; }
static double prng_next_range(Prng *r, double lo, double hi) {
    double u = prng_next_float(r);
    if (lo >= hi) return lo;
    double span = hi - lo;
    double v = isfinite(span) ? lo + span * u : lo * (1.0 - u) + hi * u;
    if (v < hi) return v;
    double mag = fabs(hi) * 2.2204460492503131e-16;
    double cand = hi - (mag > MIN_SUBNORMAL ? mag : MIN_SUBNORMAL);
    return cand > lo ? cand : lo;
}
static uint32_t prng_next_int(Prng *r, uint32_t bound) {
    if (bound <= 1u) return 0u;
    uint64_t span = 0x100000000ull, limit = span - (span % (uint64_t)bound);
    for (;;) { uint64_t v = (uint64_t)prng_next_u32(r); if (v < limit) return (uint32_t)(v % (uint64_t)bound); }
}
static double prng_next_gaussian(Prng *r, double mean, double std_dev) {
    if (r->has_spare) { r->has_spare = 0; return mean + r->spare * std_dev; }
    double u_raw = prng_next_float(r), u1 = u_raw > 1e-15 ? u_raw : 1e-15;
    double u2 = prng_next_float(r) * TWO_PI, mag = sqrt(-2.0 * log(u1));
    r->spare = mag * sin(u2); r->has_spare = 1;
    return mean + mag * cos(u2) * std_dev;
}

static inline uint32_t spread16(uint32_t v) {
    uint32_t n = v & 0xffffu;
    n = (n | (n << 8)) & 0x00ff00ffu;
    n = (n | (n << 4)) & 0x0f0f0f0fu;
    n = (n | (n << 2)) & 0x33333333u;
    return (n | (n << 1)) & 0x55555555u;
}
static uint32_t hilbert_xy32(uint32_t x, uint32_t y) {
    uint32_t ix = x & 0xffffu, iy = y & 0xffffu;
    uint32_t a0 = ix ^ iy, b0 = 0xffffu ^ a0, c0 = 0xffffu ^ (ix | iy), d0 = ix & (iy ^ 0xffffu);
    uint32_t a = a0 | (b0 >> 1), b = (a0 >> 1) ^ a0;
    uint32_t c = c0 ^ ((c0 >> 1) ^ (b0 & (d0 >> 1)));
    uint32_t d = d0 ^ ((a0 & (c0 >> 1)) ^ (d0 >> 1));
    for (int s = 2; s <= 4; s <<= 1) {
        uint32_t aS = a >> s, bS = b >> s, cS = c >> s, dS = d >> s, ab = a ^ b;
        uint32_t na = (a & aS) ^ (b & bS), nb = (a & bS) ^ (b & (ab >> s));
        uint32_t nc = c ^ ((a & cS) ^ (b & dS)), nd = d ^ ((b & cS) ^ (ab & dS));
        a = na; b = nb; c = nc; d = nd;
    }
    c = c ^ ((a & (c >> 8)) ^ (b & (d >> 8)));
    d = d ^ ((b & (c >> 8)) ^ ((a ^ b) & (d >> 8)));
    uint32_t aa = ix ^ iy;
    uint32_t bb = (d ^ (d >> 1)) | (0xffffu ^ (aa | (c ^ (c >> 1))));
    return (spread16(bb) << 1) | spread16(aa);
}

static int32_t *radix_sort_u32(const uint32_t *keys, size_t n) {
    uint32_t *counts = calloc(5120, sizeof(uint32_t));
    for (size_t i = 0; i < n; i++) {
        uint32_t k = keys[i];
        counts[k & 2047u]++; counts[2048u + ((k >> 11) & 2047u)]++; counts[4096u + (k >> 22)]++;
    }
    uint32_t s0 = 0, s1 = 0, s2 = 0;
    for (size_t i = 0; i < 2048; i++) {
        uint32_t c0 = counts[i]; counts[i] = s0; s0 += c0;
        uint32_t c1 = counts[2048 + i]; counts[2048 + i] = s1; s1 += c1;
        if (i < 1024) { uint32_t c2 = counts[4096 + i]; counts[4096 + i] = s2; s2 += c2; }
    }
    int32_t *a = calloc(n, sizeof(int32_t));
    int32_t *b = calloc(n, sizeof(int32_t));
    for (size_t i = 0; i < n; i++) a[counts[keys[i] & 2047u]++] = (int32_t)i;
    for (size_t i = 0; i < n; i++) { int32_t id = a[i]; b[counts[2048u + ((keys[id] >> 11) & 2047u)]++] = id; }
    for (size_t i = 0; i < n; i++) { int32_t id = b[i]; a[counts[4096u + (keys[id] >> 22)]++] = id; }
    free(b); free(counts);
    return a;
}

typedef struct { double *prios; int32_t *keys; size_t len, cap; } MinHeap4;
static MinHeap4 heap_new(size_t cap) {
    if (cap < 16) cap = 16;
    MinHeap4 h = { calloc(cap, sizeof(double)), calloc(cap, sizeof(int32_t)), 0, cap };
    return h;
}
static void heap_free(MinHeap4 *h) { free(h->prios); free(h->keys); }
static inline size_t min4_idx(const double *p, size_t c0) {
    size_t a = c0 + (size_t)(p[c0 + 1] < p[c0]);
    size_t b = c0 + 2 + (size_t)(p[c0 + 3] < p[c0 + 2]);
    return p[b] < p[a] ? b : a;
}
static inline void sift_down4(double *prios, int32_t *keys, size_t n, int32_t key, double prio) {
    size_t pos = 0, full = n >= 5 ? (n - 1) >> 2 : 0;
    while (pos < full) {
        size_t c0 = (pos << 2) + 1;
        if (c0 + 3 >= n) break;
        size_t ch = min4_idx(prios, c0);
        double cp = prios[ch];
        if (prio <= cp) { keys[pos] = key; prios[pos] = prio; return; }
        keys[pos] = keys[ch]; prios[pos] = cp; pos = ch;
    }
    size_t c0 = (pos << 2) + 1;
    if (c0 < n) {
        size_t best = c0; double bp = prios[c0];
        for (size_t i = 1; i < 4 && c0 + i < n; i++) if (prios[c0 + i] < bp) { best = c0 + i; bp = prios[best]; }
        if (bp < prio) { keys[pos] = keys[best]; prios[pos] = bp; pos = best; }
    }
    keys[pos] = key; prios[pos] = prio;
}
static inline void heap_push(MinHeap4 *h, int32_t key, double prio) {
    if (h->len >= h->cap) {
        h->cap *= 2;
        h->prios = realloc(h->prios, h->cap * sizeof(double));
        h->keys = realloc(h->keys, h->cap * sizeof(int32_t));
    }
    size_t slot = h->len++;
    while (slot > 0) {
        size_t parent = (slot - 1) >> 2;
        double pp = h->prios[parent];
        if (prio >= pp) break;
        h->keys[slot] = h->keys[parent]; h->prios[slot] = pp;
        slot = parent;
    }
    h->keys[slot] = key; h->prios[slot] = prio;
}
static inline int32_t heap_pop(MinHeap4 *h) {
    int32_t top = h->keys[0];
    size_t last = --h->len;
    if (last > 0) sift_down4(h->prios, h->keys, last, h->keys[last], h->prios[last]);
    return top;
}
static inline void heap_replace_top(MinHeap4 *h, int32_t key, double prio) {
    if (h->len == 0) { heap_push(h, key, prio); return; }
    sift_down4(h->prios, h->keys, h->len, key, prio);
}

/* Matched SoA box columns + node-indexed level_bounds + 4-ary heap */
typedef struct {
    size_t num_items, node_size, num_levels, stack_cap;
    double *bx0, *by0, *bx1, *by1;
    int32_t *indices;
    size_t *level_bounds;
    size_t *queue, *knn_pos;
    double *knn_dist;
    uint8_t *knn_lvl;
    double k_dist[32];
    int32_t k_id[32];
    MinHeap4 heap, k_heap;
} RTree;

static void rtree_free(RTree *t) {
    free(t->bx0); free(t->by0); free(t->bx1); free(t->by1);
    free(t->indices); free(t->level_bounds);
    free(t->queue); free(t->knn_pos); free(t->knn_dist); free(t->knn_lvl);
    heap_free(&t->heap); heap_free(&t->k_heap);
}

static RTree rtree_build(const double *coords, size_t n) {
    RTree t; memset(&t, 0, sizeof(t));
    t.num_items = n; t.node_size = NODE_SIZE;
    t.level_bounds = calloc(32, sizeof(size_t));
    size_t eff = n == 0 ? 1 : n, total = eff, cnt = eff;
    t.level_bounds[t.num_levels++] = eff;
    while (cnt > 1) {
        cnt = (cnt + NODE_SIZE - 1) / NODE_SIZE;
        total += cnt;
        t.level_bounds[t.num_levels++] = total;
    }
    t.stack_cap = t.num_levels * NODE_SIZE + 4;
    t.bx0 = calloc(total, sizeof(double));
    t.by0 = calloc(total, sizeof(double));
    t.bx1 = calloc(total, sizeof(double));
    t.by1 = calloc(total, sizeof(double));
    t.indices = calloc(total, sizeof(int32_t));
    t.queue = calloc(t.stack_cap * 2, sizeof(size_t));
    t.knn_pos = calloc(t.stack_cap, sizeof(size_t));
    t.knn_dist = calloc(t.stack_cap, sizeof(double));
    t.knn_lvl = calloc(t.stack_cap, 1);
    t.heap = heap_new(n < 256 ? n : 256);
    t.k_heap = heap_new(n < 128 ? n : 128);

    double min_x = INFINITY, min_y = INFINITY, max_x = -INFINITY, max_y = -INFINITY;
    for (size_t i = 0; i < n; i++) {
        size_t p = i * 4;
        double x0 = coords[p], y0 = coords[p+1], x1 = coords[p+2], y1 = coords[p+3];
        if (!isfinite(x0) || !isfinite(y0) || !isfinite(x1) || !isfinite(y1) || x0 > x1 || y0 > y1) exit(2);
        if (x0 < min_x) min_x = x0; if (y0 < min_y) min_y = y0;
        if (x1 > max_x) max_x = x1; if (y1 > max_y) max_y = y1;
    }
    uint32_t *keys32 = calloc(n, sizeof(uint32_t));
    double raw_sx = max_x - min_x, raw_sy = max_y - min_y;
    int hx_flag = !isfinite(raw_sx), hy_flag = !isfinite(raw_sy);
    double span_x = hx_flag ? max_x * 0.5 - min_x * 0.5 : raw_sx;
    double span_y = hy_flag ? max_y * 0.5 - min_y * 0.5 : raw_sy;
    double inv_w = (span_x > 0 && isfinite(span_x)) ? 65535.0 / span_x : 0.0;
    double inv_h = (span_y > 0 && isfinite(span_y)) ? 65535.0 / span_y : 0.0;
    for (size_t i = 0; i < n; i++) {
        size_t p = i * 4;
        double cx = coords[p]*0.5 + coords[p+2]*0.5, cy = coords[p+1]*0.5 + coords[p+3]*0.5;
        double hxf = (hx_flag ? cx*0.5 - min_x*0.5 : cx - min_x) * inv_w;
        double hyf = (hy_flag ? cy*0.5 - min_y*0.5 : cy - min_y) * inv_h;
        uint32_t hx = (!isfinite(hxf) || hxf <= 0) ? 0 : hxf >= 65535 ? 65535 : (uint32_t)hxf;
        uint32_t hy = (!isfinite(hyf) || hyf <= 0) ? 0 : hyf >= 65535 ? 65535 : (uint32_t)hyf;
        keys32[i] = hilbert_xy32(hx, hy);
    }
    int32_t *perm = radix_sort_u32(keys32, n);
    free(keys32);
    for (size_t i = 0; i < n; i++) {
        int32_t id = perm[i];
        size_t src = (size_t)id * 4;
        t.indices[i] = id;
        t.bx0[i] = coords[src]; t.by0[i] = coords[src+1];
        t.bx1[i] = coords[src+2]; t.by1[i] = coords[src+3];
    }
    free(perm);

    size_t read_pos = 0, write_pos = n;
    for (size_t lvl = 0; lvl + 1 < t.num_levels; lvl++) {
        size_t end_pos = t.level_bounds[lvl];
        while (read_pos < end_pos) {
            size_t ns = read_pos, lim = ns + NODE_SIZE;
            if (lim > end_pos) lim = end_pos;
            double x0 = INFINITY, y0 = INFINITY, x1 = -INFINITY, y1 = -INFINITY;
            for (size_t p = ns; p < lim; p++) {
                if (t.bx0[p] < x0) x0 = t.bx0[p];
                if (t.by0[p] < y0) y0 = t.by0[p];
                if (t.bx1[p] > x1) x1 = t.bx1[p];
                if (t.by1[p] > y1) y1 = t.by1[p];
            }
            t.bx0[write_pos] = x0; t.by0[write_pos] = y0;
            t.bx1[write_pos] = x1; t.by1[write_pos] = y1;
            t.indices[write_pos] = (int32_t)ns;
            read_pos = lim; write_pos++;
        }
    }
    return t;
}

static inline double axis_d(double lo, double hi, double q) {
    double d0 = lo - q, d1 = q - hi;
    double d = d0 > d1 ? d0 : d1;
    return d > 0.0 ? d : 0.0;
}
static inline void select_min_to_target(size_t *pos, double *dist, uint8_t *lvl, size_t start, size_t target) {
    size_t best = target; double best_val = dist[target];
    for (size_t i = start; i < target; i++) if (dist[i] < best_val) { best_val = dist[i]; best = i; }
    if (best != target) {
        size_t tp = pos[best]; double td = dist[best]; uint8_t tl = lvl[best];
        pos[best] = pos[target]; dist[best] = dist[target]; lvl[best] = lvl[target];
        pos[target] = tp; dist[target] = td; lvl[target] = tl;
    }
}

static size_t rtree_search_into(RTree *t, double qx0, double qy0, double qx1, double qy1, int32_t *restrict out, size_t cap) {
    const double *restrict bx0 = t->bx0, *restrict by0 = t->by0, *restrict bx1 = t->bx1, *restrict by1 = t->by1;
    const int32_t *restrict indices = t->indices;
    const size_t *restrict level_bounds = t->level_bounds;
    size_t *restrict queue = t->queue;
    size_t out_c = 0, q_top = 2, top = t->num_levels - 1;
    queue[0] = level_bounds[top] - 1; queue[1] = top;
    while (q_top > 0 && out_c < cap) {
        size_t lvl = queue[--q_top], np = queue[--q_top];
        size_t end = np + NODE_SIZE;
        if (end > level_bounds[lvl]) end = level_bounds[lvl];
        if (lvl == 0) {
            for (size_t p = np; p < end && out_c < cap; p++)
                if (qx1 >= bx0[p] && qx0 <= bx1[p] && qy1 >= by0[p] && qy0 <= by1[p])
                    out[out_c++] = indices[p];
            continue;
        }
        for (size_t p = np; p < end && out_c < cap; p++) {
            double x0 = bx0[p], x1 = bx1[p];
            if (qx1 < x0 || qx0 > x1) continue;
            double y0 = by0[p], y1 = by1[p];
            if (qy1 < y0 || qy0 > y1) continue;
            size_t id = (size_t)indices[p];
            if (qx0 <= x0 && qx1 >= x1 && qy0 <= y0 && qy1 >= y1) {
                size_t ls = id;
                for (size_t l = lvl - 1; l > 0; l--) ls = (size_t)indices[ls];
                size_t span = 1; for (size_t l = 0; l < lvl; l++) span *= NODE_SIZE;
                size_t mx = ls + span;
                if (mx > t->num_items) mx = t->num_items;
                if (mx > ls + (cap - out_c)) mx = ls + (cap - out_c);
                for (size_t i = ls; i < mx; i++) out[out_c++] = indices[i];
                continue;
            }
            queue[q_top++] = id; queue[q_top++] = lvl - 1;
        }
    }
    return out_c;
}

static size_t rtree_knn(RTree *t, double qx, double qy, size_t k, int32_t *restrict out) {
    const double *restrict bx0 = t->bx0, *restrict by0 = t->by0, *restrict bx1 = t->bx1, *restrict by1 = t->by1;
    const int32_t *restrict indices = t->indices;
    const size_t *restrict level_bounds = t->level_bounds;
    const size_t num_items = t->num_items;
    if (k == 1) {
        size_t *restrict knn_pos = t->knn_pos;
        double *restrict knn_dist = t->knn_dist;
        uint8_t *restrict knn_lvl = t->knn_lvl;
        double max_d2 = INFINITY; int32_t nearest = -1;
        size_t top = t->num_levels - 1;
        knn_pos[0] = level_bounds[top] - 1; knn_dist[0] = 0.0; knn_lvl[0] = (uint8_t)top;
        size_t sp = 1;
        while (sp > 0 && !(nearest >= 0 && max_d2 == 0.0)) {
            sp--; double nd = knn_dist[sp];
            if (nd > max_d2 || (nearest >= 0 && nd >= max_d2)) continue;
            size_t np = knn_pos[sp], lvl = knn_lvl[sp];
            if (lvl == 0) {
                size_t end = np + NODE_SIZE; if (end > num_items) end = num_items;
                for (size_t p = np; p < end; p++) {
                    double dx = axis_d(bx0[p], bx1[p], qx), dx2 = dx * dx;
                    if (dx2 > max_d2 || (nearest >= 0 && dx2 >= max_d2)) continue;
                    double dy = axis_d(by0[p], by1[p], qy), d2 = dx2 + dy * dy;
                    if (d2 < max_d2 || (nearest < 0 && d2 <= max_d2)) {
                        max_d2 = d2; nearest = indices[p];
                        if (max_d2 == 0.0) break;
                    }
                }
                continue;
            }
            size_t start = sp, end = np + NODE_SIZE;
            if (end > level_bounds[lvl]) end = level_bounds[lvl];
            size_t best_idx = start; double best_d2 = INFINITY;
            for (size_t p = np; p < end; p++) {
                double dx = axis_d(bx0[p], bx1[p], qx), dx2 = dx * dx;
                if (dx2 > max_d2 || (nearest >= 0 && dx2 >= max_d2)) continue;
                double dy = axis_d(by0[p], by1[p], qy), d2 = dx2 + dy * dy;
                if (d2 < max_d2 || (nearest < 0 && d2 <= max_d2)) {
                    if (d2 < best_d2) { best_d2 = d2; best_idx = sp; }
                    knn_pos[sp] = (size_t)indices[p]; knn_dist[sp] = d2; knn_lvl[sp++] = (uint8_t)(lvl - 1);
                }
            }
            size_t count = sp - start;
            if (count > 1) {
                size_t top_i = sp - 1;
                if (best_idx != top_i) {
                    size_t tp = knn_pos[best_idx]; double td = knn_dist[best_idx]; uint8_t tl = knn_lvl[best_idx];
                    knn_pos[best_idx] = knn_pos[top_i]; knn_dist[best_idx] = knn_dist[top_i]; knn_lvl[best_idx] = knn_lvl[top_i];
                    knn_pos[top_i] = tp; knn_dist[top_i] = td; knn_lvl[top_i] = tl;
                }
                if (lvl <= 1 && count > 2) {
                    size_t extra = count - 2 < 2 ? count - 2 : 2;
                    for (size_t i = 1; i <= extra; i++) select_min_to_target(knn_pos, knn_dist, knn_lvl, start, top_i - i);
                }
            }
        }
        if (nearest < 0) return 0;
        out[0] = nearest; return 1;
    }
    if (k <= 32) {
        size_t *restrict knn_pos = t->knn_pos;
        double *restrict knn_dist = t->knn_dist;
        uint8_t *restrict knn_lvl = t->knn_lvl;
        double *restrict k_dist = t->k_dist;
        int32_t *restrict k_id = t->k_id;
        double max_d2 = INFINITY; size_t kc = 0, top = t->num_levels - 1;
        knn_pos[0] = level_bounds[top] - 1; knn_dist[0] = 0.0; knn_lvl[0] = (uint8_t)top;
        size_t sp = 1;
        while (sp > 0) {
            sp--; double nd = knn_dist[sp];
            if (nd > max_d2 || (kc >= k && nd >= max_d2)) continue;
            size_t np = knn_pos[sp], lvl = knn_lvl[sp];
            if (lvl == 0) {
                size_t end = np + NODE_SIZE; if (end > num_items) end = num_items;
                for (size_t p = np; p < end; p++) {
                    double dx = axis_d(bx0[p], bx1[p], qx), dx2 = dx * dx;
                    if (dx2 > max_d2 || (kc >= k && dx2 >= max_d2)) continue;
                    double dy = axis_d(by0[p], by1[p], qy), d2 = dx2 + dy * dy;
                    if (d2 > max_d2 || (kc >= k && d2 >= max_d2)) continue;
                    int32_t id = indices[p];
                    size_t sh = kc >= k ? k - 1 : kc++;
                    while (sh > 0 && k_dist[sh - 1] > d2) { k_dist[sh] = k_dist[sh - 1]; k_id[sh] = k_id[sh - 1]; sh--; }
                    k_dist[sh] = d2; k_id[sh] = id;
                    if (kc >= k) max_d2 = k_dist[k - 1];
                }
                continue;
            }
            size_t start = sp, end = np + NODE_SIZE;
            if (end > level_bounds[lvl]) end = level_bounds[lvl];
            size_t best_idx = start; double best_d2 = INFINITY;
            for (size_t p = np; p < end; p++) {
                double dx = axis_d(bx0[p], bx1[p], qx), dx2 = dx * dx;
                if (dx2 > max_d2 || (kc >= k && dx2 >= max_d2)) continue;
                double dy = axis_d(by0[p], by1[p], qy), d2 = dx2 + dy * dy;
                if (d2 <= max_d2 && (kc < k || d2 < max_d2)) {
                    if (d2 < best_d2) { best_d2 = d2; best_idx = sp; }
                    knn_pos[sp] = (size_t)indices[p]; knn_dist[sp] = d2; knn_lvl[sp++] = (uint8_t)(lvl - 1);
                }
            }
            size_t count = sp - start;
            if (count > 1) {
                size_t top_i = sp - 1;
                if (best_idx != top_i) {
                    size_t tp = knn_pos[best_idx]; double td = knn_dist[best_idx]; uint8_t tl = knn_lvl[best_idx];
                    knn_pos[best_idx] = knn_pos[top_i]; knn_dist[best_idx] = knn_dist[top_i]; knn_lvl[best_idx] = knn_lvl[top_i];
                    knn_pos[top_i] = tp; knn_dist[top_i] = td; knn_lvl[top_i] = tl;
                }
                if (lvl <= 1 && count > 2) {
                    size_t extra = count - 2 < 2 ? count - 2 : 2;
                    for (size_t i = 1; i <= extra; i++) select_min_to_target(knn_pos, knn_dist, knn_lvl, start, top_i - i);
                }
            }
        }
        memcpy(out, k_id, kc * sizeof(int32_t));
        return kc;
    }
    t->heap.len = 0; t->k_heap.len = 0;
    double max_d2 = INFINITY; size_t k_count = 0, leaf_end = num_items, nl = t->num_levels;
    if (nl == 1) {
        for (size_t p = 0; p < leaf_end; p++) {
            double dx = axis_d(bx0[p], bx1[p], qx), dx2 = dx * dx;
            if (dx2 > max_d2 || (k_count >= k && dx2 >= max_d2)) continue;
            double dy = axis_d(by0[p], by1[p], qy), d2 = dx2 + dy * dy;
            if (d2 <= max_d2 && (k_count < k || d2 < max_d2)) {
                int32_t id = indices[p];
                if (k_count >= k) { heap_replace_top(&t->k_heap, id, -d2); max_d2 = -t->k_heap.prios[0]; }
                else { heap_push(&t->k_heap, id, -d2); k_count++; if (k_count >= k) max_d2 = -t->k_heap.prios[0]; }
            }
        }
        for (size_t wi = k_count; wi > 0; ) out[--wi] = heap_pop(&t->k_heap);
        return k_count;
    }
    size_t lvl1_bound = level_bounds[1], np = level_bounds[nl - 1] - 1;
    for (;;) {
        if (np < leaf_end) {
            size_t end = np + NODE_SIZE; if (end > leaf_end) end = leaf_end;
            for (size_t p = np; p < end; p++) {
                double dx = axis_d(bx0[p], bx1[p], qx), dx2 = dx * dx;
                if (dx2 > max_d2 || (k_count >= k && dx2 >= max_d2)) continue;
                double dy = axis_d(by0[p], by1[p], qy), d2 = dx2 + dy * dy;
                if (d2 <= max_d2 && (k_count < k || d2 < max_d2)) {
                    int32_t id = indices[p];
                    if (k_count >= k) { heap_replace_top(&t->k_heap, id, -d2); max_d2 = -t->k_heap.prios[0]; }
                    else { heap_push(&t->k_heap, id, -d2); k_count++; if (k_count >= k) max_d2 = -t->k_heap.prios[0]; }
                }
            }
        } else {
            size_t bound = lvl1_bound;
            if (np >= lvl1_bound) {
                bound = level_bounds[nl - 1];
                for (size_t i = 2; i < nl; i++) if (np < level_bounds[i]) { bound = level_bounds[i]; break; }
            }
            size_t end = np + NODE_SIZE; if (end > bound) end = bound;
            for (size_t p = np; p < end; p++) {
                double dx = axis_d(bx0[p], bx1[p], qx), dx2 = dx * dx;
                if (dx2 > max_d2 || (k_count >= k && dx2 >= max_d2)) continue;
                double dy = axis_d(by0[p], by1[p], qy), d2 = dx2 + dy * dy;
                if (d2 <= max_d2 && (k_count < k || d2 < max_d2)) heap_push(&t->heap, indices[p], d2);
            }
        }
        if (t->heap.len == 0) break;
        double nd = t->heap.prios[0];
        if (nd > max_d2 || (k_count >= k && nd >= max_d2)) break;
        np = (size_t)heap_pop(&t->heap);
    }
    for (size_t wi = k_count; wi > 0; ) out[--wi] = heap_pop(&t->k_heap);
    return k_count;
}

static double *make_boxes(size_t n, const char *dist) {
    Prng r = prng_new(DATA_SEED);
    double *b = malloc(n * 4 * sizeof(double));
    size_t side = (size_t)ceil(sqrt((double)n));
    for (size_t i = 0; i < n; i++) {
        double x = 0, y = 0;
        if (!strcmp(dist, "uniform")) { x = prng_next_range(&r, -512.0, 512.0); y = prng_next_range(&r, -512.0, 512.0); }
        else if (!strcmp(dist, "clustered")) {
            uint32_t blob = prng_next_int(&r, 8u);
            x = prng_next_gaussian(&r, (double)(blob % 4u) * 256.0 - 384.0, 4.0);
            y = prng_next_gaussian(&r, (double)(blob >> 2) * 512.0 - 256.0, 4.0);
        } else if (!strcmp(dist, "grid")) {
            double step = 1024.0 / (double)side;
            x = ((double)(i % side) + 0.5) * step - 512.0;
            y = ((double)(i / side) + 0.5) * step - 512.0;
        } else {
            double u = prng_next_float(&r);
            x = 1024.0 * u * u * u - 512.0;
            y = x * 0.75 + prng_next_gaussian(&r, 0.0, 0.05);
        }
        b[i*4] = b[i*4+2] = x; b[i*4+1] = b[i*4+3] = y;
    }
    return b;
}
static double *make_queries(const double *boxes, size_t n, size_t q_count) {
    Prng r = prng_new(QUERY_SEED);
    double *q = malloc(q_count * 2 * sizeof(double));
    for (size_t i = 0; i < q_count; i++) {
        if (i % 4 == 0) { q[i*2] = prng_next_range(&r, -512.0, 512.0); q[i*2+1] = prng_next_range(&r, -512.0, 512.0); }
        else { size_t pick = (size_t)prng_next_int(&r, (uint32_t)n) * 4; q[i*2] = boxes[pick] + prng_next_gaussian(&r, 0.0, 1.0); q[i*2+1] = boxes[pick+1] + prng_next_gaussian(&r, 0.0, 1.0); }
    }
    return q;
}

int main(int argc, char **argv) {
    const char *mode = "knn-into", *dist = "uniform";
    size_t n = 100000, q_count = 2048, k = 1, reps = 1;
    double half = 16.0;
    for (int i = 1; i + 1 < argc; i += 2) {
        if (!strcmp(argv[i], "--mode")) mode = argv[i+1];
        else if (!strcmp(argv[i], "--dist")) dist = argv[i+1];
        else if (!strcmp(argv[i], "--n")) n = strtoull(argv[i+1], NULL, 10);
        else if (!strcmp(argv[i], "--queries")) q_count = strtoull(argv[i+1], NULL, 10);
        else if (!strcmp(argv[i], "--k")) k = strtoull(argv[i+1], NULL, 10);
        else if (!strcmp(argv[i], "--reps")) reps = strtoull(argv[i+1], NULL, 10);
        else if (!strcmp(argv[i], "--half")) half = strtod(argv[i+1], NULL);
    }
    if (reps == 0) reps = 1;
    double *boxes = make_boxes(n, dist);
    uint64_t *samples = malloc(reps * sizeof(uint64_t));
    uint64_t checksum = FNV0, sink = 0;
    if (!strcmp(mode, "build")) {
        RTree w = rtree_build(boxes, n);
        checksum = hash_i32_slice(checksum, w.indices, n);
        rtree_free(&w);
        for (size_t r = 0; r < reps; r++) {
            uint64_t t0 = now_ns();
            RTree t = rtree_build(boxes, n);
            samples[r] = now_ns() - t0;
            sink = fnv_mix(sink, (uint64_t)(uint32_t)t.indices[n / 2]);
            rtree_free(&t);
        }
        qsort(samples, reps, sizeof(uint64_t), cmp_u64);
        printf("{\"lang\":\"c\",\"mode\":\"build\",\"dist\":\"%s\",\"n\":%zu,\"reps\":%zu,\"median_ns\":%llu,\"p95_ns\":%llu,\"p99_ns\":%llu,\"checksum\":%llu,\"sink\":%llu}\n",
               dist, n, reps, (unsigned long long)samples[reps/2], (unsigned long long)samples[((reps-1)*95)/100], (unsigned long long)samples[((reps-1)*99)/100], (unsigned long long)checksum, (unsigned long long)sink);
        free(samples); free(boxes); return 0;
    }
    RTree t = rtree_build(boxes, n);
    double *pts = make_queries(boxes, n, q_count);
    int32_t *out = malloc((!strcmp(mode, "search-into") ? n : k) * sizeof(int32_t));
    if (!strcmp(mode, "search-into")) {
        for (size_t q = 0; q < q_count; q++) {
            size_t c = rtree_search_into(&t, pts[q*2]-half, pts[q*2+1]-half, pts[q*2]+half, pts[q*2+1]+half, out, n);
            checksum = hash_i32_sorted(checksum, out, c);
        }
        for (size_t r = 0; r < reps; r++) {
            uint64_t h = FNV0, t0 = now_ns();
            for (size_t q = 0; q < q_count; q++) h = fnv_mix(h, rtree_search_into(&t, pts[q*2]-half, pts[q*2+1]-half, pts[q*2]+half, pts[q*2+1]+half, out, n));
            samples[r] = now_ns() - t0; sink = h;
        }
    } else {
        for (size_t q = 0; q < q_count; q++) {
            size_t c = rtree_knn(&t, pts[q*2], pts[q*2+1], k, out);
            checksum = hash_i32_slice(checksum, out, c);
        }
        for (size_t r = 0; r < reps; r++) {
            uint64_t h = FNV0, t0 = now_ns();
            for (size_t q = 0; q < q_count; q++) {
                size_t c = rtree_knn(&t, pts[q*2], pts[q*2+1], k, out);
                h = fnv_mix(h, c); if (c > 0) h = fnv_mix(h, (uint64_t)(uint32_t)out[0]);
            }
            samples[r] = now_ns() - t0; sink = h;
        }
    }
    qsort(samples, reps, sizeof(uint64_t), cmp_u64);
    printf("{\"lang\":\"c\",\"mode\":\"%s\",\"dist\":\"%s\",\"n\":%zu,\"k\":%zu,\"queries\":%zu,\"reps\":%zu,\"median_ns\":%llu,\"p95_ns\":%llu,\"p99_ns\":%llu,\"checksum\":%llu,\"sink\":%llu}\n",
           mode, dist, n, k, q_count, reps, (unsigned long long)samples[reps/2], (unsigned long long)samples[((reps-1)*95)/100], (unsigned long long)samples[((reps-1)*99)/100], (unsigned long long)checksum, (unsigned long long)sink);
    free(out); free(pts); rtree_free(&t); free(samples); free(boxes);
    return 0;
}
