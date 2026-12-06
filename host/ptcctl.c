/*
 * ptcctl: drive the Pi from the shell over the host link, without the GUI.
 *
 *   host/ptcctl.host.elf [--boot] [--yes] ARG...
 *
 *   --boot      run the boot command first (PTC_BOOT_CMD, default `pi --reboot <repo>/main.bin`)
 *   --yes       answer confirmations with Enter (re-send confirmed)
 *   --file F    run F's lines first (one command line each, '#' comments)
 *   ARG         a command line in key bytes (e.g. 'c1t5a50'), or:
 *               ~MS          keep the link running for MS ms
 *               ?dmx A N     print DMX slots A..A+N-1 from the last LIVE frame
 *               ?show        print the mirrored show (cues, patch)
 *               >  <  !      Next / Prev / clear selection (immediate)
 * Pi log lines are printed as they arrive (and appended to pi.log).
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include <libgen.h>

#include "ptclink.h"
#include "showdir.h"
#include "engine.h"
#include "wire.h"

static ptclink_t pl;
static show_engine_t mirror;
static uint8_t live_dmx[DMX_UNIVERSE];
static int have_state, have_result, result_seq = -1;
static cmd_status_t result_status;
static char result_msg[CMD_MSG_LEN];

static void on_result(link_host_t *lh, uint8_t seq, cmd_status_t st, uint32_t version, const char *msg)
{
    (void)lh, (void)version;
    if (seq != (uint8_t)result_seq)
        return;
    have_result = 1;
    result_status = st;
    snprintf(result_msg, sizeof(result_msg), "%s", msg);
}

static void on_state(link_host_t *lh, uint32_t version, const uint8_t *buf, uint32_t len)
{
    (void)lh, (void)version;
    mirror.now_ms = ptclink_now_ms();
    if (engine_deserialize(&mirror, buf, len) == 0)
        have_state = 1;
}

static void on_live(link_host_t *lh, uint32_t version, uint32_t cue, const uint8_t *dmx, uint32_t n)
{
    (void)lh, (void)version, (void)cue;
    memcpy(live_dmx, dmx, n > DMX_UNIVERSE ? DMX_UNIVERSE : n);
}

static void pump(uint32_t ms)
{
    uint32_t end = ptclink_now_ms() + ms;
    do
    {
        ptclink_poll(&pl, ptclink_now_ms());
        usleep(2000);
    } while ((int32_t)(end - ptclink_now_ms()) > 0);
}

static int wait_for(int *flag, uint32_t ms)
{
    uint32_t end = ptclink_now_ms() + ms;
    while (!*flag && (int32_t)(end - ptclink_now_ms()) > 0)
    {
        ptclink_poll(&pl, ptclink_now_ms());
        usleep(1000);
    }
    return *flag;
}

static int run_cmd(const char *line, uint8_t flags, int yes)
{
    have_result = 0;
    uint32_t t0 = ptclink_now_ms();
    char err[CMD_MSG_LEN];
    result_seq = linkhost_line(&pl.lh, line, flags, err, sizeof(err)); /* Load Effect sends the file */
    if (result_seq == -2)
    {
        printf("%-24s -> error: %s\n", line, err);
        return -1;
    }
    if (result_seq < 0 || !wait_for(&have_result, 2000))
    {
        printf("%-24s -> no reply\n", line);
        return -1;
    }
    printf("%-24s -> %s%s%s  (%u ms)\n", line, cmd_status_name(result_status), result_msg[0] ? ": " : "",
           result_msg, ptclink_now_ms() - t0);
    if (result_status == CR_CONFIRM && yes)
        return run_cmd(line, flags | LINK_CMD_CONFIRMED, 0);
    return result_status == CR_OK || result_status == CR_WARN ? 0 : -1;
}

static void print_show(void)
{
    char cue[16];
    printf("show: version %u, current cue ", mirror.version);
    cue_format(mirror.current_cue, cue);
    printf("%s, %u cues, patched:", mirror.current_cue ? cue : "-", engine_cue_count(&mirror));
    for (uint32_t c = 1; c <= MAX_CHAN; c++)
        if (mirror.chan[c])
            printf(" %u@%u", c, mirror.chan[c]->address);
    printf("\n");
}

