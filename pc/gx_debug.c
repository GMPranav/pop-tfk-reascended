/* Diagnostics of the 3D engine: polygon dumps and the flicker and camera traces. */
#include "gx_internal.h"

volatile int pc_dump_req; /* F9 in the window: write this frame's polygons to polydump.txt (debug aid for lighting / material problems) */
void dump_polys(void) {
    char path[512];
    snprintf(path, sizeof path, "%s/polydump.txt", pc_game_dir);
    FILE *f = fopen(path, "w");
    if (!f)
        return;
    fprintf(f,
            "frame %u polys %d proj m0 %.4f m5 %.4f\n# k n tex pltt attr | fmt wxh pmode alpha pid | bbox x0 y0 x1 y1 | avg rgb | mat crc "
            "hd | tex crc\n",
            pc_frame, npolys, proj.m[0], proj.m[5]);
    for (int k = 0; k < npolys; k++) {
        const Poly *p = &polys[k];
        float x0 = 1e9f, y0 = 1e9f, x1 = -1e9f, y1 = -1e9f, r = 0, g = 0, b = 0;
        for (int i = 0; i < p->n; i++) {
            if (p->x[i] < x0)
                x0 = p->x[i];
            if (p->x[i] > x1)
                x1 = p->x[i];
            if (p->y[i] < y0)
                y0 = p->y[i];
            if (p->y[i] > y1)
                y1 = p->y[i];
            r += p->r[i];
            g += p->g[i];
            b += p->b[i];
        }
        const GlMat *m = gl_material_for(p);
        int cok;
        uint32_t pcrc = gl_poly_crc(p, &cok);
        fprintf(f, "%d %d %08x %x %08x | %u %dx%d %d %d %d | %.0f %.0f %.0f %.0f | %.0f %.0f %.0f | %08x %d | %08x\n", k, p->n, p->tex,
                p->pltt, p->attr, (p->tex >> 26) & 7, 8 << ((p->tex >> 20) & 7), 8 << ((p->tex >> 23) & 7), (p->attr >> 4) & 3,
                (p->attr >> 16) & 31, (p->attr >> 24) & 63, x0, y0, x1, y1, r / p->n, g / p->n, b / p->n, m ? m->crc : 0, p->hd != 0,
                cok ? pcrc : 0);
    }
    fclose(f);
    fprintf(stderr, "[dump] %s (%d polys)\n", path, npolys);
}
/* game/flicker_trace.txt: per swap, every polygon class (texture, palette, vertex count, alpha, mode) is counted. A count (or its HD / material state) that goes A,B,A over three
   consecutive swaps is a flicker candidate and is logged with the cause that is visible from here; so is a swap gap that goes A,B,A. PC_NOFLICKERLOG=1 disables it. */
