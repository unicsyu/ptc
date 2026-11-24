#ifndef PTCLINK_H
#define PTCLINK_H
/*
 * Host transport for the Pi link (Linux): tty discovery through `pi --list`,
 * raw tty I/O at the bootloader baud, the F12 boot command, pings and
 * timeouts, and Pi LOG output to stdout and pi.log (H5). The protocol itself
 * is engine/src/link.c; the application gets its callbacks.
 */
#include <sys/types.h>
#include <stdio.h>
#include "link.h"

#define PTCLINK_BAUD 1152000
#define PTCLINK_PING_MS 1000
#define PTCLINK_TIMEOUT_MS 3000

typedef enum
{
    PL_CLOSED,  /* no tty */
    PL_BOOTING, /* boot command running */
    PL_SILENT,  /* tty open, no answer yet (not running PTC firmware?) */
    PL_UP,      /* answering */
} ptclink_state_t;

typedef struct
{
    ptclink_state_t state;
    int fd;
    char tty[96];
    char detail[1200]; /* status text for the UI */
    link_host_t lh;
    uint32_t last_ping_ms, opened_ms, last_retry_ms;
    uint32_t uptime_ms, dmx_hz;

    pid_t boot_pid;
    int boot_fd;
    char boot_line[512];
    uint32_t boot_len;

    FILE *log;
    int log_at_line_start;
} ptclink_t;

/* cb.pong and cb.log are wrapped: the link uses them for its own state and
 * logging, then forwards them. */
void ptclink_init(ptclink_t *pl, link_host_cb_t cb, void *user, const char *log_path);

/* Find the tty (`pi --list`) and open it. Returns 0 if a tty was opened. */
int ptclink_connect(ptclink_t *pl);
void ptclink_close(ptclink_t *pl);

/* Run the boot command (PTC_BOOT_CMD, default `pi --reboot <repo>/main.bin`)
 * with stdin = /dev/null; the tty is reopened when it exits. */
int ptclink_boot(ptclink_t *pl, const char *repo_dir);

/* Call every loop: reads the tty, pings, timeouts, boot progress. */
void ptclink_poll(ptclink_t *pl, uint32_t now_ms);

uint32_t ptclink_now_ms(void);

#endif
