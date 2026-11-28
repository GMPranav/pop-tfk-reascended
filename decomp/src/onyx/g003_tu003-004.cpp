typedef unsigned char u8;
typedef unsigned short u16;
typedef unsigned int u32;

extern "C" {
void *func_02094a60();

int func_02009f90(void *, u32 *a, char *b) { return *a < *(u32 *)(b + 0x10); }

void *func_02009fbc(u32 *t, u32 a, u32 b) {
    t[0] = a;
    t[1] = b;
    if (b == 0)
        t[1] = (u32)func_02094a60() + 280;
    return t;
}
}

extern "C" {
extern void *data_021352e8;
extern char data_02121f90[];
void *func_02009fe4(void *, void *);
void *func_02094a60();
void *func_02009fbc(u32 *t, u32 a, u32 b);
}

struct Registry {
    Registry() {
        u32 tmp[2];
        func_02009fbc(tmp, (u32)data_02121f90, (u32)((char *)func_02094a60() + 208));
        func_02009fe4(this, tmp);
    }
    ~Registry();
    char data[12];
};

extern "C" void *func_02009a50() {
    if (data_021352e8 == 0) {
        static Registry inst;
        data_021352e8 = &inst;
    }
    return data_021352e8;
}

// ---- red-black tree insert-unique (map<u32,int>-like, MSL-style header node embedded in the tree at +4)
struct TNode { TNode *left, *right, *parent; int color; u32 key; int val; };
struct TPair { u32 key; int val; };
struct TTree { int pad; TNode head; };          // head.parent = root, head.left = leftmost
struct TResult {
    TNode *node;
    u8 inserted;
    TResult(TNode *n, u8 i) : node(n), inserted(i) {}
};

extern "C" {
extern u8 data_02121ef8[];                      // { true, true, false }
extern char data_02121afc[];
extern char data_02121f44[];
extern char data_02121f54[];
extern char data_02121f34[];
void func_02064da8(void *, void *);
TNode *func_02009c9c(TTree *t, TNode *x, TNode *y, TPair *p);

#pragma optimize_for_size on

TResult func_02009af0(TTree *t, u32 *kp, int *vp) {
    TNode *y;
    TNode *x;
    int comp;
    TPair p;
    TPair *pv;
    TNode *j;
    p.key = *kp;
    p.val = *vp;
    pv = &p;
    y = &t->head;
    x = t->head.parent;
    comp = 1;
    while (x != 0) {
        y = x;
        comp = func_02009f90(t, &pv->key, (char *)x);
        x = comp ? x->left : x->right;
    }
    j = y;
    if (comp) {
        if (y == t->head.left) {
            TNode *n = func_02009c9c(t, y, y, pv);
            return TResult(n, data_02121ef8[1]);
        }
        if (y == 0)
            func_02064da8(data_02121afc, data_02121f44);
        j = y;
        if (y == 0)
            func_02064da8(data_02121afc, data_02121f54);
        TNode *par = y->parent;
        if (par == 0) {
            j = y;
        } else if (y->color == 0 && par->parent == y) {
            j = y->right;
        } else if (y->left != 0) {
            TNode *n = y->left;
            while (n->right != 0)
                n = n->right;
            j = n;
        } else {
            while (j == par->left) {
                j = par;
                par = par->parent;
            }
            if (j->left != par)
                j = par;
        }
    }
    if (j == 0)
        func_02064da8(data_02121afc, data_02121f34);
    if (j->key >= pv->key) {
        return TResult(j, data_02121ef8[2]);
    }
    TNode *n = func_02009c9c(t, x, y, pv);
    return TResult(n, data_02121ef8[0]);
}
#pragma optimize_for_size reset
}

// twin of func_02014a3c -> func_02009fa8 (tools/twins.py)

extern "C" {

void func_02009fa8(int *d, int *s) {
    d[0] = s[0];
    d[1] = s[1];
}
}
// end twin func_02009fa8

extern "C" {
void func_0200a048(void *p);

// copy-construct from `src`: install the manager vtable base, init the list head, then take src's pointer
void *func_02009fe4(void *t, void *src) {
    ((char **)t)[0] = (char *)func_02094a60() + 280;
    func_0200a048(t);
    ((void **)t)[0] = ((void **)src)[1];
    return t;
}
}

