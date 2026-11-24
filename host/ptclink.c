#define _GNU_SOURCE
#include "ptclink.h"

/* lib/include/errno.h (error numbers only) shadows libc on the shared include path */
#include "/usr/include/errno.h"
#include <stdarg.h>
#include <stddef.h>
#include <fcntl.h>
#include <poll.h>
#include <signal.h>
#include <stdlib.h>
#include <string.h>
#include <sys/wait.h>
#include <termios.h>
#include <time.h>
#include <unistd.h>

static uint8_t state_buf[1 << 20];
static link_host_cb_t app_cb;

uint32_t ptclink_now_ms(void)
{
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (uint32_t)(ts.tv_sec * 1000u + ts.tv_nsec / 1000000u);
}

/* ---- logging (H5) ---- */

static void log_text(ptclink_t *pl, const char *text, uint32_t n)
{
    fwrite(text, 1, n, stdout);
    fflush(stdout);
    if (!pl->log)
        return;
    for (uint32_t i = 0; i < n; i++)
    {
        if (pl->log_at_line_start)
        {
            time_t t = time(0);
            struct tm tm;
            localtime_r(&t, &tm);
            fprintf(pl->log, "%02d:%02d:%02d ", tm.tm_hour, tm.tm_min, tm.tm_sec);
        }
        fputc(text[i], pl->log);
        pl->log_at_line_start = text[i] == '\n';
    }
    fflush(pl->log);
}

static void note(ptclink_t *pl, const char *fmt, ...) __attribute__((format(printf, 2, 3)));
static void note(ptclink_t *pl, const char *fmt, ...)
{
    char buf[512];
    va_list ap;
    va_start(ap, fmt);
    int n = vsnprintf(buf, sizeof(buf) - 1, fmt, ap);
    va_end(ap);
    if (n < 0)
        return;
    if (n > (int)sizeof(buf) - 2)
        n = sizeof(buf) - 2;
    buf[n++] = '\n';
    log_text(pl, "[host] ", 7);
    log_text(pl, buf, n);
}

/* ---- transport ---- */

static uint32_t io_room(void *ctx)
{
    ptclink_t *pl = ctx;
    return pl->fd >= 0 ? 1u << 20 : 0;
}

static void io_send(void *ctx, const uint8_t *b, uint32_t n)
{
    ptclink_t *pl = ctx;
    while (n && pl->fd >= 0)
    {
        ssize_t k = write(pl->fd, b, n);
        if (k > 0)
        {
            b += k;
            n -= (uint32_t)k;
        }
        else if (k < 0 && (errno == EAGAIN || errno == EINTR))
        {
            struct pollfd p = {pl->fd, POLLOUT, 0};
            poll(&p, 1, 100);
        }
        else
        {
            note(pl, "write to %s failed: %s", pl->tty, strerror(errno));
            ptclink_close(pl);
        }
    }
}

static void on_pong(link_host_t *lh, uint32_t up, uint32_t hz, uint32_t version)
{
    ptclink_t *pl = (ptclink_t *)((char *)lh - offsetof(ptclink_t, lh));
    pl->uptime_ms = up;
    pl->dmx_hz = hz;
    if (app_cb.pong)
        app_cb.pong(lh, up, hz, version);
}

static void on_log(link_host_t *lh, const char *text, uint32_t n)
{
    ptclink_t *pl = (ptclink_t *)((char *)lh - offsetof(ptclink_t, lh));
    log_text(pl, text, n);
}

void ptclink_init(ptclink_t *pl, link_host_cb_t cb, void *user, const char *log_path)
{
    memset(pl, 0, sizeof(*pl));
    pl->fd = -1;
    pl->boot_fd = -1;
    pl->log_at_line_start = 1;
    app_cb = cb;
    cb.pong = on_pong;
    cb.log = on_log;
    linkhost_init(&pl->lh, (link_io_t){io_room, io_send, pl}, cb, user, state_buf, sizeof(state_buf));
    if (log_path)
    {
        pl->log = fopen(log_path, "a");
        if (pl->log)
            fprintf(pl->log, "\n==== host started ====\n");
    }
    snprintf(pl->detail, sizeof(pl->detail), "no Pi (F12 boots)");
}

