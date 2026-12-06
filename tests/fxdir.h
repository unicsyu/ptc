#ifndef FXDIR_H
#define FXDIR_H
/* Load Effect for the host-side tests (cmd_io.fx_read): read <dir>/NN-*.lua.
 * Header-only, so each test binary gets its own copy. */
#include <dirent.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <stdint.h>

/* Load Effect (cmd_io.fx_read): the first <dir>/NN-*.lua for slot NN */
static inline int fx_read_dir(const char *dir, uint32_t slot, char *file, uint32_t filesz, uint8_t **buf, uint32_t *len)
{
    char prefix[8];
    snprintf(prefix, sizeof(prefix), "%02u-", slot);
    DIR *d = opendir(dir);
    if (!d)
        return -1;
    struct dirent *de;
    char path[1400] = "";
    while ((de = readdir(d)))
    {
        size_t n = strlen(de->d_name);
        if (!strncmp(de->d_name, prefix, 3) && n > 7 && !strcmp(de->d_name + n - 4, ".lua") && n < filesz)
        {
            snprintf(path, sizeof(path), "%s/%s", dir, de->d_name);
            snprintf(file, filesz, "%s", de->d_name);
            break;
        }
    }
    closedir(d);
    if (!path[0])
        return -1;
    FILE *f = fopen(path, "rb");
    if (!f)
        return -1;
    fseek(f, 0, SEEK_END);
    long n = ftell(f);
    fseek(f, 0, SEEK_SET);
    if (n < 0 || n > 65536)
    {
        fclose(f);
        return -1;
    }
    *buf = malloc(n ? n : 1);
    *len = (uint32_t)n;
    int ok = fread(*buf, 1, n, f) == (size_t)n;
    fclose(f);
    if (!ok)
    {
        free(*buf);
        return -1;
    }
    return 0;
}


#endif
