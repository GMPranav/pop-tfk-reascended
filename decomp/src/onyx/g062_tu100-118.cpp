typedef unsigned char u8;
typedef unsigned short u16;
typedef unsigned int u32;

extern "C" {
void func_020016bc(int *p);
int *func_02004a8c(int *r, int *a, int *b);

void func_020dd4f4(int *out, int *a, int *b) {
    int t1, t0;
    out[0] = 0;
    out[1] = 0;
    func_02004a8c(&t0, a + 1, b + 1);
    func_02004a8c(&t1, a, b);
    out[0] = t1;
    out[1] = t0;
}
}

// twin of func_0200404c -> func_020d6f8c (tools/twins.py)
struct Thing_020d6f8c {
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
void  func_020d6fb0(int *p);
Thing_020d6f8c *func_020d6f8c(Thing_020d6f8c *t) {
    t->vtbl = (void *)(func_02094a60() + 280);
    func_020d6fb0((int *)t);
    return t;
}
}
// end twin func_020d6f8c

// twin of func_0200404c -> func_020d6fc4 (tools/twins.py)
struct Thing_020d6fc4 {
    void *vtbl;
    int sub4[3];
    int sub10[2];
    int f18, f1c, f20, f24, f28, f2c;
    int sub30[3];
    char pad3c;
    u8 f3d, f3e;
};
extern "C" {
void  func_0200a048(int *p);
Thing_020d6fc4 *func_020d6fc4(Thing_020d6fc4 *t) {
    t->vtbl = (void *)(func_02094a60() + 280);
    func_0200a048((int *)t);
    return t;
}
}
// end twin func_020d6fc4

// twin of func_020043d4 -> func_020cc888 (tools/twins.py)
struct IntArray_020cc888 { int pad[2]; int index; int *base; };
extern "C" {

void func_020cc888(int **out, IntArray_020cc888 *a) { *out = a->base + a->index; }
}
// end twin func_020cc888

// twin of func_020043d4 -> func_020d5ee8 (tools/twins.py)
struct IntArray_020d5ee8 { int pad[2]; int index; int *base; };
extern "C" {

void func_020d5ee8(int **out, IntArray_020d5ee8 *a) { *out = a->base + a->index; }
}
// end twin func_020d5ee8

// twin of func_02009f90 -> func_020d6670 (tools/twins.py)

extern "C" {

int func_020d6670(void *, u32 *a, char *b) { return *a < *(u32 *)(b + 0x10); }
}
// end twin func_020d6670

// twin of func_0202648c -> func_020d619c (tools/twins.py)
struct PtrHolder_020d619c { char *p; };
extern "C" {
extern char data_02121afc[];
void func_02064da8(void *, void *);
extern char data_0212e3b8[];
char *func_020d619c(PtrHolder_020d619c *h) {
    if (h->p == 0)
        func_02064da8(data_02121afc, data_0212e3b8);
    return h->p + 16;
}
}
// end twin func_020d619c

// twin of func_02005278 -> func_020d6fb0 (tools/twins.py)

extern "C" {

void func_020d6fb0(int *p) { p[1] = 0; p[3] = 0; p[2] = 0; }
}
// end twin func_020d6fb0

// twin of func_020161cc -> func_020d5d74 (tools/twins.py)

extern "C" {
void *func_02002434(int, int, int, int);
void *func_020d6254(void *);
void * func_020d5d74(void *p) { func_020d6254(p); func_020d6254(p); func_02002434(4, *(int *)((char *)p + 0xc), 0, 0); func_020d6fb0((int *)p); return p; }
}
// end twin func_020d5d74

// twin of func_0208af5c -> func_020c97e0 (tools/twins.py)

extern "C" {
int func_020c97bc(int, int, int, int, int, int, int, int, int);
void func_020c9828();
#pragma optimize_for_size on
void func_020c97e0() {
    void *o = (void *)func_02094a60();
    if (func_020c97bc(2, 1, *(int *)((char *)o + 0x344), 0, 0, 0, 0, 0, 0))
        func_020c9828();
}
#pragma optimize_for_size reset
}
// end twin func_020c97e0

// twin of func_0208af5c -> func_020ca3bc (tools/twins.py)

