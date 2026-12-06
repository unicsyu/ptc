#ifndef CMD_H
#define CMD_H
/*
 * The command-line state machine shared by preview (host, while typing) and
 * execution (Pi, or host offline). One call, cmd_eval(), parses the token
 * bytes, validates them against an engine state, and, with CMD_EXEC,
 * executes. Grammar and semantics: CMD.md.
 */
#include "engine.h"

#define CMD_MAX_LINE 256
#define CMD_MSG_LEN 160

/* flags */
#define CMD_EXEC 1u      /* mutate the engine */
#define CMD_CONFIRMED 2u /* the user already confirmed */

typedef enum
{
    CR_OK = 0,     /* complete */
    CR_WARN,       /* complete, with a semantic warning (executes) */
    CR_CONFIRM,    /* EXEC only: needs confirmation, nothing was done */
    CR_ERROR,      /* semantic error: nothing was done */
    CR_SYNTAX,     /* invalid token / value at err_pos */
    CR_INCOMPLETE, /* valid prefix; msg holds "expects: ..." */
    CR_EMPTY,
} cmd_status_t;

typedef struct
{
    cmd_status_t status;
    uint32_t err_pos;
    char msg[CMD_MSG_LEN];
    /* the input with out-of-range values clamped in place (F17) */
    char fixed[CMD_MAX_LINE];
    uint8_t fixed_changed;
} cmd_result_t;

/* Platform hooks for Save/Load (may be NULL: the command then errors). */
typedef struct
{
    int (*slot_exists)(uint32_t slot);
    int (*save)(uint32_t slot, const uint8_t *buf, uint32_t len);
    /* on success returns 0 and a kalloc'd buffer the caller kfree's */
    int (*load)(uint32_t slot, uint8_t **buf, uint32_t *len);
    /* Load Effect: read fx/NN-*.lua for slot. On success returns 0, a kalloc'd
     * buffer the caller kfree's, and the file's name (e.g. "01-wave.lua"). */
    int (*fx_read)(uint32_t slot, char *file, uint32_t filesz, uint8_t **buf, uint32_t *len);
} cmd_io_t;
extern cmd_io_t cmd_io;

void cmd_eval(show_engine_t *e, const char *line, uint32_t flags, cmd_result_t *r);

/* Expand token bytes into display words: "c1t5a50" -> "Chan 1 Thru 5 At 50". */
void cmd_display(const char *line, char *out, uint32_t cap);

/* Whether a byte may be typed into the command buffer. */
int cmd_is_token(int key);

const char *cmd_status_name(cmd_status_t s);

#endif
