#ifndef SHOWDIR_H
#define SHOWDIR_H
/*
 * Show slots on the host (R8): slot n is <repo>/shows/SHOWn.PTC, the same
 * wire.h bytes the Pi writes to its SD card. Offline, Save / Load use these
 * through cmd_io; connected, the host keeps a copy of every Save the Pi makes.
 */
#include <stdint.h>

void showdir_init(const char *repo_dir);
int showdir_exists(uint32_t slot);
int showdir_save(uint32_t slot, const uint8_t *buf, uint32_t len);
int showdir_load(uint32_t slot, uint8_t **buf, uint32_t *len); /* *buf is malloc'd (kalloc on host) */
/* Load Effect: <repo>/fx/NN-*.lua */
int showdir_fx_read(uint32_t slot, char *file, uint32_t filesz, uint8_t **buf, uint32_t *len);
void showdir_install(void); /* point cmd_io at these */
const char *showdir_path(uint32_t slot);

#endif
