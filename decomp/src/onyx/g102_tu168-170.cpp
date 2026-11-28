typedef unsigned char u8;
typedef unsigned short u16;
typedef unsigned int u32;

extern "C" {
int func_02105d6c(void *t);

int func_02105d54(char *t) {
    int i = func_02105d6c(t);
    return ((int *)(t + 0x5a0))[i];
}
}

struct ByteBlock { int pad0; u32 size; int pad8; char *base; };
struct ByteWriter { int pad0; ByteBlock *blk; };

extern "C" {
void func_02096ae8(ByteWriter *w, u32 n);
void func_020fec6c(ByteWriter *w, u32 n);
void MI_CpuCopy8(void *src, void *dst, u32 n);

// append n bytes from src to the writer's buffer (src may point inside the buffer being grown)
void func_020febb4(ByteWriter *w, char *src, u32 n) {
    if (n == 0) return;
    ByteBlock *b = w->blk;
    if (b != 0) {
        char *base = b->base;
        if (src >= base && src < base + b->size) {
            func_02096ae8(w, n);
            src = w->blk->base + (src - base);
        } else {
            func_02096ae8(w, n);
        }
    } else {
        func_020fec6c(w, n);
    }
    MI_CpuCopy8(src, w->blk->base + w->blk->size, n);
    w->blk->size += n;
}
}

// twin of func_0200404c -> func_020fa84c (tools/twins.py)
struct Thing_020fa84c {
    void *vtbl;
    int sub4[3];
    int sub10[2];
    int f18, f1c, f20, f24, f28, f2c;
    int sub30[3];
    char pad3c;
    u8 f3d, f3e;
};
extern "C" {
int   func_02094a60();
void  func_020fadfc(int *p);
Thing_020fa84c *func_020fa84c(Thing_020fa84c *t) {
    t->vtbl = (void *)(func_02094a60() + 280);
    func_020fadfc((int *)t);
    return t;
}
}
// end twin func_020fa84c

// twin of func_02009f90 -> func_02109068 (tools/twins.py)

extern "C" {

int func_02109068(void *, u32 *a, char *b) { return *a < *(u32 *)(b + 0x10); }
}
// end twin func_02109068

// twin of func_02014a3c -> func_020fa02c (tools/twins.py)

extern "C" {

void func_020fa02c(int *d, int *s) {
    d[0] = s[0];
    d[1] = s[1];
}
}
// end twin func_020fa02c

// twin of func_02014a3c -> func_020fa048 (tools/twins.py)

extern "C" {

void func_020fa048(int *d, int *s) {
    d[0] = s[0];
    d[1] = s[1];
}
}
// end twin func_020fa048

// twin of func_02014a3c -> func_02109958 (tools/twins.py)

extern "C" {

void func_02109958(int *d, int *s) {
    d[0] = s[0];
    d[1] = s[1];
}
}
// end twin func_02109958

// twin of func_0200fe14 -> func_020fb4d0 (tools/twins.py)
struct IntVec_020fb4d0 { int pad0[2]; u32 count; int *base; };
extern "C" {
extern char data_02121afc[];
extern char data_0213393c[];
extern char data_02133914[];
void func_02064da8(void *, void *);
int *func_020fb4d0(IntVec_020fb4d0 *v, u32 i) {
    if (v->count == 0)
        func_02064da8(data_02121afc, data_0213393c);
    if (i >= v->count)
        func_02064da8(data_02121afc, data_02133914);
    return v->base + i;
}
}
// end twin func_020fb4d0

// twin of func_0208e00c -> func_020fe938 (tools/twins.py)
struct VCall8_020fe938 {
    virtual void v0(); virtual void v1();
    virtual void v2(int x);
};
extern "C" {

void func_020fe938(void *, int x, VCall8_020fe938 *o, int, int, int, int, int, int z) {
    o->v2(x + z);
}
}
// end twin func_020fe938

// twin of func_02005278 -> func_020fadfc (tools/twins.py)

