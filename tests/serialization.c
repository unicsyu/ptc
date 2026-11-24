/*
 * Field-by-field round trip of the wire format (engine/include/wire.h),
 * plus rejection of malformed input. Script-level round trips live in
 * scripts/serialize.ptc.
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "engine.h"
#include "wire.h"

static int checks_run, checks_failed;

#define CHECK(cond, ...)                                    \
    do                                                      \
    {                                                       \
        checks_run++;                                       \
        if (!(cond))                                        \
        {                                                   \
            checks_failed++;                                \
            printf("  [FAIL] %s:%d: ", __FILE__, __LINE__); \
            printf(__VA_ARGS__);                            \
            printf("\n");                                   \
        }                                                   \
    } while (0)

static show_engine_t a, b;

static void build(show_engine_t *e)
{
    engine_init(e);
    fixture_type_t *t = &e->types[3];
    t->defined = 1;
    t->chan_count = 19;
    t->offset[P_DIM] = 8;
    t->offset[P_PAN] = 1;
    t->offset[P_TILT] = 2;
    t->pan_range = 540;
    t->tilt_range = 270;
    t->n_defaults = 2;
    t->defaults[0] = (type_default_t){7, 255};
    t->defaults[1] = (type_default_t){16, 0};

    engine_patch(e, 1, 3, 1);
    engine_patch(e, 999, 3, 400);
    e->chan[1]->val[P_DIM] = 200;
    e->chan[999]->val[P_PAN] = 17;

    engine_record(e, CUE_MAKE(1, 0, 0), 2500);
    e->chan[1]->val[P_DIM] = 10;
    engine_record(e, CUE_MAKE(2, 5, 1), 0);
    e->chan[999]->manual = 1u << P_PAN; /* after record: record clears manual flags */

    uint16_t sel[] = {999, 1};
    engine_set_selection(e, sel, 2);
    e->version = 42;
}

int main(void)
{
    build(&a);

    int len = engine_serialize(&a, 0, 0);
    CHECK(len > 0, "size query returned %d", len);
    uint8_t *buf = malloc(len);
    CHECK(engine_serialize(&a, buf, len) == len, "serialize length");
    CHECK(engine_serialize(&a, buf, len - 1) == -1, "short buffer accepted");
    engine_serialize(&a, buf, len);

    engine_init(&b);
    CHECK(engine_deserialize(&b, buf, len) == 0, "deserialize failed");

    CHECK(b.version == 42, "version %u", b.version);
    CHECK(b.current_cue == CUE_MAKE(2, 5, 1), "current %u", b.current_cue);
    CHECK(b.types[3].defined && b.types[3].chan_count == 19, "type 3");
    CHECK(b.types[3].offset[P_DIM] == 8 && b.types[3].offset[P_TILT] == 2, "type offsets");
    CHECK(b.types[3].n_defaults == 2 && b.types[3].defaults[0].offset == 7 &&
              b.types[3].defaults[0].value == 255,
          "defaults");
    CHECK(!b.types[1].defined, "type 1 should be undefined");
    CHECK(b.chan[1] && b.chan[1]->address == 1 && b.chan[1]->val[P_DIM] == 10, "chan 1");
    CHECK(b.chan[999] && b.chan[999]->address == 400 && b.chan[999]->val[P_PAN] == 17, "chan 999");
    CHECK(b.chan[999]->manual == (1u << P_PAN), "manual mask");
    CHECK(!b.chan[2], "chan 2 should be unpatched");
    CHECK(b.sel_n == 2 && b.sel[0] == 999 && b.sel[1] == 1, "selection");
    CHECK(engine_cue_count(&b) == 2, "cue count");
    cue_t *c1 = engine_find_cue(&b, CUE_MAKE(1, 0, 0));
    CHECK(c1 && c1->time_ms == 2500 && c1->n_vals == 6, "cue 1");
    CHECK(c1 && c1->vals[0].chan == 1 && c1->vals[0].prop == P_DIM && c1->vals[0].value == 200,
          "cue 1 first value");
    cue_t *c2 = engine_find_cue(&b, CUE_MAKE(2, 5, 1));
    CHECK(c2 && c2->time_ms == 0, "cue 2.5.1");

    /* malformed input is rejected and leaves an empty engine */
    for (int cut = 0; cut < len; cut += 7)
        CHECK(engine_deserialize(&b, buf, cut) == -1, "truncated at %d accepted", cut);
    CHECK(b.chan[1] == 0 && engine_cue_count(&b) == 0, "reset after failure");
    buf[0] = 'X';
    CHECK(engine_deserialize(&b, buf, len) == -1, "bad magic accepted");

    /* a format-2 file (before color wheels) still loads */
    FILE *f2 = fopen("data/format2.ptc", "rb");
    CHECK(f2 != 0, "data/format2.ptc missing (run from tests/)");
    if (f2)
    {
        static uint8_t old[4096];
        int n2 = (int)fread(old, 1, sizeof(old), f2);
        fclose(f2);
        CHECK(engine_deserialize(&b, old, n2) == 0, "format 2 rejected");
        CHECK(b.types[1].defined && b.types[1].chan_count == 8 && b.types[1].n_wheel == 0, "format 2 type");
        CHECK(b.chan[2] && b.chan[2]->address == 12 && engine_cue_count(&b) == 2, "format 2 patch and cues");
    }

    engine_reset(&a);
    engine_reset(&b);
    free(buf);
    printf("\n%d checks run, %d failed\n", checks_run, checks_failed);
    printf(checks_failed ? "FAIL\n" : "PASS\n");
    return checks_failed ? 1 : 0;
}

void render_put_pixel(int x, int y, uint32_t color)
{
    (void)x;
    (void)y;
    (void)color;
}
