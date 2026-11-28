typedef unsigned char u8;
typedef unsigned short u16;
typedef unsigned int u32;

// twin of func_0200404c -> func_020b6588 (tools/twins.py)
struct Thing_020b6588 {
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
void  func_020b7328(int *p);
Thing_020b6588 *func_020b6588(Thing_020b6588 *t) {
    t->vtbl = (void *)(func_02094a60() + 280);
    func_020b7328((int *)t);
    return t;
}
}
// end twin func_020b6588

// twin of func_0200404c -> func_020b65e4 (tools/twins.py)
struct Thing_020b65e4 {
    void *vtbl;
    int sub4[3];
    int sub10[2];
    int f18, f1c, f20, f24, f28, f2c;
    int sub30[3];
    char pad3c;
    u8 f3d, f3e;
};
extern "C" {
void  func_020b7348(int *p);
Thing_020b65e4 *func_020b65e4(Thing_020b65e4 *t) {
    t->vtbl = (void *)(func_02094a60() + 280);
    func_020b7348((int *)t);
    return t;
}
}
// end twin func_020b65e4

// twin of func_020043d4 -> func_020b441c (tools/twins.py)
struct IntArray_020b441c { int pad[2]; int index; int *base; };
extern "C" {

void func_020b441c(int **out, IntArray_020b441c *a) { *out = a->base + a->index; }
}
// end twin func_020b441c

// twin of func_020043d4 -> func_020b66bc (tools/twins.py)
struct IntArray_020b66bc { int pad[2]; int index; int *base; };
extern "C" {

void func_020b66bc(int **out, IntArray_020b66bc *a) { *out = a->base + a->index; }
}
// end twin func_020b66bc

// twin of func_02027e64 -> func_020bc484 (tools/twins.py)
struct Quad_020bc484 { int a, b, c, d; };
extern "C" {

void func_020bc484(Quad_020bc484 *d, Quad_020bc484 *s) { *d = *s; }
}
// end twin func_020bc484

// twin of func_02005278 -> func_020b7328 (tools/twins.py)

extern "C" {

void func_020b7328(int *p) { p[1] = 0; p[3] = 0; p[2] = 0; }
}
// end twin func_020b7328

// twin of func_02005278 -> func_020b7348 (tools/twins.py)

extern "C" {

void func_020b7348(int *p) { p[1] = 0; p[3] = 0; p[2] = 0; }
}
// end twin func_020b7348

// twin of func_020161cc -> func_020b6520 (tools/twins.py)

extern "C" {
void *func_02002434(int, int, int, int);
void *func_020b733c(void *);
void * func_020b6520(void *p) { func_020b733c(p); func_020b733c(p); func_02002434(4, *(int *)((char *)p + 0xc), 0, 0); func_020b7348((int *)p); return p; }
}
// end twin func_020b6520

// twin of func_020161cc -> func_020b65ac (tools/twins.py)

extern "C" {
void *func_020b731c(void *);
void * func_020b65ac(void *p) { func_020b731c(p); func_020b731c(p); func_02002434(4, *(int *)((char *)p + 0xc), 0, 0); func_020b7328((int *)p); return p; }
}
// end twin func_020b65ac

// twin of func_0208af5c -> func_020b3e1c (tools/twins.py)

extern "C" {
int func_020b0e2c(int, int, int, int, int, int, int, int, int);
void func_020b3ea4();
#pragma optimize_for_size on
void func_020b3e1c() {
    void *o = (void *)func_02094a60();
    if (func_020b0e2c(2, 1, *(int *)((char *)o + 0x344), 0, 0, 0, 0, 0, 0))
        func_020b3ea4();
}
#pragma optimize_for_size reset
}
// end twin func_020b3e1c

// twin of func_0208af5c -> func_020b47dc (tools/twins.py)

