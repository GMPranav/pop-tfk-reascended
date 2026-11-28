typedef unsigned char u8;
typedef unsigned short u16;
typedef unsigned int u32;

struct Quad { int a, b, c, d; };

extern "C" {
void func_0202c648(char *p, int i) { ((int *)(p + 0x3c4))[i] = 0x02710000; }
void func_02027e64(Quad *d, Quad *s) { *d = *s; }
#pragma optimize_for_size on
// zero-fill of 4 ints: the original is an inlined "fill [first,last) with v" loop (v = 0), not a hand loop
static inline void FillN(int *first, int *last, int v) {
    do { *first++ = v; } while (first < last);
}
int *func_02027e48(int *p) {
    FillN(p, p + 4, 0);
    return p;
}
#pragma optimize_for_size reset
}

extern "C" {
void func_020016bc(int *p);
void func_0200f164(int *r, int *a);

void func_02029b2c(int *out, int *in, int *s) {
    func_020016bc(out);
    int t0, t1, t2;
    t0 = in[0];
    func_0200f164(&t0, s);
    out[0] = t0;
    t1 = in[1];
    func_0200f164(&t1, s);
    out[1] = t1;
    t2 = in[2];
    func_0200f164(&t2, s);
    out[2] = t2;
}
}

extern "C" {
void func_0202ac54(int *a, int *b) {
    a[0] = a[0] + b[0];
    a[1] = a[1] + b[1];
    a[2] = a[2] + b[2];
}
}

extern "C" {
void func_020268f8(int *p, int mode);

// NOT MATCHING (6 of 19 words differ, schedule only): the original loads p[0],p[1] first (r2,r1), then v.a, then stores.
// Tried: locals in every declaration order (tools/declsearch.py), struct copies, inline copy helpers, size mode.
struct IntPair { int a, b; };

#pragma optimize_for_size on
void func_02029398(int *p, IntPair v) {
    func_020268f8(p, 3);
    p[2] = p[0];
    p[3] = p[1];
    p[0] = v.a;
    p[1] = v.b;
    func_020268f8(p, 2);
}
#pragma optimize_for_size reset
}

extern "C" {
int **func_0200fe14(void *v, int i);
char *func_020afd5c(void *p);
void func_020049f0(void *dst, void *src);
void *func_02026fe8(void *in);
void func_0200168c(void *dst, void *src);

#pragma optimize_for_size on
void func_0202c724(void *out, char *in) {
    if (*(int *)((char *)*func_0200fe14(in + 16, 0) + 0x114) != 0) {
        int v[3];
        func_020016bc(v);
        func_020049f0(v, func_020afd5c(*func_0200fe14(in + 16, 0)) + 36);
        func_0200168c(out, v);
    } else {
        func_0200168c(out, func_02026fe8(in));
    }
}
#pragma optimize_for_size reset
}

extern "C" {
void *func_02026d30(void *list, void *self);
void func_02026d6c(void *p);
void func_02004ab8(void *out, void *a, void *b);
void *func_020a8294(void *obj, void *v, void *p, int k);
void *func_020a8228(void *obj, void *v, void *p);

// builds three temporaries (the 4-word one is dead except for its constructor call) and starts a timed effect
void *func_0202b0e0(char *self, void *a, void *b, int w) {
    void *obj = func_02026d30(*(void **)(self + 0xa0), self);
    int v4[4], v2[3], v1[3], v3[3];
    func_02026d6c(v1);
    func_020049f0(v1, a);
    func_020049f0(v2, b);
    func_02004ab8(v3, v2, v1);
    func_020049f0(v4, v3);
    v4[3] = w;
    return func_020a8294(obj, v1, self + 560, -1);
}

void *func_0202b164(char *self, void *a, void *b, int w) {
    void *obj = func_02026d30(*(void **)(self + 0xa0), self);
    int v4[4], v2[3], v1[3], v3[3];
    func_02026d6c(v1);
    func_020049f0(v1, a);
    func_020049f0(v2, b);
    func_02004ab8(v3, v2, v1);
    func_020049f0(v4, v3);
    v4[3] = w;
    return func_020a8228(obj, v1, self + 592);
}
}

