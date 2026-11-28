/* Diagnostics of the running game: see pc_diag.h. */
#include "pc.h"
#include <pthread.h>
#include <stdarg.h>

int pc_diag(void) {
    static int on = -1;
    if (on < 0)
        on = pc_env->diag != 0 || pc_cfg_int("Diagnostics", 0);
    return on;
}

static FILE *open_traces[32];
static int n_open_traces;
static pthread_mutex_t traces_lock = PTHREAD_MUTEX_INITIALIZER;

static void close_traces(void) {
    pthread_mutex_lock(&traces_lock);
    for (int i = 0; i < n_open_traces; i++)
        fflush(open_traces[i]); /* flushed, not closed: other threads may still be writing while the program ends */
    pthread_mutex_unlock(&traces_lock);
}

FILE *pc_trace_open(const char *name) {
    char path[1200];
    snprintf(path, sizeof path, "%s/%s", pc_game_dir, name);
    FILE *f = fopen(path, "w");
    if (!f)
        return 0;
    pthread_mutex_lock(&traces_lock);
    if (!n_open_traces)
        atexit(close_traces);
    if (n_open_traces < (int)(sizeof open_traces / sizeof open_traces[0]))
        open_traces[n_open_traces++] = f;
    pthread_mutex_unlock(&traces_lock);
    return f;
}

void pc_trace_log(PcTraceLog *t, const char *fmt, ...) {
    if (t->n >= t->max || !pc_diag())
        return;
    if (!t->f && !(t->f = pc_trace_open(t->name))) {
        t->n = t->max; /* cannot be written: do not try again */
        return;
    }
    va_list ap;
    va_start(ap, fmt);
    vfprintf(t->f, fmt, ap);
    va_end(ap);
    fflush(t->f);
    t->n++;
}
