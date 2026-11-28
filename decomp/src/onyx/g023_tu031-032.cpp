typedef unsigned char u8;
typedef unsigned short u16;
typedef unsigned int u32;

extern "C" {
void func_020016bc(int *p);
void **func_0200fe14(void *p, int i);
char *func_020afd5c(void *p);
void func_020049f0(void *dst, void *src);

void func_02026f9c(char *t, int *a) {
    int v = *a;
    void *o = *(void **)(t + 0xb0);
    (*(void (***)(void *, int *))o)[26](o, &v);
}

void func_02026d90(int *out, char *in) {
    func_020016bc(out);
    char *q = func_020afd5c(*func_0200fe14(in + 16, 0));
    func_020049f0(out, q + 12);
}
}

extern "C" {
extern char data_02121afc[];
extern char data_02122a20[];
extern char data_02122a34[];
void func_02064da8(void *, void *);

struct PtrVec { char pad[0x130]; u32 count; int *items; };

int func_02026438(PtrVec *v, u32 i) {
    if (v->count == 0)
        func_02064da8(data_02121afc, data_02122a20);
    if (i >= v->count)
        func_02064da8(data_02121afc, data_02122a34);
    return v->items[i];
}
}

struct AnimSub {
    virtual void v0();
    virtual void v1();
    virtual void v2();
    virtual void v3();
    virtual void v4();
    virtual void v5();
    virtual void v6();
    virtual void v7();
    virtual void v8();
    virtual void v9();
    virtual void v10();
    virtual void v11();
    virtual void v12();
    virtual void v13();
    virtual void v14(void *anim);
    virtual void v15();
    virtual void v16();
    virtual void v17();
    virtual void v18();
    virtual void v19();
    virtual void v20();
    virtual void v21();
    virtual void v22();
    virtual void v23();
    virtual void v24();
    virtual void v25();
    virtual void v26();
    virtual void v27(int arg);
    virtual void v28();
    virtual void v29();
    virtual void v30();
    virtual void v31();
    char pad[0x40];
    int mode;
};

struct AnimOwner {
    virtual void v0();
    virtual void v1();
    virtual void v2();
    virtual void v3();
    virtual void v4();
    virtual void v5();
    virtual void v6();
    virtual void v7();
    virtual void v8();
    virtual void v9();
    virtual void v10();
    virtual void v11();
    virtual void v12();
    virtual void v13();
    virtual void v14();
    virtual void v15();
    virtual void v16();
    virtual void v17();
    virtual void v18();
    virtual void v19();
    virtual void v20();
    virtual void v21();
    virtual void v22();
    virtual void v23();
    virtual void v24();
    virtual void v25();
    virtual void v26();
    virtual void v27();
    virtual void v28();
    virtual void v29();
    virtual void v30();
    virtual void *getName();
    char pad[0xb0 - 4];
    AnimSub *sub;
    char pad2[0x178 - 0xb4];
    u16 anim;
};

extern "C" {
extern void *data_0213518c;
void *func_02003fe0(void *table, void *name, u16 id);

// switch the entity's current animation id and restart it on its sub object
#pragma optimize_for_size on
void func_02026e00(AnimOwner *self, u16 id, int arg, int restart, u8 mode) {
    if (self->anim == id) return;
    self->anim = id;
    if (restart != 0)
        self->sub->v31();
    void *table = data_0213518c;
    void *anim = func_02003fe0(table, self->getName(), id);
    self->sub->v14(anim);
    self->sub->v27(arg);
    if (mode == 0)
        self->sub->mode = 0;
    else if (mode == 1)
        self->sub->mode = 6;
    else if (mode == 2)
        self->sub->mode = 7;
}
#pragma optimize_for_size reset
}

struct PtrHolder { char *p; };
extern char data_02121bb4[];

extern "C" {
char *func_0202648c(PtrHolder *h) {
    if (h->p == 0)
        func_02064da8(data_02121afc, data_02121bb4);
    return h->p + 16;
}
}

struct Widget {
    virtual void v0();
    virtual void v1();
    virtual void v2();
    virtual void v3();
    virtual void v4();
    virtual void v5();
    virtual void v6();
    virtual void v7();
    virtual void v8();
    virtual void v9();
    virtual void v10();
    virtual void v11();
    virtual void v12();
    virtual void v13();
    virtual void refresh();
    char pad[0x3c - 4];
    int pos[3];
    char pad2[0x65 - 0x48];
    u8 dirty;
    char pad3[0x114 - 0x66];
    char *link;
};