extern "C" {
int func_020ca398(int, int, int, int, int, int, int, int, int);
void func_020ca404();
#pragma optimize_for_size on
void func_020ca3bc() {
    void *o = (void *)func_02094a60();
    if (func_020ca398(2, 1, *(int *)((char *)o + 0x344), 0, 0, 0, 0, 0, 0))
        func_020ca404();
}
#pragma optimize_for_size reset
}
// end twin func_020ca3bc

// twin of func_0208af5c -> func_020cb084 (tools/twins.py)

extern "C" {
int func_020cb060(int, int, int, int, int, int, int, int, int);
void func_020cb0cc();
#pragma optimize_for_size on
void func_020cb084() {
    void *o = (void *)func_02094a60();
    if (func_020cb060(2, 1, *(int *)((char *)o + 0x344), 0, 0, 0, 0, 0, 0))
        func_020cb0cc();
}
#pragma optimize_for_size reset
}
// end twin func_020cb084

// twin of func_0208af5c -> func_020d8244 (tools/twins.py)

extern "C" {
int func_020d8220(int, int, int, int, int, int, int, int, int);
void func_020d81f8();
#pragma optimize_for_size on
void func_020d8244() {
    void *o = (void *)func_02094a60();
    if (func_020d8220(2, 1, *(int *)((char *)o + 0x344), 0, 0, 0, 0, 0, 0))
        func_020d81f8();
}
#pragma optimize_for_size reset
}
// end twin func_020d8244

// twin of func_0208af5c -> func_020d9064 (tools/twins.py)

extern "C" {
int func_020d90ac(int, int, int, int, int, int, int, int, int);
void func_020d92a4();
#pragma optimize_for_size on
void func_020d9064() {
    void *o = (void *)func_02094a60();
    if (func_020d90ac(2, 1, *(int *)((char *)o + 0x344), 0, 0, 0, 0, 0, 0))
        func_020d92a4();
}
#pragma optimize_for_size reset
}
// end twin func_020d9064

// twin of func_0208af5c -> func_020da504 (tools/twins.py)

extern "C" {
int func_020da54c(int, int, int, int, int, int, int, int, int);
void func_020da570();
#pragma optimize_for_size on
void func_020da504() {
    void *o = (void *)func_02094a60();
    if (func_020da54c(2, 1, *(int *)((char *)o + 0x344), 0, 0, 0, 0, 0, 0))
        func_020da570();
}
#pragma optimize_for_size reset
}
// end twin func_020da504

// twin of func_0208af5c -> func_020db104 (tools/twins.py)

extern "C" {
int func_020db14c(int, int, int, int, int, int, int, int, int);
void func_020db170();
#pragma optimize_for_size on
void func_020db104() {
    void *o = (void *)func_02094a60();
    if (func_020db14c(2, 1, *(int *)((char *)o + 0x344), 0, 0, 0, 0, 0, 0))
        func_020db170();
}
#pragma optimize_for_size reset
}
// end twin func_020db104

// twin of func_0208af5c -> func_020dbdd8 (tools/twins.py)

extern "C" {
int func_020dbe20(int, int, int, int, int, int, int, int, int);
void func_020dbe44();
#pragma optimize_for_size on
void func_020dbdd8() {
    void *o = (void *)func_02094a60();
    if (func_020dbe20(2, 1, *(int *)((char *)o + 0x344), 0, 0, 0, 0, 0, 0))
        func_020dbe44();
}
#pragma optimize_for_size reset
}
// end twin func_020dbdd8

// twin of func_0208af5c -> func_020dccf0 (tools/twins.py)

extern "C" {
int func_020dcd38(int, int, int, int, int, int, int, int, int);
void func_020dcd5c();
#pragma optimize_for_size on
void func_020dccf0() {
    void *o = (void *)func_02094a60();
    if (func_020dcd38(2, 1, *(int *)((char *)o + 0x344), 0, 0, 0, 0, 0, 0))
        func_020dcd5c();
}
#pragma optimize_for_size reset
}
// end twin func_020dccf0

#include "onyx/g062_tu100-118.inc" // generated by tools/gen_trivial.py
