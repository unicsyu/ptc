#include "gui_engine.h"
#include "gui_config.h"
#include "sb.h"

#define WHITE 0xFFFFFF
#define YELLOW 0xFFFF00
#define RED 0xFF4040
#define GREEN 0x40FF40
#define GREY 0x909090

static void render_cue_list(show_engine_t *e)
{
    int y = 10;
    for (struct list_head *pos = e->cues.next; pos != &e->cues && y < 520; pos = pos->next)
    {
        cue_t *c = container_of(pos, cue_t, list);
        char line[48];
        sb_t sb;
        sb_init(&sb, line, sizeof(line));
        sb_puts(&sb, "Cue ");
        sb_cue(&sb, c->number);
        sb_puts(&sb, "  ");
        sb_secs(&sb, c->time_ms);
        sb_puts(&sb, "s");
        gui_draw_string(line, 10, y, c->number == e->current_cue ? YELLOW : WHITE);
        y += 20;
    }
}

static uint32_t status_color(cmd_status_t s)
{
    switch (s)
    {
    case CR_OK: return GREEN;
    case CR_WARN:
    case CR_CONFIRM: return YELLOW;
    case CR_INCOMPLETE: return GREY;
    default: return RED;
    }
}

static void render_cmdline(cmdline_t *cl)
{
    char display[CMD_MAX_LINE * 3];
    cmd_display(cl->buf, display, sizeof(display));
    if (cl->state == CL_DONE)
    {
        sb_t sb;
        sb_init(&sb, display + strlen(display), sizeof(display) - strlen(display));
        sb_puts(&sb, " *"); /* the font has no diamond glyph yet */
    }
    gui_draw_string(display, 10, 680, WHITE);

    const char *tip = cl->preview.msg;
    uint32_t color = status_color(cl->preview.status);
    if (cl->state == CL_WAIT)
    {
        tip = "waiting for Pi...";
        color = GREY;
    }
    else if (cl->has_reply && (cl->state != CL_EDIT || cl->len == 0 || cl->reply_status >= CR_CONFIRM))
    {
        tip = cl->reply;
        color = status_color(cl->reply_status);
    }
    gui_draw_string_align_right(tip, RAW_FB_W - 10, 700, color);
}

void gui_render_engine_state(show_engine_t *e, cmdline_t *cl)
{
    gui_cls(0x000000);

    char line[48];
    sb_t sb;
    sb_init(&sb, line, sizeof(line));
    sb_puts(&sb, "Cue: ");
    if (e->current_cue)
        sb_cue(&sb, e->current_cue);
    else
        sb_puts(&sb, "-");
    if (engine_is_modified(e))
        sb_puts(&sb, " (modified)");
    gui_draw_string(line, 600, 10, WHITE);

    for (int i = 0; i < 24; i++)
    {
        sb_init(&sb, line, sizeof(line));
        sb_puts(&sb, "DMX ");
        sb_putu(&sb, i + 1);
        sb_puts(&sb, ": ");
        sb_putu(&sb, e->dmx[i + 1]);
        gui_draw_string(line, 600, 30 + i * 20, WHITE);
    }

    render_cue_list(e);
    if (cl)
        render_cmdline(cl);
}