/* `pi --list` (overridable with PTC_LIST_CMD): first "Available ... device: X". */
static int find_tty(ptclink_t *pl, char *out, size_t n)
{
    const char *cmd = getenv("PTC_LIST_CMD");
    if (!cmd)
        cmd = "pi --list";
    char full[512];
    snprintf(full, sizeof(full), "%s </dev/null 2>&1", cmd);
    FILE *p = popen(full, "r");
    if (!p)
        return -1;
    char line[512];
    int found = -1;
    while (fgets(line, sizeof(line), p))
    {
        char *d = strstr(line, "device: ");
        if (found < 0 && d)
        {
            d += 8;
            d[strcspn(d, " \r\n")] = 0;
            snprintf(out, n, "%s", d);
            found = 0;
        }
    }
    pclose(p);
    (void)pl;
    return found;
}

static int open_tty(ptclink_t *pl, const char *path_in)
{
    char path[sizeof(pl->tty)]; /* path_in may be pl->tty itself */
    snprintf(path, sizeof(path), "%s", path_in);
    int fd = open(path, O_RDWR | O_NOCTTY | O_NONBLOCK);
    if (fd < 0)
    {
        snprintf(pl->detail, sizeof(pl->detail), "%s: %s", path, strerror(errno));
        return -1;
    }
    struct termios t;
    if (tcgetattr(fd, &t) < 0)
    {
        close(fd);
        return -1;
    }
    cfmakeraw(&t);
    cfsetispeed(&t, B1152000);
    cfsetospeed(&t, B1152000);
    t.c_cflag |= CLOCAL | CREAD;
    t.c_cflag &= ~(CRTSCTS | CSTOPB);
    t.c_cc[VMIN] = 0;
    t.c_cc[VTIME] = 0;
    if (tcsetattr(fd, TCSANOW, &t) < 0)
    {
        snprintf(pl->detail, sizeof(pl->detail), "%s: cannot set %d baud", path, PTCLINK_BAUD);
        close(fd);
        return -1;
    }
    tcflush(fd, TCIOFLUSH); /* C1: drop what the bootloader left behind */
    pl->fd = fd;
    snprintf(pl->tty, sizeof(pl->tty), "%s", path);
    pl->state = PL_SILENT;
    pl->opened_ms = ptclink_now_ms();
    pl->last_ping_ms = 0;
    pl->lh.last_rx_ms = 0;
    memset(&pl->lh.rx, 0, sizeof(pl->lh.rx));
    snprintf(pl->detail, sizeof(pl->detail), "%s: waiting for the Pi", path);
    note(pl, "opened %s", path);
    return 0;
}

int ptclink_connect(ptclink_t *pl)
{
    char tty[128];
    if (pl->fd >= 0)
        return 0;
    if (find_tty(pl, tty, sizeof(tty)) < 0)
    {
        snprintf(pl->detail, sizeof(pl->detail), "no CP210x adapter found (F12 boots)");
        return -1;
    }
    return open_tty(pl, tty);
}

void ptclink_close(ptclink_t *pl)
{
    if (pl->fd >= 0)
    {
        close(pl->fd);
        pl->fd = -1;
        note(pl, "closed %s", pl->tty);
    }
    if (pl->state != PL_BOOTING)
        pl->state = PL_CLOSED;
}

int ptclink_boot(ptclink_t *pl, const char *repo_dir)
{
    if (pl->boot_pid > 0)
        return -1;
    char cmd[1024];
    const char *env = getenv("PTC_BOOT_CMD");
    if (env)
        snprintf(cmd, sizeof(cmd), "%s", env);
    else
        snprintf(cmd, sizeof(cmd), "pi --reboot '%s/main.bin'", repo_dir);

    ptclink_close(pl);
    int fds[2];
    if (pipe(fds) < 0)
        return -1;
    pid_t pid = fork();
    if (pid < 0)
    {
        close(fds[0]);
        close(fds[1]);
        return -1;
    }
    if (pid == 0)
    {
        int devnull = open("/dev/null", O_RDONLY);
        dup2(devnull, 0); /* F2: with no stdin, `pi` exits after loading */
        dup2(fds[1], 1);
        dup2(fds[1], 2);
        close(fds[0]);
        close(fds[1]);
        execl("/bin/sh", "sh", "-c", cmd, (char *)0);
        _exit(127);
    }
    close(fds[1]);
    fcntl(fds[0], F_SETFL, O_NONBLOCK);
    pl->boot_pid = pid;
    pl->boot_fd = fds[0];
    pl->boot_len = 0;
    pl->state = PL_BOOTING;
    snprintf(pl->detail, sizeof(pl->detail), "booting: %s", cmd);
    note(pl, "boot: %s", cmd);
    return 0;
}

