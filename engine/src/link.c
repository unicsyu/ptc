#include "link.h"
#include "wire.h"
#include "sb.h"
#include "crc32.h"
#include "keys.h"
#include "mem.h"

/* ---- little-endian helpers ---- */

static void put16(uint8_t *p, uint32_t v)
{
    p[0] = (uint8_t)v;
    p[1] = (uint8_t)(v >> 8);
}

static void put32(uint8_t *p, uint32_t v)
{
    put16(p, v);
    put16(p + 2, v >> 16);
}

static uint32_t get16(const uint8_t *p) { return p[0] | ((uint32_t)p[1] << 8); }

static uint32_t get32(const uint8_t *p) { return get16(p) | (get16(p + 2) << 16); }

/* ---- framing ---- */

#define MAGIC0 'P'
#define MAGIC1 'T'

uint32_t link_encode(uint8_t *out, uint8_t type, uint8_t seq, const void *payload, uint32_t len)
{
    out[0] = MAGIC0;
    out[1] = MAGIC1;
    out[2] = type;
    out[3] = seq;
    put16(out + 4, len);
    if (len)
        memcpy(out + 6, payload, len);
    put32(out + 6 + len, crc32(out + 2, 4 + len));
    return len + LINK_FRAME_OVERHEAD;
}

enum
{
    RX_M0,
    RX_M1,
    RX_BODY /* header after the magic, payload, crc */
};

int link_rx_byte(link_rx_t *rx, uint8_t b, link_frame_t *f)
{
    switch (rx->state)
    {
    case RX_M0:
        if (b == MAGIC0)
            rx->state = RX_M1;
        else
            rx->skipped++;
        return 0;
    case RX_M1:
        if (b == MAGIC1)
        {
            rx->state = RX_BODY;
            rx->got = 0;
            rx->need = 4; /* type seq len16, then grows */
        }
        else
        {
            rx->skipped++;
            rx->state = b == MAGIC0 ? RX_M1 : RX_M0;
        }
        return 0;
    default:
        break;
    }

    rx->buf[rx->got++] = b;
    if (rx->got == 4 && rx->need == 4)
    {
        uint32_t len = get16(rx->buf + 2);
        if (len > LINK_MAX_PAYLOAD)
        {
            rx->bad++;
            rx->state = RX_M0;
            return -1;
        }
        rx->need = 4 + len + 4;
    }
    if (rx->got < rx->need)
        return 0;

    rx->state = RX_M0;
    uint32_t len = get16(rx->buf + 2);
    if (crc32(rx->buf, 4 + len) != get32(rx->buf + 4 + len))
    {
        rx->bad++;
        return -1;
    }
    f->type = rx->buf[0];
    f->seq = rx->buf[1];
    f->len = (uint16_t)len;
    f->payload = rx->buf + 4;
    return 1;
}

static int send_frame(link_io_t *io, uint8_t type, uint8_t seq, const void *payload, uint32_t len)
{
    static uint8_t frame[LINK_MAX_FRAME];
    if (len > LINK_MAX_PAYLOAD || io->room(io->ctx) < len + LINK_FRAME_OVERHEAD)
        return -1;
    io->send(io->ctx, frame, link_encode(frame, type, seq, payload, len));
    return 0;
}

/* ---- Pi endpoint ---- */

void linkpi_init(link_pi_t *lp, show_engine_t *e, link_io_t io, uint8_t *state_buf, uint8_t *upload_buf,
                 uint32_t buf_cap)
{
    memset(lp, 0, sizeof(*lp));
    lp->e = e;
    lp->io = io;
    lp->state_buf = state_buf;
    lp->upload_buf = upload_buf;
    lp->buf_cap = buf_cap;
}

void linkpi_log(link_pi_t *lp, const char *text)
{
    uint32_t n = strlen(text);
    while (n)
    {
        uint32_t k = n > 256 ? 256 : n;
        if (send_frame(&lp->io, LM_LOG, 0, text, k) < 0)
            return; /* best effort */
        text += k;
        n -= k;
    }
}

