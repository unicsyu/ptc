#ifndef SHOWFS_H
#define SHOWFS_H
/*
 * Show slots on the Pi's SD card (CMD.md section 4, DESIGN_QA F21/R8):
 * slot n is SHOWn.PTC in the root directory of the FAT32 partition, holding
 * the show in the wire.h format. Built on lib/src/emmc.c and pifat.c.
 */
#include <stdint.h>

int showfs_init(void); /* 0 = card and FAT32 partition found */
int showfs_exists(uint32_t slot);
int showfs_save(uint32_t slot, const uint8_t *buf, uint32_t len);
int showfs_load(uint32_t slot, uint8_t **buf, uint32_t *len); /* *buf is kalloc'd */
void showfs_list(void);                                       /* printk the root directory */

/* Point cmd_io (engine/include/cmd.h) at the functions above. */
void showfs_install(void);

#endif
