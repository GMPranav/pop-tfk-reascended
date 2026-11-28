#ifndef NULL
#define NULL 0
#endif
#ifndef _SZT
#define _SZT
typedef unsigned int size_t;
#endif
#define offsetof(t,m) ((size_t)&((t*)0)->m)