static int send_result(link_pi_t *lp)
{
    uint8_t p[5 + CMD_MSG_LEN];
    uint32_t m = strlen(lp->result_msg);
    p[0] = lp->result_status;
    put32(p + 1, lp->e->version);
    memcpy(p + 5, lp->result_msg, m);
    if (send_frame(&lp->io, LM_RESULT, lp->result_seq, p, 5 + m) < 0)
        return -1;
    lp->has_result = 0;
    return 0;
}

static void hold_result(link_pi_t *lp, uint8_t seq, cmd_status_t status, const char *msg)
{
    if (lp->has_result) /* a newer command came in first: release the older result now */
        send_result(lp);
    lp->has_result = 1;
    lp->result_seq = seq;
    lp->result_status = (uint8_t)status;
    sb_t sb;
    sb_init(&sb, lp->result_msg, sizeof(lp->result_msg));
    sb_puts(&sb, msg);
}

static void handle_cmd(link_pi_t *lp, const link_frame_t *f)
{
    static cmd_result_t r;
    char line[CMD_MAX_LINE];
    if (f->len < 1 || f->len - 1 >= CMD_MAX_LINE)
    {
        hold_result(lp, f->seq, CR_ERROR, "command too long");
        return;
    }
    memcpy(line, f->payload + 1, f->len - 1);
    line[f->len - 1] = 0;
    uint32_t flags = CMD_EXEC | ((f->payload[0] & LINK_CMD_CONFIRMED) ? CMD_CONFIRMED : 0);
    uint32_t before = lp->e->version;
    cmd_eval(lp->e, line, flags, &r);
    if (lp->e->version != before)
        lp->state_dirty = 1; /* F19: the host waits for this state */
    hold_result(lp, f->seq, r.status, r.msg);
}

static void handle_upload(link_pi_t *lp, const link_frame_t *f)
{
    static show_engine_t check;
    if (f->len < 8)
        return;
    uint32_t total = get32(f->payload), off = get32(f->payload + 4), n = f->len - 8u;
    if (off == 0)
    {
        lp->upload_total = total;
        lp->upload_got = 0;
    }
    if (total != lp->upload_total || off != lp->upload_got || total > lp->buf_cap || off + n > total)
    {
        lp->upload_got = 0xFFFFFFFFu; /* broken transfer: ignore until offset 0 */
        if (off + n >= total)
            hold_result(lp, f->seq, CR_ERROR, "upload broken (lost frame); try again");
        return;
    }
    memcpy(lp->upload_buf + off, f->payload + 8, n);
    lp->upload_got += n;
    if (lp->upload_got < total)
        return;

    /* validate on a scratch engine first, so a bad upload keeps the show */
    engine_init(&check);
    check.now_ms = lp->e->now_ms;
    int ok = engine_deserialize(&check, lp->upload_buf, total) == 0;
    engine_fx_free(&check); /* its Lua state too */
    engine_reset(&check);
    if (ok)
    {
        uint32_t version = lp->e->version;
        engine_deserialize(lp->e, lp->upload_buf, total);
        lp->e->version = version + 1;
        lp->state_dirty = 1;
    }
    hold_result(lp, f->seq, ok ? CR_OK : CR_ERROR, ok ? "show uploaded" : "upload rejected: bad show data");
}