static void repo_dir(char *out, size_t n)
{
    char exe[512];
    ssize_t k = readlink("/proc/self/exe", exe, sizeof(exe) - 1);
    exe[k > 0 ? k : 0] = 0;
    snprintf(out, n, "%s/..", dirname(exe)); /* host/ptcctl.host.elf -> repo */
}

int main(int argc, char **argv)
{
    int boot = 0, yes = 0, i = 1, rc = 0;
    const char *file = 0;
    for (; i < argc && argv[i][0] == '-' && argv[i][1] == '-'; i++)
    {
        if (!strcmp(argv[i], "--boot"))
            boot = 1;
        else if (!strcmp(argv[i], "--yes"))
            yes = 1;
        else if (!strcmp(argv[i], "--file") && i + 1 < argc)
            file = argv[++i];
        else
        {
            fprintf(stderr, "unknown option %s\n", argv[i]);
            return 2;
        }
    }

    engine_init(&mirror);
    ptclink_init(&pl, (link_host_cb_t){on_result, on_state, on_live, 0, 0}, 0, "pi.log");
    char repo[600];
    repo_dir(repo, sizeof(repo));
    showdir_init(repo);
    showdir_install(); /* Load Effect reads <repo>/fx/ */
    if (boot)
    {
        ptclink_boot(&pl, repo);
        while (pl.state == PL_BOOTING)
            pump(50);
    }
    else
        ptclink_connect(&pl);
    if (pl.fd < 0)
    {
        printf("no tty: %s\n", pl.detail);
        return 1;
    }

    linkhost_state_req(&pl.lh);
    if (!wait_for(&have_state, 8000))
    {
        printf("no state from the Pi: %s\n", pl.detail);
        return 1;
    }
    printf("connected: %s, uptime %u ms, DMX %u Hz\n", pl.tty, pl.uptime_ms, pl.dmx_hz);
    print_show();

    if (file)
    {
        FILE *f = fopen(file, "r");
        if (!f)
        {
            printf("cannot open %s\n", file);
            return 1;
        }
        char line[CMD_MAX_LINE + 64];
        while (fgets(line, sizeof(line), f))
        {
            char *hash = strstr(line, "  #"); /* trailing comment */
            if (hash)
                *hash = 0;
            size_t n = strlen(line);
            while (n && (line[n - 1] == '\n' || line[n - 1] == '\r' || line[n - 1] == ' '))
                line[--n] = 0;
            if (n && line[0] != '#' && run_cmd(line, 0, yes) < 0)
            {
                rc = 1;
                printf("stopped at the first failing line\n");
                break;
            }
        }
        fclose(f);
    }

    for (; i < argc; i++)
    {
        const char *a = argv[i];
        if (a[0] == '~')
            pump((uint32_t)atoi(a + 1));
        else if (!strncmp(a, "?dmx", 4))
        {
            int from = 1, count = 16;
            sscanf(a + 4, "%d %d", &from, &count);
            printf("dmx %d:", from);
            for (int s = from; s < from + count && s <= DMX_UNIVERSE; s++)
                printf(" %u", live_dmx[s - 1]);
            printf("\n");
        }
        else if (!strcmp(a, "?show"))
            print_show();
        else if (!strcmp(a, ">") || !strcmp(a, "<") || !strcmp(a, "!"))
            rc |= run_cmd(a, LINK_CMD_IMMEDIATE, 0);
        else
            rc |= run_cmd(a, 0, yes);
    }
    pump(300);
    printf("link: %u bad frames, %u bytes skipped\n", pl.lh.rx.bad, pl.lh.rx.skipped);
    engine_reset(&mirror);
    return rc ? 1 : 0;
}

void render_put_pixel(int x, int y, uint32_t c)
{
    (void)x, (void)y, (void)c;
}
