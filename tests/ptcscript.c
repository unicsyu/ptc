/*
 * ptcscript: runs .ptc test scripts against a host-side engine (DESIGN_QA X1/F31).
 *
 *   ./ptcscript.host.elf scripts/grammar.ptc scripts/cues.ptc ...
 *
 * Script lines (keys are raw token bytes, exactly as typed; spaces matter):
 *   # comment
 *   > keys            execute (CMD_EXEC)
 *   >! keys           execute, already confirmed (CMD_EXEC | CMD_CONFIRMED)
 *   p keys            preview only (no execution)
 *   = status          last status: ok warn confirm error syntax incomplete empty
 *   =~ text           last message contains text
 *   ? fixed keys      last result's clamped rewrite equals keys
 *   ? display keys | words   cmd_display(keys) equals words
 *   ? dmx N V         DMX slot N == V
 *   ? chan C PROP V   channel property value (at red green blue white pan tilt focus), 0-255
 *   ? unpatched C
 *   ? manual C PROP 0|1
 *   ? cue N exists|missing
 *   ? cuetime N MS
 *   ? cues N          number of cues
 *   ? current N       current cue (0 = none)
 *   ? sel C...        exact selection, in order (empty = none)
 *   ? roundtrip       serialize -> deserialize -> serialize gives identical bytes
 *   ? version> N      engine version is above N
 *   ? modified 0|1    the current cue is modified (manual values or effects)
 *   ? fx N            number of running effects (including ones fading out)
 *   ? fxmsg text      the last effect error contains text
 * Save / Load use in-memory slots, cleared per file. Load Effect reads
 * <script's directory>/fx/NN-*.lua.
 *   ~ MS              advance the clock by MS and tick
 *   reset             fresh engine
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <dirent.h>

#include "engine.h"
#include "cmd.h"
#include "wire.h"

static show_engine_t eng;
static char fx_dir[1024] = "scripts/fx"; /* <script dir>/fx, set per file */

/* Load Effect (cmd_io.fx_read): the first <dir>/NN-*.lua for slot NN */
static int fx_read_dir(const char *dir, uint32_t slot, char *file, uint32_t filesz, uint8_t **buf, uint32_t *len)
{
    char prefix[8];
    snprintf(prefix, sizeof(prefix), "%02u-", slot);
    DIR *d = opendir(dir);
    if (!d)
        return -1;
    struct dirent *de;
    char path[1400] = "";
    while ((de = readdir(d)))
    {
        size_t n = strlen(de->d_name);
        if (!strncmp(de->d_name, prefix, 3) && n > 7 && !strcmp(de->d_name + n - 4, ".lua") && n < filesz)
        {
            snprintf(path, sizeof(path), "%s/%s", dir, de->d_name);
            snprintf(file, filesz, "%s", de->d_name);
            break;
        }
    }
    closedir(d);
    if (!path[0])
        return -1;
    FILE *f = fopen(path, "rb");
    if (!f)
        return -1;
    fseek(f, 0, SEEK_END);
    long n = ftell(f);
    fseek(f, 0, SEEK_SET);
    if (n < 0 || n > 65536)
    {
        fclose(f);
        return -1;
    }
    *buf = malloc(n ? n : 1);
    *len = (uint32_t)n;
    int ok = fread(*buf, 1, n, f) == (size_t)n;
    fclose(f);
    if (!ok)
    {
        free(*buf);
        return -1;
    }
    return 0;
}

static int script_fx_read(uint32_t slot, char *file, uint32_t filesz, uint8_t **buf, uint32_t *len)
{
    return fx_read_dir(fx_dir, slot, file, filesz, buf, len);
}

/* In-memory show slots for Save / Load (cmd_io). */
#define SLOTS 100
static uint8_t *slot_buf[SLOTS];
static uint32_t slot_len[SLOTS];

static int mem_exists(uint32_t slot) { return slot < SLOTS && slot_buf[slot]; }

static int mem_save(uint32_t slot, const uint8_t *buf, uint32_t len)
{
    if (slot >= SLOTS)
        return -1;
    free(slot_buf[slot]);
    slot_buf[slot] = malloc(len);
    memcpy(slot_buf[slot], buf, len);
    slot_len[slot] = len;
    return 0;
}

static int mem_load(uint32_t slot, uint8_t **buf, uint32_t *len)
{
    if (!mem_exists(slot))
        return -1;
    *buf = malloc(slot_len[slot]);
    memcpy(*buf, slot_buf[slot], slot_len[slot]);
    *len = slot_len[slot];
    return 0;
}

static void slots_clear(void)
{
    for (int i = 0; i < SLOTS; i++)
    {
        free(slot_buf[i]);
        slot_buf[i] = 0;
    }
}
static cmd_result_t last;
static uint32_t clock_ms = 1000;
static int failures, checks;
static const char *cur_file;
static int cur_line;

