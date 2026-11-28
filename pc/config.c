/* game/config.ini: written by the launcher, read by the game. Plain "Key = Value" lines ('[Section]' headers and ';' comments are ignored). */
#include "pc.h"
#include <stdlib.h>
#include <string.h>

int pc_cfg_int(const char *key, int def) {
    char path[1200];
    snprintf(path, sizeof path, "%s/config.ini", pc_game_dir);
    FILE *f = fopen(path, "r");
    if (!f)
        return def;
    char line[256];
    int val = def;
    while (fgets(line, sizeof line, f)) {
        char *p = line;
        while (*p == ' ' || *p == '\t')
            p++;
        size_t kl = strlen(key);
        if (!strncmp(p, key, kl)) {
            char *q = p + kl;
            while (*q == ' ' || *q == '\t')
                q++;
            if (*q == '=') {
                val = atoi(q + 1);
                break;
            }
        }
    }
    fclose(f);
    return val;
}

/* string value of a key (an SDL key / button name written by the launcher); def when missing */
void pc_cfg_str(const char *key, char *out, size_t n, const char *def) {
    char path[1200];
    snprintf(path, sizeof path, "%s/config.ini", pc_game_dir);
    snprintf(out, n, "%s", def);
    FILE *f = fopen(path, "r");
    if (!f)
        return;
    char line[256];
    while (fgets(line, sizeof line, f)) {
        char *p = line;
        while (*p == ' ' || *p == '\t')
            p++;
        size_t kl = strlen(key);
        if (!strncmp(p, key, kl)) {
            char *q = p + kl;
            while (*q == ' ' || *q == '\t')
                q++;
            if (*q == '=') {
                q++;
                while (*q == ' ' || *q == '\t')
                    q++;
                size_t l = strlen(q);
                while (l && (q[l - 1] == '\n' || q[l - 1] == '\r' || q[l - 1] == ' '))
                    q[--l] = 0;
                if (l)
                    snprintf(out, n, "%s", q);
                break;
            }
        }
    }
    fclose(f);
}
