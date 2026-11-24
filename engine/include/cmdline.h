#ifndef CMDLINE_H
#define CMDLINE_H
/*
 * Command-line front end: the line buffer and its EDIT / WAIT / CONFIRM / DONE
 * states (CMD.md section 5). Platform independent. The platform feeds it keys
 * and forwards the lines it emits, either to the Pi or to a local engine, then
 * calls cmdline_reply() with the result.
 */
#include "cmd.h"

typedef enum
{
    CL_EDIT,    /* typing */
    CL_WAIT,    /* line submitted, waiting for the result; input locked */
    CL_CONFIRM, /* the evaluator asked for confirmation: Enter / Esc */
    CL_DONE,    /* executed: line shown with a diamond until the next key */
} cl_state_t;

typedef enum
{
    CLA_NONE,
    CLA_SUBMIT,    /* send `out` for execution */
    CLA_CONFIRM,   /* send `out` for execution with CMD_CONFIRMED */
    CLA_IMMEDIATE, /* send `out` (one internal token) for execution, no state change */
    CLA_KEY,       /* not a command-line key: platform handles it (tabs, scroll, boot) */
} cl_action_t;

#define CL_WAIT_TIMEOUT_MS 1000
#define CL_FILE_TIMEOUT_MS 10000 /* Save / Load wait on the SD card */

typedef struct
{
    char buf[CMD_MAX_LINE];
    uint32_t len;
    cl_state_t state;
    cmd_result_t preview;                 /* last local evaluation of buf */
    cmd_status_t reply_status;            /* last result from the executor */
    char reply[CMD_MSG_LEN];
    uint8_t has_reply;
    uint32_t wait_since_ms;
} cmdline_t;

void cmdline_init(cmdline_t *cl);

/* Feed one key (keys.h). `mirror` is the engine used for preview tips.
 * `out` receives the bytes to send (CMD_MAX_LINE). */
cl_action_t cmdline_key(cmdline_t *cl, show_engine_t *mirror, int key, uint32_t now_ms, char *out);

/* Result of a CLA_SUBMIT / CLA_CONFIRM. */
void cmdline_reply(cmdline_t *cl, show_engine_t *mirror, cmd_status_t status, const char *msg);

/* Result of a CLA_IMMEDIATE: shown, but the line state is untouched. */
void cmdline_immediate_reply(cmdline_t *cl, cmd_status_t status, const char *msg);

/* Call regularly: unlocks a WAIT that got no reply. */
void cmdline_poll(cmdline_t *cl, uint32_t now_ms);

/* Re-run the preview (e.g. after the mirror state changed). */
void cmdline_refresh(cmdline_t *cl, show_engine_t *mirror);

#endif
