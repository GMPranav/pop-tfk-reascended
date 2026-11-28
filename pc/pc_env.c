/* The table of debug switches: see pc_env.h. */
#include "pc_env.h"
#include <stdlib.h>

static PcEnv table;
const PcEnv *const pc_env = &table;

/* runs before main(), so before there is any other thread */
__attribute__((constructor)) static void read_environment(void) {
#define PC_ENV_READ(field, variable) table.field = getenv(variable);
    PC_ENV_LIST(PC_ENV_READ)
#undef PC_ENV_READ
}
