#include "cmdline.h"
#include "keys.h"
#include "sb.h"

static void set_reply(cmdline_t *cl, cmd_status_t status, const char *msg)
{
    sb_t sb;
    sb_init(&sb, cl->reply, sizeof(cl->reply));
    sb_puts(&sb, msg ? msg : "");
    cl->reply_status = status;
    cl->has_reply = 1;
}

void cmdline_init(cmdline_t *cl)
{
    memset(cl, 0, sizeof(*cl));
    cl->state = CL_EDIT;
    cl->preview.status = CR_EMPTY;
}

void cmdline_refresh(cmdline_t *cl, show_engine_t *mirror)
{
    cl->buf[cl->len] = 0;
    cmd_eval(mirror, cl->buf, 0, &cl->preview);
    if (cl->preview.fixed_changed && cl->state == CL_EDIT)
    {
        /* F17: rewrite out-of-range values in place */
        uint32_t n = strlen(cl->preview.fixed);
        memcpy(cl->buf, cl->preview.fixed, n + 1);
        cl->len = n;
    }
}

static void clear_line(cmdline_t *cl, show_engine_t *mirror)
{
    cl->len = 0;
    cl->buf[0] = 0;
    cl->state = CL_EDIT;
    cmdline_refresh(cl, mirror);
}

static cl_action_t immediate(char tok, char *out)
{
    out[0] = tok;
    out[1] = 0;
    return CLA_IMMEDIATE;
}

cl_action_t cmdline_key(cmdline_t *cl, show_engine_t *mirror, int key, uint32_t now_ms, char *out)
{
    out[0] = 0;

    /* keys that are never command-line input */
    if (key >= KEY_UP && key <= KEY_PAGE_BACK)
        return CLA_KEY;
    if (key >= KEY_F(1) && key <= KEY_F(12))
        return CLA_KEY;

    if (cl->state == CL_WAIT)
        return CLA_NONE;

    if (key == KEY_PGDN)
        return immediate(TOK_NEXT, out);
    if (key == KEY_PGUP)
        return immediate(TOK_PREV, out);
    if (key == KEY_PAUSE)
        return immediate(TOK_BUMP, out); /* "b": bump the current cue's effects */

    if (cl->state == CL_CONFIRM)
    {
        if (key == KEY_ENTER)
        {
            memcpy(out, cl->buf, cl->len + 1);
            cl->state = CL_WAIT;
            cl->wait_since_ms = now_ms;
            return CLA_CONFIRM;
        }
        if (key == KEY_ESC)
        {
            cl->state = CL_EDIT;
            set_reply(cl, CR_ERROR, "cancelled");
            cmdline_refresh(cl, mirror);
        }
        return CLA_NONE;
    }

    if (cl->state == CL_DONE)
    {
        if (key == KEY_ENTER)
            return CLA_NONE;
        if (key == KEY_BKSP || key == KEY_ESC)
        {
            clear_line(cl, mirror);
            return CLA_NONE;
        }
        if (!cmd_is_token(key))
            return CLA_NONE;
        clear_line(cl, mirror); /* a new line; actions apply to the selection */
    }

    /* CL_EDIT */
    switch (key)
    {
    case KEY_ENTER:
        if (cl->preview.status == CR_INCOMPLETE || cl->preview.status == CR_SYNTAX ||
            cl->preview.status == CR_EMPTY)
            return CLA_NONE; /* G24: blocked locally */
        memcpy(out, cl->buf, cl->len + 1);
        cl->state = CL_WAIT;
        cl->wait_since_ms = now_ms;
        return CLA_SUBMIT;
    case KEY_ESC:
        if (cl->len)
        {
            clear_line(cl, mirror);
            return CLA_NONE;
        }
        return immediate(TOK_CLEARSEL, out);
    case KEY_BKSP:
        if (cl->len)
        {
            cl->buf[--cl->len] = 0;
            cmdline_refresh(cl, mirror);
        }
        return CLA_NONE;
    }

    if (!cmd_is_token(key) || cl->len + 1 >= CMD_MAX_LINE)
        return CLA_NONE;
    cl->buf[cl->len++] = (char)key;
    cl->buf[cl->len] = 0;
    cl->has_reply = 0;
    cmdline_refresh(cl, mirror);
    return CLA_NONE;
}

void cmdline_reply(cmdline_t *cl, show_engine_t *mirror, cmd_status_t status, const char *msg)
{
    if (cl->state != CL_WAIT)
        return;
    set_reply(cl, status, msg);
    switch (status)
    {
    case CR_OK:
    case CR_WARN:
        cl->state = CL_DONE;
        break;
    case CR_CONFIRM:
        cl->state = CL_CONFIRM;
        break;
    default:
        cl->state = CL_EDIT; /* keep the line for editing */
        break;
    }
    cmdline_refresh(cl, mirror);
}

void cmdline_immediate_reply(cmdline_t *cl, cmd_status_t status, const char *msg)
{
    set_reply(cl, status, msg);
}

void cmdline_poll(cmdline_t *cl, uint32_t now_ms)
{
    uint32_t limit = (cl->buf[0] == TOK_SAVE || cl->buf[0] == TOK_LOAD) ? CL_FILE_TIMEOUT_MS : CL_WAIT_TIMEOUT_MS;
    if (cl->state == CL_WAIT && now_ms - cl->wait_since_ms > limit)
    {
        cl->state = CL_EDIT;
        set_reply(cl, CR_ERROR, "no reply from Pi");
    }
}
