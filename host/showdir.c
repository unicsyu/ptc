#include "showdir.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>
#include <dirent.h>
#include "cmd.h"

static char dir[1024] = "shows";
static char fxdir[1024] = "fx";

void showdir_init(const char *repo_dir)
{
    snprintf(dir, sizeof(dir), "%s/shows", repo_dir);
    mkdir(dir, 0755);
    snprintf(fxdir, sizeof(fxdir), "%s/fx", repo_dir);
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


/* Load Effect (cmd_io.fx_read): the first <dir>/NN-*.lua for slot NN */
static int fx_read_dir(const char *dir, uint32_t slot, char *file, uint32_t filesz, uint8_t **buf, uint32_t *len)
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

int showdir_fx_read(uint32_t slot, char *file, uint32_t filesz, uint8_t **buf, uint32_t *len)
{
    return fx_read_dir(fxdir, slot, file, filesz, buf, len);
}

void showdir_install(void)
{
    cmd_io.fx_read = showdir_fx_read;
    cmd_io.slot_exists = showdir_exists;
    cmd_io.save = showdir_save;
    cmd_io.load = showdir_load;
}
