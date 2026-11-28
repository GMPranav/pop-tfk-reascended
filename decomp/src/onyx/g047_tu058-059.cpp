typedef unsigned char u8;
typedef unsigned short u16;
typedef unsigned int u32;

struct VCall8 {
    virtual void v0(); virtual void v1();
    virtual void v2(int x);
};

extern "C" {
void func_0208e00c(void *, int x, VCall8 *o, int, int, int, int, int, int z) {
    o->v2(x + z);
}
}

extern "C" {
void *func_02094a60();
int func_0208af38(int, int, int, int, int, int, int, int, int);
void func_02001974();

// a helper from a shared header (identical copies exist in ~37 translation units): query the manager with nine
// arguments, five of which are zero stack words
#pragma optimize_for_size on
void func_0208af5c() {
    void *o = func_02094a60();
    if (func_0208af38(2, 1, *(int *)((char *)o + 0x344), 0, 0, 0, 0, 0, 0))
        func_02001974();
}
#pragma optimize_for_size reset
}

// ---- request manager singleton (data_021440bc): +8 holds the active request object
struct Triple { int a, b, c; };

struct MgrObjA {
    virtual void v0(); virtual void v1();
    virtual Triple v2(int h, int *loc);
    virtual void v3();
    virtual int v4();
    char pad[0x20 - 4];
    u8 busy;
};
struct MgrA { char pad[8]; MgrObjA *obj; };

struct MgrObjB {
    virtual void v0();
    virtual void v1(int h, int *loc, int a1, int a2);
    virtual void v2(); virtual void v3();
    virtual int v4(int a0);
    char pad[0x20 - 4];
    u8 busy;
};
struct MgrB { char pad[8]; MgrObjB *obj; };

extern char data_021440bc[];

extern "C" {
// NOT MATCHING (8 of 22 words; same length): the original keeps the manager pointer in r2 / flag in r12 (register numbering only)
Triple func_020906e4() {
    int loc;
    ((MgrA *)data_021440bc)->obj->busy = 1;
    int h = ((MgrA *)data_021440bc)->obj->v4();
    return ((MgrA *)data_021440bc)->obj->v2(h, &loc);
}

void func_02090610(int a0, int a1, int a2) {
    int loc;
    ((MgrB *)data_021440bc)->obj->busy = 0;
    int h = ((MgrB *)data_021440bc)->obj->v4(a0);
    ((MgrB *)data_021440bc)->obj->v1(h, &loc, a1, a2);
}
}

// twin of func_020033a0 -> func_0208ae98 (tools/twins.py)

extern "C" {
void func_020023c8(void *a, void *b);
void *func_0208ae98(char *t) {
    if (*(int *)(t + 4) != 0)
        func_020023c8(t, t + 4);
    return t;
}
}
// end twin func_0208ae98

// twin of func_020043d4 -> func_0208da54 (tools/twins.py)
struct IntArray_0208da54 { int pad[2]; int index; int *base; };
extern "C" {

void func_0208da54(int **out, IntArray_0208da54 *a) { *out = a->base + a->index; }
}
// end twin func_0208da54

// twin of func_02009f90 -> func_0208fcd4 (tools/twins.py)

extern "C" {

int func_0208fcd4(void *, u32 *a, char *b) { return *a < *(u32 *)(b + 0x10); }
}
// end twin func_0208fcd4

// twin of func_02014a3c -> func_0208ff40 (tools/twins.py)

extern "C" {

void func_0208ff40(int *d, int *s) {
    d[0] = s[0];
    d[1] = s[1];
}
}
// end twin func_0208ff40

// twin of func_0202648c -> func_0208ef58 (tools/twins.py)
struct PtrHolder_0208ef58 { char *p; };
extern "C" {
extern char data_02121afc[];
void func_02064da8(void *, void *);
extern char data_0212910c[];
char *func_0208ef58(PtrHolder_0208ef58 *h) {
    if (h->p == 0)
        func_02064da8(data_02121afc, data_0212910c);
    return h->p + 16;
}
}
// end twin func_0208ef58

// twin of func_0208af5c -> func_0208c144 (tools/twins.py)

extern "C" {
int func_0208c11c(int, int, int, int, int, int, int, int, int);
void func_0208c1b0();
#pragma optimize_for_size on
void func_0208c144() {
    void *o = func_02094a60();
    if (func_0208c11c(2, 1, *(int *)((char *)o + 0x344), 0, 0, 0, 0, 0, 0))
        func_0208c1b0();
}
#pragma optimize_for_size reset
}
// end twin func_0208c144

// twin of func_0208af5c -> func_0208dcb8 (tools/twins.py)

extern "C" {
int func_0208dc94(int, int, int, int, int, int, int, int, int);
void func_0208dd00();
#pragma optimize_for_size on
void func_0208dcb8() {
    void *o = func_02094a60();
    if (func_0208dc94(2, 1, *(int *)((char *)o + 0x344), 0, 0, 0, 0, 0, 0))
        func_0208dd00();
}
#pragma optimize_for_size reset
}
// end twin func_0208dcb8

// twin of func_0208af5c -> func_0208e920 (tools/twins.py)

extern "C" {
int func_0208e8fc(int, int, int, int, int, int, int, int, int);
void func_0208e8b4();
#pragma optimize_for_size on
void func_0208e920() {
    void *o = func_02094a60();
    if (func_0208e8fc(2, 1, *(int *)((char *)o + 0x344), 0, 0, 0, 0, 0, 0))
        func_0208e8b4();
}
#pragma optimize_for_size reset
}
// end twin func_0208e920

// twin of func_0208af5c -> func_0208eb8c (tools/twins.py)

extern "C" {
int func_0208eaf8(int, int, int, int, int, int, int, int, int);
void func_0208eb1c();
#pragma optimize_for_size on
void func_0208eb8c() {
    void *o = func_02094a60();
    if (func_0208eaf8(2, 1, *(int *)((char *)o + 0x344), 0, 0, 0, 0, 0, 0))
        func_0208eb1c();
}
#pragma optimize_for_size reset
}
// end twin func_0208eb8c

// twin of func_02009fe4 -> func_0208d8c0 (tools/twins.py)

extern "C" {
void func_0208dbcc(void *p);
void *func_0208d8c0(void *t, void *src) {
    ((char **)t)[0] = (char *)func_02094a60() + 280;
    func_0208dbcc(t);
    ((void **)t)[0] = ((void **)src)[1];
    return t;
}
}
// end twin func_0208d8c0

#include "onyx/g047_tu058-059.inc" // generated by tools/gen_trivial.py
