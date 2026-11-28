/* Diagnostics of the running game: the master switch and the trace files in the game folder. (The PC_* switches: pc_env.h.) */
#ifndef PC_DIAG_H
#define PC_DIAG_H
#include <stdio.h>

/* 1 when PC_DIAG is set or config.ini says Diagnostics=1: write the diagnostic traces and dumps (all off by default) */
int pc_diag(void);

/* A new, empty trace file <game folder>/<name>, or 0. The caller keeps it and writes to it as long as it likes; it is flushed
   when the program ends. */
FILE *pc_trace_open(const char *name);

/* a trace written line by line: opened at the first line (while pc_diag()), flushed after each, silent after `max` lines */
typedef struct {
    const char *name;
    int max;
    FILE *f;
    int n;
} PcTraceLog;
void pc_trace_log(PcTraceLog *t, const char *fmt, ...) __attribute__((format(__printf__, 2, 3)));

#endif