/* Load Effect from the host: assemble, compile, answer like a command */
static void handle_fxdef(link_pi_t *lp, const link_frame_t *f)
{
    static uint8_t buf[2 + FX_FILE_LEN + FX_SRC_MAX];
    if (f->len < 8)
        return;
    uint32_t total = get32(f->payload), off = get32(f->payload + 4), n = f->len - 8u;
    if (off == 0)
    {
        lp->fxdef_total = total;
        lp->fxdef_got = 0;
    }
    if (total != lp->fxdef_total || off != lp->fxdef_got || total > sizeof(buf) || off + n > total)
    {
        lp->fxdef_got = 0xFFFFFFFFu;
        if (off + n >= total)
            hold_result(lp, f->seq, CR_ERROR, total > sizeof(buf) ? "script too long (over 4096 bytes)"
                                                                  : "Load Effect broken (lost frame); try again");
        return;
    }
    memcpy(buf + off, f->payload + 8, n);
    lp->fxdef_got += n;
    if (lp->fxdef_got < total)
        return;

    uint32_t slot = buf[0], fl = buf[1];
    char file[FX_FILE_LEN], err[FX_ERR_LEN];
    if (total < 2 || fl >= sizeof(file) || 2 + fl > total)
    {
        hold_result(lp, f->seq, CR_ERROR, "bad Load Effect frame");
        return;
    }
    memcpy(file, buf + 2, fl);
    file[fl] = 0;
    if (engine_fx_define(lp->e, slot, file, (const char *)buf + 2 + fl, total - 2 - fl, err, sizeof(err)) < 0)
    {
        hold_result(lp, f->seq, CR_ERROR, err);
        return;
    }
    lp->e->version++;
    lp->state_dirty = 1;
    sb_t sb;
    sb_init(&sb, err, sizeof(err));
    sb_puts(&sb, "Effect ");
    sb_putu(&sb, slot);
    sb_puts(&sb, " (");
    sb_puts(&sb, lp->e->fx[slot].info.name);
    sb_puts(&sb, ") loaded from ");
    sb_puts(&sb, file);
    hold_result(lp, f->seq, CR_OK, err);
}

void linkpi_rx(link_pi_t *lp, const uint8_t *bytes, uint32_t n)
{
    link_frame_t f;
    for (uint32_t i = 0; i < n; i++)
    {
        int k = link_rx_byte(&lp->rx, bytes[i], &f);
        if (k < 0)
            linkpi_log(lp, "link: dropped a bad frame from the host\n");
        if (k <= 0)
            continue;
        switch (f.type)
        {
        case LM_CMD: handle_cmd(lp, &f); break;
        case LM_STATE_REQ: lp->state_dirty = 1; break;
        case LM_UPLOAD: handle_upload(lp, &f); break;
        case LM_FXDEF: handle_fxdef(lp, &f); break;
        case LM_OP: /* a control surface: no RESULT, the next STATE shows it */
            if (engine_op(lp->e, f.payload, f.len) == 0)
                lp->state_dirty = 1;
            break;
        case LM_PING:
        {
            uint8_t p[12];
            put32(p, lp->uptime_ms);
            put32(p + 4, lp->dmx_hz);
            put32(p + 8, lp->e->version);
            send_frame(&lp->io, LM_PONG, f.seq, p, sizeof(p));
            break;
        }
        default: break;
        }
    }
}

void linkpi_poll(link_pi_t *lp, uint32_t now_ms)
{
    if ((int32_t)(now_ms - lp->next_state_ms) >= 0)
    {
        lp->next_state_ms = now_ms + LINK_STATE_PERIOD_MS;
        lp->state_dirty = 1;
    }

    /* take a new snapshot when asked and none is in flight */
    if (lp->state_dirty && !lp->state_active)
    {
        int len = engine_serialize(lp->e, lp->state_buf, lp->buf_cap);
        lp->state_dirty = 0;
        if (len < 0)
            linkpi_log(lp, "link: show too large for the state buffer\n");
        else
        {
            lp->state_active = 1;
            lp->state_len = (uint32_t)len;
            lp->state_off = 0;
            lp->state_version = lp->e->version;
        }
    }

    /* queue as many chunks as fit */
    while (lp->state_active)
    {
        static uint8_t chunk[12 + LINK_STATE_CHUNK];
        uint32_t n = lp->state_len - lp->state_off;
        if (n > LINK_STATE_CHUNK)
            n = LINK_STATE_CHUNK;
        put32(chunk, lp->state_version);
        put32(chunk + 4, lp->state_len);
        put32(chunk + 8, lp->state_off);
        memcpy(chunk + 12, lp->state_buf + lp->state_off, n);
        if (send_frame(&lp->io, LM_STATE, 0, chunk, 12 + n) < 0)
            break;
        lp->state_off += n;
        if (lp->state_off >= lp->state_len)
            lp->state_active = 0;
    }

    /* F19: the result goes out after the state it produced */
    if (lp->has_result && !lp->state_active && !lp->state_dirty)
        send_result(lp);

    if ((int32_t)(now_ms - lp->next_live_ms) >= 0)
    {
        static uint8_t p[10 + DMX_UNIVERSE];
        put32(p, lp->e->version);
        put32(p + 4, lp->e->current_cue);
        put16(p + 8, DMX_UNIVERSE);
        memcpy(p + 10, lp->e->dmx + 1, DMX_UNIVERSE);
        if (send_frame(&lp->io, LM_LIVE, 0, p, sizeof(p)) == 0)
            lp->next_live_ms = now_ms + LINK_LIVE_PERIOD_MS;
    }
}

