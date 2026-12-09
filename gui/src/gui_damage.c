/*
 * gui_damage.c -- redraw only the tiles that changed (gui_damage.h).
 */
#include "gui_damage.h"

static uint32_t fmix(uint32_t h) /* MurmurHash3's finalizer */
{
    h ^= h >> 16;
    h *= 0x85ebca6bu;
    h ^= h >> 13;
    h *= 0xc2b2ae35u;
    h ^= h >> 16;
    return h;
}

void gui_damage_init(gui_damage_t *d, uint32_t *fb, int pitch_px)
{
    d->fb = fb;
    d->pitch = pitch_px;
    d->n_ops = d->n_links = 0;
    d->overflow = 1; /* nothing recorded yet: nothing to flush */
    d->link_overflow = 0;
    d->qn = d->qi = 0;
    for (uint32_t t = 0; t < GD_TILES; t++)
    {
        d->hash[t] = 0;
        d->shown[t] = 1;
        d->head[t] = d->tail[t] = -1;
    }
}

void gui_damage_begin(gui_damage_t *d)
{
    d->n_ops = 0;
    d->overflow = 0;
    gui_rec = d;
}

void gui_damage_op(gui_damage_t *d, uint8_t ch, int x, int y, int w, int h, uint32_t color)
{
    if (w <= 0 || h <= 0 || x >= RAW_FB_W || y >= RAW_FB_H || x + w <= 0 || y + h <= 0)
        return; /* draws nothing on screen */
    if (x < 0) /* keep the op inside int16 (clipping is the same) */
        w += x, x = 0;
    if (y < 0)
        h += y, y = 0;
    if (w > RAW_FB_W)
        w = RAW_FB_W;
    if (h > RAW_FB_H)
        h = RAW_FB_H;
    if (d->n_ops == GD_MAX_OPS)
    {
        d->overflow = 1;
        return;
    }
    gd_op_t *o = &d->ops[d->n_ops++];
    o->x = (int16_t)x, o->y = (int16_t)y, o->w = (uint16_t)w, o->h = (uint16_t)h;
    o->color = color;
    o->ch = ch;
}

static uint32_t requeue(gui_damage_t *d)
{
    d->qn = d->qi = 0;
    for (uint32_t t = 0; t < GD_TILES; t++)
        if (d->hash[t] != d->shown[t])
            d->queue[d->qn++] = (uint16_t)t;
    return d->qn;
}

uint32_t gui_damage_end(gui_damage_t *d)
{
    gui_rec = 0;
    if (d->overflow)
        return 0;
    for (uint32_t t = 0; t < GD_TILES; t++)
    {
        d->hash[t] = 2166136261u;
        d->head[t] = d->tail[t] = -1;
    }
    d->n_links = 0;
    d->link_overflow = 0;
    for (uint32_t i = 0; i < d->n_ops; i++)
    {
        const gd_op_t *o = &d->ops[i];
        uint32_t k = fmix(((uint32_t)(uint16_t)o->x << 16 | (uint16_t)o->y) ^ 0x9e3779b9u);
        k = fmix(k ^ ((uint32_t)o->w << 16 | o->h));
        k = fmix(k ^ o->color);
        k = fmix(k ^ o->ch);
        int x1 = o->x + o->w, y1 = o->y + o->h;
        if (x1 > RAW_FB_W)
            x1 = RAW_FB_W;
        if (y1 > RAW_FB_H)
            y1 = RAW_FB_H;
        int tx0 = o->x / GD_TILE_W, tx1 = (x1 - 1) / GD_TILE_W;
        int ty0 = o->y / GD_TILE_H, ty1 = (y1 - 1) / GD_TILE_H;
        for (int ty = ty0; ty <= ty1; ty++)
            for (int tx = tx0; tx <= tx1; tx++)
            {
                uint32_t t = (uint32_t)(ty * GD_TX + tx);
                d->hash[t] = (d->hash[t] ^ k) * 16777619u;
                if (d->n_links == GD_MAX_LINKS)
                {
                    d->link_overflow = 1;
                    continue;
                }
                int32_t l = (int32_t)d->n_links++;
                d->link_op[l] = (uint16_t)i;
                d->link_next[l] = -1;
                if (d->tail[t] < 0)
                    d->head[t] = l;
                else
                    d->link_next[d->tail[t]] = l;
                d->tail[t] = l;
            }
    }
    return requeue(d);
}

uint32_t gui_damage_pending(const gui_damage_t *d)
{
    if (d->overflow)
        return 0;
    return d->qn - d->qi; /* an upper bound: a queued tile may have come back clean */
}

static void draw_op(gui_damage_t *d, const gd_op_t *o, int cx0, int cy0, int cx1, int cy1)
{
    if (o->ch)
        gui_raster_char(d->fb, d->pitch, cx0, cy0, cx1, cy1, o->ch, o->x, o->y, o->color);
    else
        gui_raster_rect(d->fb, d->pitch, cx0, cy0, cx1, cy1, o->x, o->y, o->w, o->h, o->color);
}

static void draw_tile(gui_damage_t *d, uint32_t t)
{
    int cx0 = (int)(t % GD_TX) * GD_TILE_W, cy0 = (int)(t / GD_TX) * GD_TILE_H;
    int cx1 = cx0 + GD_TILE_W, cy1 = cy0 + GD_TILE_H;
    if (!d->link_overflow)
    {
        for (int32_t l = d->head[t]; l >= 0; l = d->link_next[l])
            draw_op(d, &d->ops[d->link_op[l]], cx0, cy0, cx1, cy1);
        return;
    }
    for (uint32_t i = 0; i < d->n_ops; i++) /* the index is incomplete: scan */
    {
        const gd_op_t *o = &d->ops[i];
        if (o->x < cx1 && o->x + o->w > cx0 && o->y < cy1 && o->y + o->h > cy0)
            draw_op(d, o, cx0, cy0, cx1, cy1);
    }
}

uint32_t gui_damage_flush(gui_damage_t *d, uint32_t max)
{
    if (d->overflow)
        return 0;
    uint32_t drawn = 0;
    while (d->qi < d->qn && drawn < max)
    {
        uint32_t t = d->queue[d->qi++];
        if (d->hash[t] == d->shown[t])
            continue;
        draw_tile(d, t);
        d->shown[t] = d->hash[t];
        drawn++;
    }
    return drawn;
}

void gui_damage_invalidate(gui_damage_t *d)
{
    for (uint32_t t = 0; t < GD_TILES; t++)
        d->shown[t] = ~d->hash[t];
    requeue(d);
}
