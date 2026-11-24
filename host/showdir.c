#include "showdir.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>
#include "cmd.h"

static char dir[1024] = "shows";

void showdir_init(const char *repo_dir)
{
    snprintf(dir, sizeof(dir), "%s/shows", repo_dir);
    mkdir(dir, 0755);
}

const char *showdir_path(uint32_t slot)
{
    static char path[1100];
    snprintf(path, sizeof(path), "%s/SHOW%u.PTC", dir, slot);
    return path;
}

int showdir_exists(uint32_t slot) { return access(showdir_path(slot), F_OK) == 0; }

int showdir_save(uint32_t slot, const uint8_t *buf, uint32_t len)
{
    /* write a temp file and rename, so a crash never leaves half a show */
    char tmp[1200];
    snprintf(tmp, sizeof(tmp), "%s.tmp", showdir_path(slot));
    FILE *f = fopen(tmp, "wb");
    if (!f)
        return -1;
    int ok = fwrite(buf, 1, len, f) == len;
    ok = (fclose(f) == 0) && ok;
    if (!ok || rename(tmp, showdir_path(slot)) != 0)
    {
        unlink(tmp);
        return -1;
    }
    return 0;
}

int showdir_load(uint32_t slot, uint8_t **buf, uint32_t *len)
{
    FILE *f = fopen(showdir_path(slot), "rb");
    if (!f)
        return -1;
    fseek(f, 0, SEEK_END);
    long n = ftell(f);
    fseek(f, 0, SEEK_SET);
    if (n < 0 || n > (1 << 24))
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

void showdir_install(void)
{
    cmd_io.slot_exists = showdir_exists;
    cmd_io.save = showdir_save;
    cmd_io.load = showdir_load;
}
