/* Frame interpolation (the halfway frame between two game frames) and the VBlank schedule that shows the held frames. */
#include "gx_internal.h"

int interp_on(void) {
    static int v = -1;
    if (v < 0)
        v = pc_cfg_int("Interpolation", 1) && !pc_env->nointerp && !pc_det_period;
    return v;
}
/* polygons of the new frame (out) moved to where they are between the previous frame (pv) and the new one: matched in order by texture, attributes and vertex count, and only if they
   did not jump (a teleport, a scene change, an object that only looks like another one) */
unsigned g_matched;
static unsigned ord_hash[2], ord_id; /* PC_TRACE_ORDER: hashes of the last halfway (0) and new (1) frame */
static unsigned frame_hash(const uint32_t *f) {
    unsigned h = 2166136261u;
    size_t cnt = (size_t)RW * RH;
    for (size_t i = 0; i < cnt; i += 97)
        h = (h ^ f[i]) * 16777619u;
    return h;
}
static unsigned interp_key(const Poly *q, int cx, int cy) {
    return ((q->tex * 2654435761u ^ q->pltt * 40503u ^ q->attr * 2246822519u ^ (unsigned)q->n * 3266489917u) ^
            ((unsigned)(cx + 64) * 374761393u) ^ ((unsigned)(cy + 64) * 668265263u)) *
               2654435761u >>
           18;
}
static unsigned interp_vkey(float x, float y, float z) {
    return (((unsigned)(int)floorf(x * 32.0f + 0.5f) * 73856093u) ^ ((unsigned)(int)floorf(y * 32.0f + 0.5f) * 19349663u) ^
            ((unsigned)(int)floorf(z * 4096.0f + 0.5f) * 83492791u)) *
               2654435761u >>
           17;
}
enum { VS = 65536 };
static struct {
    float x, y, z, dx, dy, dz, diw, dvx, dvy, dvz;
    int cnt;
} vm[VS];
static int vused[VS], nvused;
static void
vm_add(const Poly *c,
       const Poly *q) { /* the displacement of the vertices of c towards q, kept by the position of the vertex in the new frame */
    for (int i = 0; i < c->n; i++) {
        unsigned h = interp_vkey(c->x[i], c->y[i], c->z[i]);
        int tries = 0;
        while (vm[h].cnt && (fabsf(vm[h].x - c->x[i]) > 0.02f || fabsf(vm[h].y - c->y[i]) > 0.02f || fabsf(vm[h].z - c->z[i]) > 0.0003f) &&
               tries++ < 8)
            h = (h + 1) & (VS - 1);
        if (tries >= 8)
            continue;
        if (!vm[h].cnt) {
            vm[h].x = c->x[i];
            vm[h].y = c->y[i];
            vm[h].z = c->z[i];
            vm[h].dx = vm[h].dy = vm[h].dz = vm[h].diw = vm[h].dvx = vm[h].dvy = vm[h].dvz = 0;
            if (nvused < VS)
                vused[nvused++] = (int)h;
        }
        vm[h].dx += q->x[i] - c->x[i];
        vm[h].dy += q->y[i] - c->y[i];
        vm[h].dz += q->z[i] - c->z[i];
        vm[h].diw += q->iw[i] - c->iw[i];
        vm[h].dvx += q->vx[i] - c->vx[i];
        vm[h].dvy += q->vy[i] - c->vy[i];
        vm[h].dvz += q->vz[i] - c->vz[i];
        vm[h].cnt++;
    }
}
void interp_polys(Poly *out, const Poly *pv, int npv, int n, float t) {
    /* Every polygon of the new frame is paired with the nearest unused polygon of the previous frame that has the same texture, palette, attributes and vertex count; the candidates come
       from a hash on those and the 32 pixel cell of the polygon's centre (the neighbouring cells are searched too), so a change in draw order does not matter and the search stays short.
       Pairs further apart than 40 pixels are left alone (teleports, scene changes). The result is a displacement per VERTEX, kept by position in the new frame: every polygon that shares
       a vertex moves it the same way (also the polygons that found no partner), so no cracks open between neighbours. Only the screen position moves: depth, view position (normals,
       lighting), colour and texture stay those of the new frame, so layered polygons keep their depth relation and both renders light the same. */
    enum { HS = 16384 };
    static int head[HS], nxt[MAX_POLYS];
    static unsigned char used[MAX_POLYS], cmatched[MAX_POLYS];
    for (int h = 0; h < HS; h++)
        head[h] = -1;
    for (int j = 0; j < npv; j++) {
        const Poly *q = &pv[j];
        float mx = 0, my = 0;
        for (int i = 0; i < q->n; i++) {
            mx += q->x[i];
            my += q->y[i];
        }
        mx /= q->n;
        my /= q->n;
        unsigned h = interp_key(q, (int)floorf(mx / 32.0f), (int)floorf(my / 32.0f));
        nxt[j] = head[h];
        head[h] = j;
        used[j] = 0;
    }
    for (int u = 0; u < nvused; u++)
        vm[vused[u]].cnt = 0;
    nvused = 0;
    int pi = 0;
    for (int k = 0; k < n; k++) {
        Poly *c = &out[k];
        float mx = 0, my = 0;
        for (int i = 0; i < c->n; i++) {
            mx += c->x[i];
            my += c->y[i];
        }
        mx /= c->n;
        my /= c->n;
        int cx = (int)floorf(mx / 32.0f), cy = (int)floorf(my / 32.0f), found = -1;
        float best = 1e9f;
        float x0 = 1e9f, x1 = -1e9f, y0 = 1e9f, y1 = -1e9f;
        for (int i = 0; i < c->n; i++) {
            if (c->x[i] < x0)
                x0 = c->x[i];
            if (c->x[i] > x1)
                x1 = c->x[i];
            if (c->y[i] < y0)
                y0 = c->y[i];
            if (c->y[i] > y1)
                y1 = c->y[i];
        }
        float sz = fmaxf(x1 - x0, y1 - y0);
        if (sz < 4.0f)
            sz = 4.0f;
        /* 1. in order: a model (the prince, his scarf) or a mesh is drawn in the same order every frame, so the next polygons after the last pair are its partners, however far a part moved */
        int seq = -1;
        float dseq = 1e9f;
        for (int j = pi; j < pi + 4 && j < npv; j++) {
            const Poly *q = &pv[j];
            if (used[j] || q->n != c->n || q->tex != c->tex || q->pltt != c->pltt || q->attr != c->attr)
                continue;
            float d = 0;
            for (int i = 0; i < c->n; i++) {
                float e = fabsf(q->x[i] - c->x[i]) + fabsf(q->y[i] - c->y[i]);
                if (e > d)
                    d = e;
            }
            if (d < 0.7f * sz + 2.0f && d + (j - pi) * 3.0f < dseq) {
                dseq = d + (j - pi) * 3.0f;
                seq = j;
            } /* a part moves at most about its own size in one step: more is a pose change or a cut, which snaps instead of morphing */
        }
        /* 2. by position: the closest polygon with the same texture and attributes, but only one that moved less than about its own size */
        int sp = -1;
        float dsp = 1e9f;
        for (int dy = -1; dy <= 1; dy++)
            for (int dx = -1; dx <= 1; dx++) {
                for (int j = head[interp_key(c, cx + dx, cy + dy)]; j >= 0; j = nxt[j]) {
                    const Poly *q = &pv[j];
                    if (used[j] || q->n != c->n || q->tex != c->tex || q->pltt != c->pltt || q->attr != c->attr)
                        continue;
                    float d = 0;
                    for (int i = 0; i < c->n; i++) {
                        float e = fabsf(q->x[i] - c->x[i]) + fabsf(q->y[i] - c->y[i]);
                        if (e > d)
                            d = e;
                    }
                    if (d < 0.8f * sz + 2.0f && d < 40.0f && d < dsp) {
                        dsp = d;
                        sp = j;
                    }
                }
            }
        if (seq >= 0 && sp >= 0 && sp != seq && dsp < 0.5f * dseq && dsp < 0.4f * sz)
            found = sp;
        else if (seq >= 0)
            found = seq;
        else
            found = sp;
        (void)best;
        cmatched[k] = 0;
        if (found < 0)
            continue;
        pi = found + 1;
        used[found] = 1;
        g_matched++;
        cmatched[k] = 1;
        vm_add(c, &pv[found]);
    }
    /* second pass, for what found no partner: animated sprites and textures change their texture every frame (the prince), so a polygon with the same attributes, vertex count and about the
       same size, close by, is taken whatever its texture; only when few polygons are left over (a scene change leaves all of them: nothing to do) */
    int left = 0;
    for (int k = 0; k < n; k++)
        if (!cmatched[k])
            left++;
    if (left > 0 && left <= 250)
        for (int k = 0; k < n; k++) {
            if (cmatched[k])
                continue;
            Poly *c = &out[k];
            float cw = 1e9f, ch = 1e9f, cx1 = -1e9f, cy1 = -1e9f;
            for (int i = 0; i < c->n; i++) {
                if (c->x[i] < cw)
                    cw = c->x[i];
                if (c->x[i] > cx1)
                    cx1 = c->x[i];
                if (c->y[i] < ch)
                    ch = c->y[i];
                if (c->y[i] > cy1)
                    cy1 = c->y[i];
            }
            float cwid = cx1 - cw + 0.5f, chei = cy1 - ch + 0.5f;
            int found = -1;
            float best = 24.0f;
            for (int j = 0; j < npv; j++) {
                const Poly *q = &pv[j];
                if (used[j] || q->n != c->n || q->attr != c->attr || ((q->tex >> 26) & 7) != ((c->tex >> 26) & 7))
                    continue;
                float qw = 1e9f, qh = 1e9f, qx1 = -1e9f, qy1 = -1e9f;
                for (int i = 0; i < q->n; i++) {
                    if (q->x[i] < qw)
                        qw = q->x[i];
                    if (q->x[i] > qx1)
                        qx1 = q->x[i];
                    if (q->y[i] < qh)
                        qh = q->y[i];
                    if (q->y[i] > qy1)
                        qy1 = q->y[i];
                }
                float qwid = qx1 - qw + 0.5f, qhei = qy1 - qh + 0.5f;
                if (qwid > cwid * 1.5f || cwid > qwid * 1.5f || qhei > chei * 1.5f || chei > qhei * 1.5f)
                    continue;
                float d = 0;
                for (int i = 0; i < c->n; i++) {
                    float e = fabsf(q->x[i] - c->x[i]) + fabsf(q->y[i] - c->y[i]);
                    if (e > d)
                        d = e;
                }
                if (d < best) {
                    best = d;
                    found = j;
                }
            }
            if (found < 0)
                continue;
            used[found] = 1;
            cmatched[k] = 1;
            g_matched++;
            vm_add(c, &pv[found]);
        }
    float f = 1.0f - t; /* the new frame moved back towards the previous one by f of the step */
    /* screen position, depth, 1/w and the view space position move together (the screen space effects - ambient occlusion, the torch light test - read the view positions at the
       screen positions, so the two must agree); colour and texture stay those of the new frame, and the lighting normals are reused from the new frame's render */
    static float np_[MAX_POLYS][MAX_VERTS][7]; /* looked up by the new positions, so every polygon is moved only after all lookups */
    for (int k = 0; k < n; k++) {
        Poly *c = &out[k];
        for (int i = 0; i < c->n; i++) {
            unsigned h = interp_vkey(c->x[i], c->y[i], c->z[i]);
            int tries = 0;
            np_[k][i][0] = c->x[i];
            np_[k][i][1] = c->y[i];
            np_[k][i][2] = c->z[i];
            np_[k][i][3] = c->iw[i];
            np_[k][i][4] = c->vx[i];
            np_[k][i][5] = c->vy[i];
            np_[k][i][6] = c->vz[i];
            while (vm[h].cnt &&
                   (fabsf(vm[h].x - c->x[i]) > 0.02f || fabsf(vm[h].y - c->y[i]) > 0.02f || fabsf(vm[h].z - c->z[i]) > 0.0003f) &&
                   tries++ < 8)
                h = (h + 1) & (VS - 1);
            if (tries >= 8 || !vm[h].cnt)
                continue;
            float r = f / vm[h].cnt;
            np_[k][i][0] += vm[h].dx * r;
            np_[k][i][1] += vm[h].dy * r;
            np_[k][i][2] += vm[h].dz * r;
            np_[k][i][3] += vm[h].diw * r;
            np_[k][i][4] += vm[h].dvx * r;
            np_[k][i][5] += vm[h].dvy * r;
            np_[k][i][6] += vm[h].dvz * r;
        }
    }
    for (int k = 0; k < n; k++)
        for (int i = 0; i < out[k].n; i++) {
            out[k].x[i] = np_[k][i][0];
            out[k].y[i] = np_[k][i][1];
            out[k].z[i] = np_[k][i][2];
            out[k].iw[i] = np_[k][i][3];
            out[k].vx[i] = np_[k][i][4];
            out[k].vy[i] = np_[k][i][5];
            out[k].vz[i] = np_[k][i][6];
        }
}
static void tick_trace(
    void) { /* PC_TRACE_TICK: how much the 3D frame changes from one VBlank to the next (even / odd ticks: 0 and X without interpolation, X/2 and X/2 with it) */
    static uint32_t *last;
    static double acc[2];
    static unsigned n;
    if (!front_buf)
        return;
    size_t cnt = (size_t)RW * RH;
    if (!last)
        last = (uint32_t *)calloc((size_t)WIDE_W * rs * RH, 4);
    double d = 0;
    for (size_t i = 0; i < cnt; i += 7) {
        uint32_t a = front_buf[i], b = last[i];
        d += abs((int)((a >> 16) & 255) - (int)((b >> 16) & 255)) + abs((int)((a >> 8) & 255) - (int)((b >> 8) & 255)) +
             abs((int)(a & 255) - (int)(b & 255));
    }
    memcpy(last, front_buf, cnt * 4);
    acc[n & 1] += d / (cnt / 7);
    if (pc_env->trace_tickseq && n >= 2400 && n < 2480)
        fprintf(stderr, "[tseq] %.1f\n", d / (cnt / 7));
    if (++n % 240 == 0) {
        fprintf(stderr, "[tick] mean change per VBlank: even %.3f odd %.3f\n", acc[0] / 120, acc[1] / 120);
        acc[0] = acc[1] = 0;
    }
}
void pc_gx_tick(void) { /* once per VBlank, before the compositor looks at the 3D frame */
    if (pq_n) {
        pthread_mutex_lock(&fb_mtx);
        int last = -1;
        while (pq_n > 0 && pq[0].tick <= pc_frame) {
            last = pq[0].slot;
            memmove(&pq[0], &pq[1], (size_t)(pq_n - 1) * sizeof pq[0]);
            pq_n--;
        } /* the latest one that is due */
        if (last >= 0) {
            memcpy(front_buf, pool_front[last], (size_t)RW * RH * 4);
            memcpy(low_buf, pool_low[last], sizeof low_buf);
        }
        pthread_mutex_unlock(&fb_mtx);
    }
    if (pc_env->trace_tick)
        tick_trace();
    if (0) {
        static unsigned n;
        unsigned h = frame_hash(front_buf);
        if (n++ > 2400 && n < 2460)
            fprintf(stderr, "[order] f%u %c%u\n", pc_frame, h == ord_hash[0] ? (char)77 : h == ord_hash[1] ? (char)70 : (char)63, ord_id);
    }
}