/* ---- host endpoint ---- */

void linkhost_init(link_host_t *lh, link_io_t io, link_host_cb_t cb, void *user, uint8_t *state_buf,
                   uint32_t buf_cap)
{
    memset(lh, 0, sizeof(*lh));
    lh->io = io;
    lh->cb = cb;
    lh->user = user;
    lh->state_buf = state_buf;
    lh->buf_cap = buf_cap;
    lh->state_got = 0xFFFFFFFFu;
}

static void host_frame(link_host_t *lh, const link_frame_t *f)
{
    const uint8_t *p = f->payload;
    switch (f->type)
    {
    case LM_RESULT:
        if (f->len >= 5 && lh->cb.result)
        {
            char msg[CMD_MSG_LEN];
            uint32_t m = f->len - 5u;
            if (m >= sizeof(msg))
                m = sizeof(msg) - 1;
            memcpy(msg, p + 5, m);
            msg[m] = 0;
            lh->cb.result(lh, f->seq, (cmd_status_t)p[0], get32(p + 1), msg);
        }
        break;
    case LM_STATE:
    {
        if (f->len < 12)
            break;
        uint32_t version = get32(p), total = get32(p + 4), off = get32(p + 8), n = f->len - 12u;
        if (off == 0)
        {
            lh->state_version = version;
            lh->state_total = total;
            lh->state_got = 0;
        }
        if (version != lh->state_version || total != lh->state_total || off != lh->state_got ||
            total > lh->buf_cap || off + n > total)
        {
            lh->state_got = 0xFFFFFFFFu; /* lost a chunk: wait for the next transfer */
            break;
        }
        memcpy(lh->state_buf + off, p + 12, n);
        lh->state_got += n;
        if (lh->state_got == total && lh->cb.state)
            lh->cb.state(lh, version, lh->state_buf, total);
        break;
    }
    case LM_LIVE:
        if (f->len >= 10 && lh->cb.live)
        {
            uint32_t n = get16(p + 8);
            if (10 + n <= f->len)
                lh->cb.live(lh, get32(p), get32(p + 4), p + 10, n);
        }
        break;
    case LM_LOG:
        if (lh->cb.log)
            lh->cb.log(lh, (const char *)p, f->len);
        break;
    case LM_PONG:
        if (f->len >= 12 && lh->cb.pong)
            lh->cb.pong(lh, get32(p), get32(p + 4), get32(p + 8));
        break;
    default: break;
    }
}

void linkhost_rx(link_host_t *lh, const uint8_t *bytes, uint32_t n, uint32_t now_ms)
{
    link_frame_t f;
    for (uint32_t i = 0; i < n; i++)
    {
        int k = link_rx_byte(&lh->rx, bytes[i], &f);
        if (k > 0)
        {
            lh->last_rx_ms = now_ms;
            host_frame(lh, &f);
        }
        else if (k < 0 && lh->cb.log)
        {
            static const char warn[] = "[host] link: dropped a bad frame from the Pi\n";
            lh->cb.log(lh, warn, sizeof(warn) - 1);
        }
    }
}