#define FAIL(...)                                          \
    do                                                     \
    {                                                      \
        failures++;                                        \
        printf("  [FAIL] %s:%d: ", cur_file, cur_line);   \
        printf(__VA_ARGS__);                               \
        printf("\n");                                      \
    } while (0)

static int status_from(const char *s)
{
    for (int i = CR_OK; i <= CR_EMPTY; i++)
        if (!strcmp(cmd_status_name((cmd_status_t)i), s))
            return i;
    return -1;
}

static int prop_from(const char *s)
{
    static const char *names[PROP_COUNT] = {"at", "red", "green", "blue", "white", "pan", "tilt", "focus"};
    for (int i = 0; i < PROP_COUNT; i++)
        if (!strcmp(names[i], s))
            return i;
    return -1;
}

static uint32_t parse_cue(const char *s)
{
    unsigned x = 0, y = 0, z = 0;
    sscanf(s, "%u.%u.%u", &x, &y, &z);
    return CUE_MAKE(x, y, z);
}

static void run_eval(const char *keys, uint32_t flags)
{
    cmd_eval(&eng, keys, flags, &last);
}

static void check(char *arg)
{
    char what[32];
    int n = 0;
    checks++;
    if (sscanf(arg, "%31s %n", what, &n) < 1)
    {
        FAIL("bad check");
        return;
    }
    char *rest = arg + n;

    if (!strcmp(what, "fixed"))
    {
        if (strcmp(last.fixed, rest))
            FAIL("fixed: got '%s', want '%s'", last.fixed, rest);
    }
    else if (!strcmp(what, "display"))
    {
        char *bar = strstr(rest, " | ");
        if (!bar)
        {
            FAIL("display needs 'keys | words'");
            return;
        }
        *bar = 0;
        char out[512];
        cmd_display(rest, out, sizeof(out));
        size_t L = strlen(out);
        while (L && out[L - 1] == ' ')
            out[--L] = 0;
        if (strcmp(out, bar + 3))
            FAIL("display '%s': got '%s', want '%s'", rest, out, bar + 3);
    }
    else if (!strcmp(what, "dmx"))
    {
        unsigned slot, v;
        sscanf(rest, "%u %u", &slot, &v);
        if (slot > DMX_UNIVERSE || eng.dmx[slot] != v)
            FAIL("dmx %u: got %u, want %u", slot, slot <= DMX_UNIVERSE ? eng.dmx[slot] : 0, v);
    }
    else if (!strcmp(what, "chan") || !strcmp(what, "manual"))
    {
        unsigned c, v;
        char pn[16];
        sscanf(rest, "%u %15s %u", &c, pn, &v);
        int p = prop_from(pn);
        device_t *d = c <= MAX_CHAN ? eng.chan[c] : 0;
        if (p < 0 || !d)
        {
            FAIL("%s %u %s: no such channel/prop", what, c, pn);
            return;
        }
        unsigned got = !strcmp(what, "chan") ? d->val[p] : (d->manual >> p) & 1u;
        if (got != v)
            FAIL("%s %u %s: got %u, want %u", what, c, pn, got, v);
    }
    else if (!strcmp(what, "unpatched"))
    {
        unsigned c = atoi(rest);
        if (c <= MAX_CHAN && eng.chan[c])
            FAIL("chan %u is patched", c);
    }
    else if (!strcmp(what, "cue"))
    {
        char cs[32], st[16];
        sscanf(rest, "%31s %15s", cs, st);
        int exists = engine_find_cue(&eng, parse_cue(cs)) != 0;
        if (exists != !strcmp(st, "exists"))
            FAIL("cue %s: %s", cs, exists ? "exists" : "missing");
    }
    else if (!strcmp(what, "cuetime"))
    {
        char cs[32];
        unsigned ms;
        sscanf(rest, "%31s %u", cs, &ms);
        cue_t *c = engine_find_cue(&eng, parse_cue(cs));
        if (!c || c->time_ms != ms)
            FAIL("cuetime %s: got %u, want %u", cs, c ? c->time_ms : 0, ms);
    }
    else if (!strcmp(what, "cues"))
    {
        unsigned want = atoi(rest), got = engine_cue_count(&eng);
        if (got != want)
            FAIL("cues: got %u, want %u", got, want);
    }
    else if (!strcmp(what, "current"))
    {
        uint32_t want = parse_cue(rest);
        if (eng.current_cue != want)
            FAIL("current: got %u, want %u", eng.current_cue, want);
    }
    else if (!strcmp(what, "sel"))
    {
        uint32_t want[MAX_CHAN], nw = 0;
        char *s = rest;
        int k;
        unsigned v;
        while (nw < MAX_CHAN && sscanf(s, "%u%n", &v, &k) == 1)
        {
            want[nw++] = v;
            s += k;
        }
        int ok = nw == eng.sel_n;
        for (uint32_t i = 0; ok && i < nw; i++)
            ok = eng.sel[i] == want[i];
        if (!ok)
        {
            FAIL("sel mismatch (got %u entries)", eng.sel_n);
            for (uint32_t i = 0; i < eng.sel_n; i++)
                printf(" %u", eng.sel[i]);
            printf("\n");
        }
    }
    else if (!strcmp(what, "modified"))
    {
        int want = atoi(rest);
        if (engine_is_modified(&eng) != want)
            FAIL("modified %d, want %d", engine_is_modified(&eng), want);
    }
    else if (!strcmp(what, "fx"))
    {
        unsigned want = atoi(rest);
        if (eng.n_fxi != want)
            FAIL("%u effects running, want %u", eng.n_fxi, want);
    }
    else if (!strcmp(what, "fxmsg"))
    {
        if (!strstr(eng.fx_msg, rest))
            FAIL("effect message '%s' lacks '%s'", eng.fx_msg, rest);
    }
    else if (!strcmp(what, "version>"))
    {
        unsigned v = atoi(rest);
        if (eng.version <= v)
            FAIL("version %u, want > %u", eng.version, v);
    }
    else if (!strcmp(what, "roundtrip"))
    {
        int len = engine_serialize(&eng, 0, 0);
        uint8_t *a = malloc(len), *b = malloc(len);
        static show_engine_t copy;
        engine_serialize(&eng, a, len);
        engine_init(&copy);
        if (engine_deserialize(&copy, a, len) < 0)
            FAIL("roundtrip: deserialize failed");
        else if (engine_serialize(&copy, b, len) != len || memcmp(a, b, len))
            FAIL("roundtrip: bytes differ");
        if (engine_serialize(&eng, a, len - 1) != -1)
            FAIL("roundtrip: short buffer not rejected");
        if (len > 8 && engine_deserialize(&copy, a, len - 1) != -1)
            FAIL("roundtrip: truncated input not rejected");
        engine_reset(&copy);
        free(a);
        free(b);
    }
    else
        FAIL("unknown check '%s'", what);
}