extern "C" {
int func_020b47b8(int, int, int, int, int, int, int, int, int);
void func_020b4824();
#pragma optimize_for_size on
void func_020b47dc() {
    void *o = (void *)func_02094a60();
    if (func_020b47b8(2, 1, *(int *)((char *)o + 0x344), 0, 0, 0, 0, 0, 0))
        func_020b4824();
}
#pragma optimize_for_size reset
}
// end twin func_020b47dc

// twin of func_0208af5c -> func_020b64d8 (tools/twins.py)

extern "C" {
int func_020b64b4(int, int, int, int, int, int, int, int, int);
void func_020b6558();
#pragma optimize_for_size on
void func_020b64d8() {
    void *o = (void *)func_02094a60();
    if (func_020b64b4(2, 1, *(int *)((char *)o + 0x344), 0, 0, 0, 0, 0, 0))
        func_020b6558();
}
#pragma optimize_for_size reset
}
// end twin func_020b64d8

// twin of func_0208af5c -> func_020b73e8 (tools/twins.py)

extern "C" {
int func_020b73c4(int, int, int, int, int, int, int, int, int);
void func_020b7430();
#pragma optimize_for_size on
void func_020b73e8() {
    void *o = (void *)func_02094a60();
    if (func_020b73c4(2, 1, *(int *)((char *)o + 0x344), 0, 0, 0, 0, 0, 0))
        func_020b7430();
}
#pragma optimize_for_size reset
}
// end twin func_020b73e8

// twin of func_0208af5c -> func_020bb818 (tools/twins.py)

extern "C" {
int func_020bb7f8(int, int, int, int, int, int, int, int, int);
void func_020bb7d0();
#pragma optimize_for_size on
void func_020bb818() {
    void *o = (void *)func_02094a60();
    if (func_020bb7f8(2, 1, *(int *)((char *)o + 0x344), 0, 0, 0, 0, 0, 0))
        func_020bb7d0();
}
#pragma optimize_for_size reset
}
// end twin func_020bb818

// twin of func_0208af5c -> func_020bc414 (tools/twins.py)

extern "C" {
int func_020bc3f0(int, int, int, int, int, int, int, int, int);
void func_01ff864c();
#pragma optimize_for_size on
void func_020bc414() {
    void *o = (void *)func_02094a60();
    if (func_020bc3f0(2, 1, *(int *)((char *)o + 0x344), 0, 0, 0, 0, 0, 0))
        func_01ff864c();
}
#pragma optimize_for_size reset
}
// end twin func_020bc414

// twin of func_0208af5c -> func_020bcc90 (tools/twins.py)

extern "C" {
int func_020bcc6c(int, int, int, int, int, int, int, int, int);
void func_01ffa178();
#pragma optimize_for_size on
void func_020bcc90() {
    void *o = (void *)func_02094a60();
    if (func_020bcc6c(2, 1, *(int *)((char *)o + 0x344), 0, 0, 0, 0, 0, 0))
        func_01ffa178();
}
#pragma optimize_for_size reset
}
// end twin func_020bcc90

// twin of func_0208af5c -> func_020bf1d0 (tools/twins.py)

extern "C" {
int func_020bf1ac(int, int, int, int, int, int, int, int, int);
void func_020bf218();
#pragma optimize_for_size on
void func_020bf1d0() {
    void *o = (void *)func_02094a60();
    if (func_020bf1ac(2, 1, *(int *)((char *)o + 0x344), 0, 0, 0, 0, 0, 0))
        func_020bf218();
}
#pragma optimize_for_size reset
}
// end twin func_020bf1d0

// twin of func_0208af5c -> func_020c5d30 (tools/twins.py)

extern "C" {
int func_020c5d10(int, int, int, int, int, int, int, int, int);
void func_020c5d78();
#pragma optimize_for_size on
void func_020c5d30() {
    void *o = (void *)func_02094a60();
    if (func_020c5d10(2, 1, *(int *)((char *)o + 0x344), 0, 0, 0, 0, 0, 0))
        func_020c5d78();
}
#pragma optimize_for_size reset
}
// end twin func_020c5d30

#include "onyx/g061_tu081-100.inc" // generated by tools/gen_trivial.py