extern "C" {
int func_0202c62c(char *p, int i, int *q) { return ((int *)(p + 0x3c4))[i] <= *q; }
}

// twin of func_020034b0 -> func_020285f8 (tools/twins.py)
struct Obj34_020285f8 {
    virtual void v0(); virtual void v1(); virtual void v2(); virtual int v3();
    int f4, f8, fc, f10;
    u8 f14;
};
extern "C" {
void func_02028648(void *t);
void func_020285f8(Obj34_020285f8 *t) {
    if (!t->v3()) return;
    func_02028648(t);
    t->f14 = 0;
    t->f10 = 0;
    t->fc = 0;
    t->f8 = 0;
}
}
// end twin func_020285f8

// twin of func_02003528 -> func_02028670 (tools/twins.py)
struct ListNodeA_02028670 { int f0, f4; ListNodeA_02028670 *next; ListNodeA_02028670 *prev; ListNodeA_02028670 *owner; };
extern "C" {

void func_02028670(ListNodeA_02028670 *n) {
    n->next = n->owner->next;
    n->prev = n->owner;
    n->owner->next = n;
    n->next->prev = n;
}
}
// end twin func_02028670

// twin of func_02003528 -> func_0202fcc4 (tools/twins.py)
struct ListNodeA_0202fcc4 { int f0, f4; ListNodeA_0202fcc4 *next; ListNodeA_0202fcc4 *prev; ListNodeA_0202fcc4 *owner; };
extern "C" {

void func_0202fcc4(ListNodeA_0202fcc4 *n) {
    n->next = n->owner->next;
    n->prev = n->owner;
    n->owner->next = n;
    n->next->prev = n;
}
}
// end twin func_0202fcc4

// twin of func_02003550 -> func_02028698 (tools/twins.py)
struct ListNodeA_02028698 { int f0, f4; ListNodeA_02028698 *next; ListNodeA_02028698 *prev; ListNodeA_02028698 *owner; };
extern "C" {

void func_02028698(ListNodeA_02028698 *n) {
    n->next = n->owner;
    n->prev = n->owner->prev;
    n->owner->prev = n;
    n->prev->next = n;
}
}
// end twin func_02028698

// twin of func_02003550 -> func_0202fcec (tools/twins.py)
struct ListNodeA_0202fcec { int f0, f4; ListNodeA_0202fcec *next; ListNodeA_0202fcec *prev; ListNodeA_0202fcec *owner; };
extern "C" {

void func_0202fcec(ListNodeA_0202fcec *n) {
    n->next = n->owner;
    n->prev = n->owner->prev;
    n->owner->prev = n;
    n->prev->next = n;
}
}
// end twin func_0202fcec

// twin of func_0200d2e8 -> func_020286c0 (tools/twins.py)

extern "C" {
extern char data_02125c8c[];
extern char data_02125cb0[];
void *func_020286c0(void **t) {
    t[0] = data_02125c8c;
    t[1] = data_02125cb0;
    func_020285f8((Obj34_020285f8 *)t);
    return t;
}
}
// end twin func_020286c0

// twin of func_0200d2e8 -> func_0202f97c (tools/twins.py)

extern "C" {

void *func_0202f97c(void **t) {
    t[0] = data_02125c8c;
    t[1] = data_02125cb0;
    func_020285f8((Obj34_020285f8 *)t);
    return t;
}
}
// end twin func_0202f97c

// twin of func_0200f444 -> func_02028804 (tools/twins.py)

extern "C" {
int func_020052b4(int *r, int *a, int *b);
extern char *data_02129720;
void func_02028804(int *out) {
    int one = 4096;
    func_020052b4(out, &one, (int *)(data_02129720 + 8));
}
}
// end twin func_02028804

#include "onyx/g024_tu032-034.inc" // generated by tools/gen_trivial.py
