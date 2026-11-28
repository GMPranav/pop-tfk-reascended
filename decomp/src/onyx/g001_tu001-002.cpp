// Onyx engine, group g001 (TU 1-2): small leaf accessors.
// Names are the address-based symbols from config/arm9/symbols.txt until the
// real names are known.
typedef unsigned char u8;
typedef unsigned short u16;
typedef unsigned int u32;

struct Vec3i { int x, y, z; };

struct IntArray { int pad[2]; int index; int *base; };

struct Obj {
    char pad0[0x28];
    int field28;
    int field2c;
    char pad30[0x0c];
    u8 flag3c;
    u8 flag3d;
    u8 flag3e;
    char pad3f[0x99];
    u16 word_d8;
};

struct Thing {
    void *vtbl;
    int sub4[3];
    int sub10[2];
    int f18, f1c, f20, f24, f28, f2c;
    int sub30[3];
    char pad3c;
    u8 f3d, f3e;
};

extern "C" {

extern char data_02121ab8[];
Thing *func_0200404c(Thing *t);
Thing *func_02004070(Thing *t);
void  func_020043e8(Thing *t, int *p);
void  func_020016bc(int *p);
int   func_02094a60();
void  func_0206fa64(void *p);
void  func_0200526c(int *p);
void  func_02005278(int *p);

void func_02004364(Obj *o, u16 v) { o->word_d8 = v; }
u16  func_02004a84(Obj *o)        { return o->word_d8; }
u8   func_02004fbc(Obj *o)        { return o->flag3c; }

int  func_020043cc(int *p)        { return *p; }
void func_020043d4(int **out, IntArray *a) { *out = a->base + a->index; }
void func_02004874(int *dst, int *src) { *dst = *src; }
void func_020049f0(Vec3i *dst, Vec3i *src) { dst->x = src->x; dst->y = src->y; dst->z = src->z; }

int *func_02004a8c(int *r, int *a, int *b) { *r = *a - *b; return r; }
int *func_02004be4(int *r, int *a, int *b) { *r = *a + *b; return r; }
void func_02004aa0(int *r, int *a) {
    int v = *a;
    *r = v;
    if (v < 0) *r = -v;
}

int  func_0200525c() { return -1; }
int  func_02005264() { return 0; }
int  func_02005bbc() { return 0; }

void func_0200526c(int *p) { p[2] = 0; }
void func_02005278(int *p) { p[1] = 0; p[3] = 0; p[2] = 0; }


Thing *func_02003ff8(Thing *t) {
    t->vtbl = data_02121ab8;
    func_0200404c((Thing *)&t->sub4);
    t->f20 = 0; t->f24 = 0; t->f28 = 0; t->f2c = 0;
    func_020016bc(t->sub30);
    t->f3d = 0; t->f3e = 0; t->f18 = 0; t->f1c = 0;
    return t;
}

Thing *func_02004070(Thing *t) {
    func_0200526c((int *)t);
    func_0200526c((int *)t);
    func_020043e8(t, (int *)t + 3);
    func_02005278((int *)t);
    return t;
}
Thing *func_020040a0(Thing *t) { func_02004070((Thing *)((int *)t + 1)); return t; }
Thing *func_020040b8(Thing *t) { func_02004070((Thing *)((int *)t + 1)); func_0206fa64(t); return t; }

Thing *func_0200404c(Thing *t) {
    t->vtbl = (void *)(func_02094a60() + 280);
    func_02005278((int *)t);
    return t;
}
}

// ---- fixed point (fx32, 20.12) helpers: products are rounded, divisions go to libfx
static inline int FxMul(int a, int b) { return (int)(((long long)a * b + 0x800LL) >> 12); }

extern "C" {
int *func_02004880(int *dst, float v);
int func_020714b8(int num, int den);

int *func_02004a5c(int *r, int *a, int *b) {
    int v = *a;
    *r = v;
    *r = FxMul(v, *b);
    return r;
}

int func_020052b4(int *r, int *a, int *b) {
    *r = *a;
    int q = func_020714b8(*r, *b);
    *r = q;
    return q;
}

int *func_0200528c(int *r, float a, int *b) {
    int t;
    func_02004880(&t, a);
    return func_02004a5c(r, &t, b);
}

int func_020052d8(int *r, float a, int *b) {
    int t;
    func_02004880(&t, a);
    return func_020052b4(r, &t, b);
}
}

extern "C" {

void func_02004ab8(int *out, int *a, int *b) {
    func_020016bc(out);
    int r0, ta0, tb0;
    tb0 = b[0];
    ta0 = a[0];
    func_02004a8c(&r0, &ta0, &tb0);
    out[0] = r0;
    int r1, ta1, tb1;
    tb1 = b[1];
    ta1 = a[1];
    func_02004a8c(&r1, &ta1, &tb1);
    out[1] = r1;
    int r2, ta2, tb2;
    tb2 = b[2];
    ta2 = a[2];
    func_02004a8c(&r2, &ta2, &tb2);
    out[2] = r2;
}
}

extern "C" {
void func_02004b50(int *out, int *a, int *b) {
    int sum, p0, a0, b0, p1, a1, b1, p2, a2, b2;
    b2 = b[2];
    a2 = a[2];
    b1 = b[1];
    a1 = a[1];
    b0 = b[0];
    a0 = a[0];
    func_02004a5c(&p0, &a0, &b0);
    func_02004a5c(&p1, &a1, &b1);
    func_02004be4(&sum, &p0, &p1);
    func_02004a5c(&p2, &a2, &b2);
    func_02004be4(out, &sum, &p2);
}
}

extern "C" {
extern char data_02121afc[];
extern char data_02121ae8[];
extern char data_02121ad4[];
void func_02064da8(void *, void *);

struct IntList { char pad[0x18]; u32 count; int *items; };

static inline int *IntListAt(IntList *v, u32 i) {
    if (v->count == 0)
        func_02064da8(data_02121afc, data_02121ae8);
    if (i >= v->count)
        func_02064da8(data_02121afc, data_02121ad4);
    return v->items + i;
}

int func_02005998(IntList *v) {
    return *IntListAt(v, 0);
}
}

extern "C" {
// float -> fx32 (20.12) with round-to-nearest (half away from zero)
int *func_02004880(int *dst, float v) {
    float t;
    if (v > 0.0f)
        t = 0.5f + 4096.0f * v;
    else
        t = 4096.0f * v - 0.5f;
    *dst = (int)t;
    return dst;
}
}

// twin of func_02005998 -> func_02004a0c (tools/twins.py)
struct IntList_02004a0c { char pad[0x18]; u32 count; int *items; };
static inline int *IntListAt_02004a0c(IntList_02004a0c *v, u32 i) {
    if (v->count == 0)
        func_02064da8(data_02121afc, data_02121ae8);
    if (i >= v->count)
        func_02064da8(data_02121afc, data_02121ad4);
    return v->items + i;
}
extern "C" {

int func_02004a0c(IntList_02004a0c *v) {
    return *IntListAt_02004a0c(v, 0);
}
}
// end twin func_02004a0c

// twin of func_0200d390 -> func_02005658 (tools/twins.py)

extern "C" {
void *func_02005300(void *);
void * func_02005658(void *p) { func_02005300(p); func_0206fa64(p); return p; }
}
// end twin func_02005658

// twin of func_02003370 -> func_02005644 (tools/twins.py)

extern "C" {

void * func_02005644(void *p) { func_02005300(p); return p; }
}
// end twin func_02005644

#include "onyx/g001_tu001-002.inc" // generated by tools/gen_trivial.py