extern "C" {
void *func_020afd9c(void *p);
void func_020270f8(void *dst, void *a, void *b);

void func_02027048(char *self, void *v) {
    Widget *w;
    if (((Widget *)*func_0200fe14(self + 16, 0))->link != 0) {
        func_020270f8(self + 416, func_020afd9c(((Widget *)*func_0200fe14(self + 16, 0))->link), v);
        w = (Widget *)*func_0200fe14(self + 16, 0);
        func_020049f0(w->pos, self + 416);
        w->refresh();
    } else {
        w = (Widget *)*func_0200fe14(self + 16, 0);
        func_020049f0(w->pos, v);
        w->refresh();
    }
    w->dirty = 0;
}
}

extern "C" {
char *func_02026fe8(char *self) {
    if (*(int *)((char *)*func_0200fe14(self + 16, 0) + 0x114) != 0) {
        func_020049f0(self + 416, func_020afd5c(*func_0200fe14(self + 16, 0)) + 36);
        return self + 416;
    }
    return (char *)*func_0200fe14(self + 16, 0) + 60;
}
}

// twin of func_020034b0 -> func_020264c0 (tools/twins.py)
struct Obj34_020264c0 {
    virtual void v0(); virtual void v1(); virtual void v2(); virtual int v3();
    int f4, f8, fc, f10;
    u8 f14;
};
extern "C" {
void func_02026510(void *t);
void func_020264c0(Obj34_020264c0 *t) {
    if (!t->v3()) return;
    func_02026510(t);
    t->f14 = 0;
    t->f10 = 0;
    t->fc = 0;
    t->f8 = 0;
}
}
// end twin func_020264c0

// twin of func_020034b0 -> func_02027650 (tools/twins.py)
struct Obj34_02027650 {
    virtual void v0(); virtual void v1(); virtual void v2(); virtual int v3();
    int f4, f8, fc, f10;
    u8 f14;
};
extern "C" {
void func_020276a0(void *t);
void func_02027650(Obj34_02027650 *t) {
    if (!t->v3()) return;
    func_020276a0(t);
    t->f14 = 0;
    t->f10 = 0;
    t->fc = 0;
    t->f8 = 0;
}
}
// end twin func_02027650

// twin of func_02003528 -> func_02026538 (tools/twins.py)
struct ListNodeA_02026538 { int f0, f4; ListNodeA_02026538 *next; ListNodeA_02026538 *prev; ListNodeA_02026538 *owner; };
extern "C" {

void func_02026538(ListNodeA_02026538 *n) {
    n->next = n->owner->next;
    n->prev = n->owner;
    n->owner->next = n;
    n->next->prev = n;
}
}
// end twin func_02026538

// twin of func_02003528 -> func_02027768 (tools/twins.py)
struct ListNodeA_02027768 { int f0, f4; ListNodeA_02027768 *next; ListNodeA_02027768 *prev; ListNodeA_02027768 *owner; };
extern "C" {

void func_02027768(ListNodeA_02027768 *n) {
    n->next = n->owner->next;
    n->prev = n->owner;
    n->owner->next = n;
    n->next->prev = n;
}
}
// end twin func_02027768

// twin of func_02003550 -> func_02026560 (tools/twins.py)
struct ListNodeA_02026560 { int f0, f4; ListNodeA_02026560 *next; ListNodeA_02026560 *prev; ListNodeA_02026560 *owner; };
extern "C" {

void func_02026560(ListNodeA_02026560 *n) {
    n->next = n->owner;
    n->prev = n->owner->prev;
    n->owner->prev = n;
    n->prev->next = n;
}
}
// end twin func_02026560

// twin of func_02003550 -> func_02027790 (tools/twins.py)
struct ListNodeA_02027790 { int f0, f4; ListNodeA_02027790 *next; ListNodeA_02027790 *prev; ListNodeA_02027790 *owner; };
extern "C" {

void func_02027790(ListNodeA_02027790 *n) {
    n->next = n->owner;
    n->prev = n->owner->prev;
    n->owner->prev = n;
    n->prev->next = n;
}
}
// end twin func_02027790

// twin of func_0200d2e8 -> func_0202664c (tools/twins.py)

extern "C" {
extern char data_02125a00[];
extern char data_02125a24[];
void *func_0202664c(void **t) {
    t[0] = data_02125a00;
    t[1] = data_02125a24;
    func_020264c0((Obj34_020264c0 *)t);
    return t;
}
}
// end twin func_0202664c

// twin of func_0200d2e8 -> func_02027360 (tools/twins.py)

extern "C" {

void *func_02027360(void **t) {
    t[0] = data_02125a00;
    t[1] = data_02125a24;
    func_020264c0((Obj34_020264c0 *)t);
    return t;
}
}
// end twin func_02027360

// twin of func_0200d2e8 -> func_02027624 (tools/twins.py)

extern "C" {
extern char data_02125978[];
extern char data_0212599c[];
void *func_02027624(void **t) {
    t[0] = data_02125978;
    t[1] = data_0212599c;
    func_02027650((Obj34_02027650 *)t);
    return t;
}
}
// end twin func_02027624

#include "onyx/g023_tu031-032.inc" // generated by tools/gen_trivial.py
