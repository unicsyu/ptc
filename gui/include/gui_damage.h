#ifndef GUI_DAMAGE_H
#define GUI_DAMAGE_H
/*
 * Damage tracking for the GUI: redraw only the parts of the screen that
 * changed, without reading the screen back.
 *
 * Between gui_damage_begin() and gui_damage_end(), gui_draw_char() and
 * gui_draw_rect() (everything the GUI draws goes through those two) record an
 * op instead of writing pixels. gui_damage_end() hashes, per 32x16 tile, the
 * ops that touch it, in drawing order, and indexes them per tile. A tile whose
 * hash differs from the one on screen is dirty; gui_damage_flush() replays a
 * dirty tile's ops clipped to it, straight into the framebuffer. Dirty tiles
 * stay dirty until flushed, across frames, so the caller can flush a few at a
 * time (the Pi does, between engine ticks).
 */
#include <stdint.h>
#include "gui_config.h"

#define GD_TILE_W 32
#define GD_TILE_H 16
#define GD_TX (RAW_FB_W / GD_TILE_W)
#define GD_TY (RAW_FB_H / GD_TILE_H)
#define GD_TILES (GD_TX * GD_TY)
#define GD_MAX_OPS 16384   /* a full screen of text is 160 x 45 = 7200 chars */
#define GD_MAX_LINKS 65536 /* (op, tile) pairs; past it, replay scans every op */

typedef struct
{
    int16_t x, y;
    uint16_t w, h;
    uint32_t color;
    uint8_t ch; /* 0: a rectangle; else the glyph */
} gd_op_t;

typedef struct gui_damage
{
    uint32_t *fb; /* the screen */
    int pitch;    /* pixels per row */
    uint32_t n_ops, n_links;
    int overflow;      /* ops past GD_MAX_OPS were lost: the frame is not used */
    int link_overflow; /* the per-tile index is incomplete: replay scans all ops */
    uint32_t qn, qi;   /* dirty tiles queued at the last end/invalidate, next to draw */
    uint16_t queue[GD_TILES];
    uint32_t hash[GD_TILES];  /* the frame last recorded */
    uint32_t shown[GD_TILES]; /* what is on the screen */
    int32_t head[GD_TILES], tail[GD_TILES];
    int32_t link_next[GD_MAX_LINKS];
    uint16_t link_op[GD_MAX_LINKS];
    gd_op_t ops[GD_MAX_OPS];
} gui_damage_t;

/* The recorder the primitives write to while set (gui_renderers.c). */
extern gui_damage_t *gui_rec;

/* fb: RAW_FB_W x RAW_FB_H pixels, pitch_px apart. Everything starts dirty. */
void gui_damage_init(gui_damage_t *d, uint32_t *fb, int pitch_px);
void gui_damage_begin(gui_damage_t *d);
/* Returns the number of dirty tiles (0 when the frame overflowed: it is
 * dropped and the screen keeps the previous one). */
uint32_t gui_damage_end(gui_damage_t *d);
/* Redraw up to max dirty tiles; returns how many were drawn. */
uint32_t gui_damage_flush(gui_damage_t *d, uint32_t max);
uint32_t gui_damage_pending(const gui_damage_t *d);
/* Mark every tile dirty (the screen was overwritten or is unknown). */
void gui_damage_invalidate(gui_damage_t *d);

/* Called by the primitives while recording. */
void gui_damage_op(gui_damage_t *d, uint8_t ch, int x, int y, int w, int h, uint32_t color);

/* Clipped rasterizers (gui_renderers.c), the same pixels as the primitives. */
void gui_raster_rect(uint32_t *fb, int pitch, int cx0, int cy0, int cx1, int cy1, int x, int y, int w, int h,
                     uint32_t color);
void gui_raster_char(uint32_t *fb, int pitch, int cx0, int cy0, int cx1, int cy1, unsigned char c, int x, int y,
                     uint32_t color);
#endif