static void run_file(const char *path)
{
    FILE *f = fopen(path, "r");
    char line[1024];
    if (!f)
    {
        printf("cannot open %s\n", path);
        failures++;
        return;
    }
    cur_file = path;
    cur_line = 0;
    engine_reset(&eng);
    slots_clear();
    clock_ms = 1000;
    engine_tick(&eng, clock_ms);
    memset(&last, 0, sizeof(last));

    while (fgets(line, sizeof(line), f))
    {
        cur_line++;
        size_t L = strlen(line);
        while (L && (line[L - 1] == '\n' || line[L - 1] == '\r'))
            line[--L] = 0;
        if (!L || line[0] == '#')
            continue;

        if (!strncmp(line, ">! ", 3))
        {
            run_eval(line + 3, CMD_EXEC | CMD_CONFIRMED);
            engine_tick(&eng, clock_ms);
        }
        else if (!strncmp(line, "> ", 2))
        {
            run_eval(line + 2, CMD_EXEC);
            engine_tick(&eng, clock_ms);
        }
        else if (!strncmp(line, "p ", 2))
            run_eval(line + 2, 0);
        else if (!strcmp(line, "p"))
            run_eval("", 0);
        else if (!strncmp(line, "=~ ", 3))
        {
            checks++;
            if (!strstr(last.msg, line + 3))
                FAIL("msg '%s' lacks '%s'", last.msg, line + 3);
        }
        else if (!strncmp(line, "= ", 2))
        {
            checks++;
            int want = status_from(line + 2);
            if (want < 0)
                FAIL("unknown status '%s'", line + 2);
            else if ((int)last.status != want)
                FAIL("status: got %s (%s), want %s", cmd_status_name(last.status), last.msg, line + 2);
        }
        else if (!strncmp(line, "? ", 2))
            check(line + 2);
        else if (!strncmp(line, "~ ", 2))
        {
            clock_ms += atoi(line + 2);
            engine_tick(&eng, clock_ms);
        }
        else if (!strcmp(line, "reset"))
        {
            engine_reset(&eng);
            engine_tick(&eng, clock_ms);
        }
        else
            FAIL("unknown line '%s'", line);
    }
    fclose(f);
}

int main(int argc, char **argv)
{
    engine_init(&eng);
    cmd_io.slot_exists = mem_exists;
    cmd_io.save = mem_save;
    cmd_io.load = mem_load;
    cmd_io.fx_read = script_fx_read;
    for (int i = 1; i < argc; i++)
    {
        const char *slash = strrchr(argv[i], '/');
        if (slash)
            snprintf(fx_dir, sizeof(fx_dir), "%.*s/fx", (int)(slash - argv[i]), argv[i]);
        else
            snprintf(fx_dir, sizeof(fx_dir), "fx");
        int before = failures;
        run_file(argv[i]);
        printf("%s %s\n", failures == before ? "PASS" : "FAIL", argv[i]);
    }
    printf("%d checks, %d failed\n", checks, failures);
    engine_reset(&eng);
    slots_clear();
    return failures ? 1 : 0;
}

void render_put_pixel(int x, int y, uint32_t color)
{
    (void)x;
    (void)y;
    (void)color;
}