extern "C" {

void func_020fadfc(int *p) { p[1] = 0; p[3] = 0; p[2] = 0; }
}
// end twin func_020fadfc

// twin of func_0208af5c -> func_020f6dd0 (tools/twins.py)

extern "C" {
int func_020f6dac(int, int, int, int, int, int, int, int, int);
void func_020f6e18();
#pragma optimize_for_size on
void func_020f6dd0() {
    void *o = (void *)func_02094a60();
    if (func_020f6dac(2, 1, *(int *)((char *)o + 0x344), 0, 0, 0, 0, 0, 0))
        func_020f6e18();
}
#pragma optimize_for_size reset
}
// end twin func_020f6dd0

// twin of func_0208af5c -> func_020faee0 (tools/twins.py)

extern "C" {
int func_020faebc(int, int, int, int, int, int, int, int, int);
void func_020faf28();
#pragma optimize_for_size on
void func_020faee0() {
    void *o = (void *)func_02094a60();
    if (func_020faebc(2, 1, *(int *)((char *)o + 0x344), 0, 0, 0, 0, 0, 0))
        func_020faf28();
}
#pragma optimize_for_size reset
}
// end twin func_020faee0

// twin of func_0208af5c -> func_020fcac8 (tools/twins.py)

extern "C" {
int func_020fcaa4(int, int, int, int, int, int, int, int, int);
void func_020fd310();
#pragma optimize_for_size on
void func_020fcac8() {
    void *o = (void *)func_02094a60();
    if (func_020fcaa4(2, 1, *(int *)((char *)o + 0x344), 0, 0, 0, 0, 0, 0))
        func_020fd310();
}
#pragma optimize_for_size reset
}
// end twin func_020fcac8

// twin of func_0208af5c -> func_020fd1c8 (tools/twins.py)

extern "C" {
int func_020fd1a4(int, int, int, int, int, int, int, int, int);
void func_020fcf6c();
#pragma optimize_for_size on
void func_020fd1c8() {
    void *o = (void *)func_02094a60();
    if (func_020fd1a4(2, 1, *(int *)((char *)o + 0x344), 0, 0, 0, 0, 0, 0))
        func_020fcf6c();
}
#pragma optimize_for_size reset
}
// end twin func_020fd1c8

// twin of func_0208af5c -> func_020fd2c8 (tools/twins.py)

extern "C" {
int func_020fd2a4(int, int, int, int, int, int, int, int, int);
void func_020fd278();
#pragma optimize_for_size on
void func_020fd2c8() {
    void *o = (void *)func_02094a60();
    if (func_020fd2a4(2, 1, *(int *)((char *)o + 0x344), 0, 0, 0, 0, 0, 0))
        func_020fd278();
}
#pragma optimize_for_size reset
}
// end twin func_020fd2c8

// twin of func_02009fe4 -> func_020f6128 (tools/twins.py)

extern "C" {
void func_020f6814(void *p);
void *func_020f6128(void *t, void *src) {
    ((char **)t)[0] = (char *)func_02094a60() + 280;
    func_020f6814(t);
    ((void **)t)[0] = ((void **)src)[1];
    return t;
}
}
// end twin func_020f6128

// twin of func_02009fe4 -> func_020f6190 (tools/twins.py)

extern "C" {
void func_020f644c(void *p);
void *func_020f6190(void *t, void *src) {
    ((char **)t)[0] = (char *)func_02094a60() + 280;
    func_020f644c(t);
    ((void **)t)[0] = ((void **)src)[1];
    return t;
}
}
// end twin func_020f6190

// twin of func_02009fe4 -> func_020faf8c (tools/twins.py)

extern "C" {
void func_020fb450(void *p);
void *func_020faf8c(void *t, void *src) {
    ((char **)t)[0] = (char *)func_02094a60() + 280;
    func_020fb450(t);
    ((void **)t)[0] = ((void **)src)[1];
    return t;
}
}
// end twin func_020faf8c

#include "onyx/g102_tu168-170.inc" // generated by tools/gen_trivial.py
