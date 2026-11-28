typedef char* va_list;
#define va_start(a,b) ((a)=(char*)&(b)+((sizeof(b)+3)&~3))
#define va_arg(a,t) (*(t*)(((a)+=((sizeof(t)+3)&~3))-((sizeof(t)+3)&~3)))
#define va_end(a) ((void)0)