/* One line of boot output: echo it, and learn the tty from it. */
static void boot_line(ptclink_t *pl, char *line)
{
    log_text(pl, "[boot] ", 7);
    log_text(pl, line, strlen(line));
    log_text(pl, "\n", 1);
    char *d = strstr(line, "/dev/");
    if (d && (strstr(line, "using") || strstr(line, "device:")))
    {
        d[strcspn(d, " \r\n")] = 0;
        snprintf(pl->tty, sizeof(pl->tty), "%s", d);
    }
}

static void poll_boot(ptclink_t *pl)
{
    char buf[256];
    ssize_t k;
    while ((k = read(pl->boot_fd, buf, sizeof(buf))) > 0)
        for (ssize_t i = 0; i < k; i++)
        {
            if (buf[i] == '\n' || buf[i] == '\r' || pl->boot_len + 1 >= sizeof(pl->boot_line))
            {
                pl->boot_line[pl->boot_len] = 0;
                if (pl->boot_len)
                    boot_line(pl, pl->boot_line);
                pl->boot_len = 0;
            }
            else
                pl->boot_line[pl->boot_len++] = buf[i];
        }
    int status;
    if (waitpid(pl->boot_pid, &status, WNOHANG) != pl->boot_pid)
        return;
    close(pl->boot_fd);
    pl->boot_fd = -1;
    pl->boot_pid = 0;
    pl->state = PL_CLOSED;
    int ok = WIFEXITED(status) && WEXITSTATUS(status) == 0;
    note(pl, "boot command %s", ok ? "finished" : "failed");
    if (!ok)
    {
        snprintf(pl->detail, sizeof(pl->detail), "boot failed (see the terminal)");
        return;
    }
    if (!pl->tty[0] || open_tty(pl, pl->tty) < 0)
        ptclink_connect(pl);
}

void ptclink_poll(ptclink_t *pl, uint32_t now)
{
    if (pl->state == PL_BOOTING)
    {
        poll_boot(pl);
        return;
    }
    if (pl->fd < 0)
    {
        /* the adapter may come back (unplugged, Pi power-cycled) */
        if (pl->tty[0] && now - pl->last_retry_ms > 2000)
        {
            pl->last_retry_ms = now;
            if (access(pl->tty, F_OK) == 0)
                open_tty(pl, pl->tty);
        }
        return;
    }

    uint8_t buf[4096];
    ssize_t k;
    while ((k = read(pl->fd, buf, sizeof(buf))) > 0)
        linkhost_rx(&pl->lh, buf, (uint32_t)k, now);
    if (k < 0 && errno != EAGAIN && errno != EINTR)
    {
        note(pl, "read from %s failed: %s", pl->tty, strerror(errno));
        ptclink_close(pl);
        snprintf(pl->detail, sizeof(pl->detail), "%s disconnected", pl->tty);
        return;
    }

    if (now - pl->last_ping_ms >= PTCLINK_PING_MS)
    {
        pl->last_ping_ms = now;
        linkhost_ping(&pl->lh);
    }

    int answering = pl->lh.last_rx_ms && now - pl->lh.last_rx_ms < PTCLINK_TIMEOUT_MS;
    if (answering && pl->state != PL_UP)
    {
        pl->state = PL_UP;
        snprintf(pl->detail, sizeof(pl->detail), "%s", pl->tty);
        note(pl, "Pi answering on %s", pl->tty);
    }
    else if (!answering && pl->state == PL_UP)
    {
        pl->state = PL_SILENT;
        snprintf(pl->detail, sizeof(pl->detail), "%s: Pi stopped answering (F12 boots)", pl->tty);
        note(pl, "Pi stopped answering");
    }
    else if (!answering && pl->state == PL_SILENT && now - pl->opened_ms > PTCLINK_TIMEOUT_MS)
        snprintf(pl->detail, sizeof(pl->detail), "%s: no PTC firmware answering (F12 boots)", pl->tty);
}
