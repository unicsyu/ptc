#include "showfs.h"
#include "cmd.h"
#include "emmc.h"
#include "pifat.h"
#include "cstr.h"
#include "mem.h"

static fat_meta_t *meta;

static int same_bytes(const void *a, const void *b, uint32_t n) /* the Pi lib has no memcmp */
{
    const uint8_t *x = a, *y = b;
    for (uint32_t i = 0; i < n; i++)
        if (x[i] != y[i])
            return 0;
    return 1;
}

/* "SHOW12  PTC": 8.3 name, space padded, no dot. */
static void slot_name(uint32_t slot, char name[12])
{
    char digits[8];
    int n = 0;
    do
    {
        digits[n++] = (char)('0' + slot % 10);
        slot /= 10;
    } while (slot && n < 4);
    memcpy(name, "SHOW    PTC", 12);
    for (int i = 0; i < n; i++)
        name[4 + i] = digits[n - 1 - i];
}

/* Root directory entry for `slot`, copied into *out. Returns 0 if found. */
static int find(uint32_t slot, fat_dirent_t *out)
{
    char name[12];
    slot_name(slot, name);
    fat32_file_list_entry_t *list = fat32_list_fat(meta, meta->bpb.root_clus);
    int found = -1;
    for (struct list_head *pos = list->list.next; pos != &list->list; pos = pos->next)
    {
        fat32_file_list_entry_t *e = container_of(pos, fat32_file_list_entry_t, list);
        if (same_bytes(e->dirent.name, name, 11) && !(e->dirent.attr & FAT_ATTR_DIRECTORY))
        {
            *out = e->dirent;
            found = 0;
            break;
        }
    }
    free_fat32_file_list_entry_t_list(list);
    return found;
}

int showfs_init(void)
{
    if (meta)
        return 0;
    if (!emmc_init())
    {
        printk("showfs: no SD card\n");
        return -1;
    }
    meta = fat32_init();
    if (!meta)
    {
        printk("showfs: no FAT32 partition on the SD card\n");
        return -1;
    }
    printk("showfs: SD card ready (%u bytes per cluster)\n", meta->sec_per_clus * meta->bytes_per_sec);
    return 0;
}

int showfs_exists(uint32_t slot)
{
    fat_dirent_t d;
    return meta && find(slot, &d) == 0;
}

int showfs_save(uint32_t slot, const uint8_t *buf, uint32_t len)
{
    if (!meta)
        return -1;
    char name[12];
    slot_name(slot, name);
    fat_dirent_t d;
    if (find(slot, &d) == 0 && fat32_unlink_file(meta, meta->bpb.root_clus, name) != 0)
        return -1;
    int r = fat32_write_file_create(meta, meta->bpb.root_clus, (uint8_t *)buf, len, (uint8_t *)name);
    if (r != 0)
    {
        printk("showfs: writing %s failed (%d)\n", name, r);
        return -1;
    }
    /* read it back: a save that cannot be loaded is worse than an error */
    uint8_t *check;
    uint32_t n;
    if (showfs_load(slot, &check, &n) < 0)
        return -1;
    int same = n == len && same_bytes(check, buf, len);
    kfree(check);
    if (!same)
        printk("showfs: %s reads back different\n", name);
    return same ? 0 : -1;
}

int showfs_load(uint32_t slot, uint8_t **buf, uint32_t *len)
{
    fat_dirent_t d;
    if (!meta || find(slot, &d) < 0)
        return -1;
    uint32_t clus = ((uint32_t)d.fst_clus_hi << 16) | d.fst_clus_lo;
    *len = d.file_size;
    *buf = fat32_read_file(meta, clus, d.file_size);
    return *buf ? 0 : -1;
}

void showfs_list(void)
{
    if (!meta)
        return;
    fat32_file_list_entry_t *list = fat32_list_fat(meta, meta->bpb.root_clus);
    for (struct list_head *pos = list->list.next; pos != &list->list; pos = pos->next)
    {
        fat32_file_list_entry_t *e = container_of(pos, fat32_file_list_entry_t, list);
        char name[12];
        memcpy(name, e->dirent.name, 11);
        name[11] = 0;
        printk("  %s %u bytes\n", name, e->dirent.file_size);
    }
    free_fat32_file_list_entry_t_list(list);
}

void showfs_install(void)
{
    cmd_io.slot_exists = showfs_exists;
    cmd_io.save = showfs_save;
    cmd_io.load = showfs_load;
}