void flicker_log(void) {
    static struct {
        uint32_t tp, pl, k2;
        int c[3], hd[3];
        uint32_t mat[3];
        int used;
        unsigned last_logged;
    } T[2048];
    static unsigned lastf = ~0u, gaps[3], lines;
    static FILE *lf;
    static int off = -1;
    if (off < 0)
        off = !pc_diag();
    if (off || pc_frame == lastf || lines > 80000)
        return;
    lastf = pc_frame;
    for (int i = 0; i < 2048; i++)
        if (T[i].used) {
            T[i].c[2] = T[i].c[1];
            T[i].c[1] = T[i].c[0];
            T[i].c[0] = 0;
            T[i].hd[2] = T[i].hd[1];
            T[i].hd[1] = T[i].hd[0];
            T[i].hd[0] = 0;
            T[i].mat[2] = T[i].mat[1];
            T[i].mat[1] = T[i].mat[0];
            T[i].mat[0] = 0;
        }
    for (int k = 0; k < npolys; k++) {
        const Poly *p = &polys[k];
        uint32_t k2 = (uint32_t)p->n | ((p->attr >> 16 & 31) << 8) | ((p->attr >> 4 & 3) << 16);
        uint32_t h = (p->tex * 2654435761u ^ p->pltt * 40503u ^ k2 * 97u) >> 21;
        int i = (int)h, probes = 0;
        while (T[i].used && !(T[i].tp == p->tex && T[i].pl == p->pltt && T[i].k2 == k2) && probes++ < 2048)
            i = (i + 1) & 2047;
        if (probes >= 2048)
            continue;
        if (!T[i].used) {
            T[i].used = 1;
            T[i].tp = p->tex;
            T[i].pl = p->pltt;
            T[i].k2 = k2;
        }
        const GlMat *m = gl_material_for(p);
        T[i].c[0]++;
        if (p->hd)
            T[i].hd[0] = 1;
        if (m)
            T[i].mat[0] = m->crc | 1;
    }
    if (!lf) {
        lf = pc_trace_open("flicker_trace.txt");
        if (lf)
            fprintf(lf, "# f = swap frame | cnt = polygons of that class in the last 3 swaps (newest first) | hd = HD texture found | mat "
                        "= material crc\n");
    }
    if (!lf)
        return;
    for (int i = 0; i < 2048; i++)
        if (T[i].used && pc_frame > 3) {
            int cnt_flip = T[i].c[0] == T[i].c[2] && T[i].c[1] != T[i].c[0],
                hd_flip = T[i].c[0] && T[i].c[1] && T[i].c[2] && T[i].hd[0] == T[i].hd[2] && T[i].hd[1] != T[i].hd[0],
                mat_flip = T[i].c[0] && T[i].c[1] && T[i].c[2] && T[i].mat[0] == T[i].mat[2] && T[i].mat[1] != T[i].mat[0];
            if (!(cnt_flip || hd_flip || mat_flip) || T[i].last_logged + 2 > pc_frame)
                continue;
            T[i].last_logged = pc_frame;
            lines++;
            fprintf(lf,
                    "f%u %s%s%s tex %08x (fmt %u %dx%d) pltt %x n=%u alpha %u mode %u | cnt %d %d %d | hd %d %d %d | mat %08x %08x %08x\n",
                    pc_frame, cnt_flip ? "COUNT " : "", hd_flip ? "HD " : "", mat_flip ? "MAT " : "", T[i].tp, (T[i].tp >> 26) & 7,
                    8 << ((T[i].tp >> 20) & 7), 8 << ((T[i].tp >> 23) & 7), T[i].pl, T[i].k2 & 255, (T[i].k2 >> 8) & 31, T[i].k2 >> 16,
                    T[i].c[0], T[i].c[1], T[i].c[2], T[i].hd[0], T[i].hd[1], T[i].hd[2], T[i].mat[0], T[i].mat[1], T[i].mat[2]);
        }
    gaps[2] = gaps[1];
    gaps[1] = gaps[0];
    gaps[0] = pc_frame - last_swap_frame;
    if (pc_frame > 5 && gaps[0] == gaps[2] && gaps[1] != gaps[0] && lines < 80000) {
        lines++;
        fprintf(lf, "f%u SWAPGAP %u %u %u (npolys %d)\n", pc_frame, gaps[0], gaps[1], gaps[2], npolys);
    }
    {
        static int last_np[3];
        last_np[2] = last_np[1];
        last_np[1] = last_np[0];
        last_np[0] = npolys;
        if (pc_frame > 5 && last_np[0] == last_np[2] && abs(last_np[1] - last_np[0]) > 2 && lines < 80000) {
            lines++;
            fprintf(lf, "f%u NPOLYS %d %d %d\n", pc_frame, last_np[0], last_np[1], last_np[2]);
        }
    }
    fflush(lf);
}
/* game/camera_trace.txt (boss arena only): per frame the projection and, per texture, the mean view-space position of its polygons: the two halves of the arena are two cameras, and this tells how they relate */
void camera_log(void) {
    static FILE *tf;
    static unsigned frames;
    static int gap;
    if (!pc_gx_narrow) {
        gap++;
        if (gap > 90)
            frames = 0;
        return;
    }
    gap = 0;
    if (frames >= 16 || !pc_diag())
        return;
    frames++;
    if (!tf) {
        tf = pc_trace_open("camera_trace.txt");
    }
    if (!tf)
        return;
    fprintf(tf, "frame %u npolys %d proj m0 %.4f m5 %.4f m8 %.4f m9 %.4f m10 %.4f m14 %.4f m11 %.1f m15 %.1f\n", pc_frame, npolys,
            frame_proj.m[0], frame_proj.m[5], frame_proj.m[8], frame_proj.m[9], frame_proj.m[10], frame_proj.m[14], frame_proj.m[11],
            frame_proj.m[15]);
    struct {
        uint32_t tex, pl;
        int n;
        double x, y, z;
    } cl[256];
    int ncl = 0;
    for (int k = 0; k < npolys; k++) {
        const Poly *p = &polys[k];
        int c = -1;
        for (int q = 0; q < ncl; q++)
            if (cl[q].tex == p->tex && cl[q].pl == p->pltt) {
                c = q;
                break;
            }
        if (c < 0) {
            if (ncl == 256)
                continue;
            c = ncl++;
            cl[c].tex = p->tex;
            cl[c].pl = p->pltt;
            cl[c].n = 0;
            cl[c].x = cl[c].y = cl[c].z = 0;
        }
        for (int i = 0; i < p->n; i++) {
            cl[c].x += p->vx[i];
            cl[c].y += p->vy[i];
            cl[c].z += p->vz[i];
            cl[c].n++;
        }
    }
    for (int q = 0; q < ncl; q++)
        if (cl[q].n >= 6)
            fprintf(tf, "  tex %08x pltt %x verts %d mean view %.2f %.2f %.2f\n", cl[q].tex, cl[q].pl, cl[q].n, cl[q].x / cl[q].n,
                    cl[q].y / cl[q].n, cl[q].z / cl[q].n);
    fflush(tf);
}