static int host_send(link_host_t *lh, uint8_t type, const void *payload, uint32_t len)
{
    uint8_t seq = ++lh->seq;
    return send_frame(&lh->io, type, seq, payload, len) < 0 ? -1 : seq;
}

int linkhost_cmd(link_host_t *lh, const char *line, uint8_t flags)
{
    uint8_t p[1 + CMD_MAX_LINE];
    uint32_t n = strlen(line);
    if (n >= CMD_MAX_LINE)
        return -1;
    p[0] = flags;
    memcpy(p + 1, line, n);
    return host_send(lh, LM_CMD, p, 1 + n);
}

int linkhost_ping(link_host_t *lh) { return host_send(lh, LM_PING, 0, 0); }

int linkhost_state_req(link_host_t *lh) { return host_send(lh, LM_STATE_REQ, 0, 0); }

int linkhost_op(link_host_t *lh, const uint8_t *op, uint32_t len) { return host_send(lh, LM_OP, op, len); }

int linkhost_upload(link_host_t *lh, const uint8_t *buf, uint32_t len)
{
    static uint8_t p[8 + LINK_STATE_CHUNK];
    int seq = -1;
    uint32_t off = 0;
    do
    {
        uint32_t n = len - off > LINK_STATE_CHUNK ? LINK_STATE_CHUNK : len - off;
        put32(p, len);
        put32(p + 4, off);
        memcpy(p + 8, buf + off, n);
        seq = host_send(lh, LM_UPLOAD, p, 8 + n);
        if (seq < 0)
            return -1;
        off += n;
    } while (off < len);
    return seq;
}

/* chunked send of one blob under `type` (u32 total, u32 offset, bytes) */
static int host_send_chunked(link_host_t *lh, uint8_t type, const uint8_t *buf, uint32_t len)
{
    static uint8_t p[8 + LINK_STATE_CHUNK];
    int seq = -1;
    uint32_t off = 0;
    do
    {
        uint32_t n = len - off > LINK_STATE_CHUNK ? LINK_STATE_CHUNK : len - off;
        put32(p, len);
        put32(p + 4, off);
        memcpy(p + 8, buf + off, n);
        seq = host_send(lh, type, p, 8 + n);
        if (seq < 0)
            return -1;
        off += n;
    } while (off < len);
    return seq;
}

int linkhost_line(link_host_t *lh, const char *line, uint8_t flags, char *err, uint32_t errsz)
{
    if (line[0] != TOK_FXLOAD)
        return linkhost_cmd(lh, line, flags);
    uint32_t slot = 0;
    for (const char *s = line + 1; *s >= '0' && *s <= '9'; s++)
        slot = slot * 10 + (uint32_t)(*s - '0');
    char file[FX_FILE_LEN];
    uint8_t *src = 0;
    uint32_t len = 0;
    sb_t sb;
    sb_init(&sb, err, errsz);
    if (slot < 1 || slot > MAX_FX || !cmd_io.fx_read || cmd_io.fx_read(slot, file, sizeof(file), &src, &len) < 0)
    {
        sb_puts(&sb, "no fx/");
        if (slot < 10)
            sb_putc(&sb, '0');
        sb_putu(&sb, slot);
        sb_puts(&sb, "-*.lua");
        return -2;
    }
    if (len > FX_SRC_MAX)
    {
        kfree(src);
        sb_puts(&sb, "script too long (over 4096 bytes)");
        return -2;
    }
    static uint8_t blob[2 + FX_FILE_LEN + FX_SRC_MAX];
    uint32_t fl = strlen(file);
    blob[0] = (uint8_t)slot;
    blob[1] = (uint8_t)fl;
    memcpy(blob + 2, file, fl);
    memcpy(blob + 2 + fl, src, len);
    kfree(src);
    return host_send_chunked(lh, LM_FXDEF, blob, 2 + fl + len);
}
