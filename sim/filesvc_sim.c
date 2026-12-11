/*
 * The file service's port in the simulator: a pseudo-terminal in place of
 * UART0 (docs/FILE-SERVICE.md §6). With AETHER_SIM_FILESVC=<path> set, the
 * simulator opens one and links <path> to its terminal end, which any client
 * opens as it would the board's serial port:
 *
 *   AETHER_SIM_FILESVC=/tmp/aether-tty ./sim/build/aether_sim
 *   python3 tools/filesvc/filesvc.py --port /tmp/aether-tty ls
 *
 * The console's logs stay on stdout; only frames cross the terminal.
 */
#include "filesvc_port.h"

#include <errno.h>
#include <fcntl.h>
#include <poll.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <termios.h>
#include <unistd.h>

static int s_master = -1;

static int pty_read(uint8_t *buf, size_t cap, int timeout_ms)
{
    struct pollfd p = {.fd = s_master, .events = POLLIN};
    if (poll(&p, 1, timeout_ms) <= 0) {
        return 0;
    }
    const ssize_t n = read(s_master, buf, cap);
    if (n <= 0) {
        /* No client holds the terminal open: wait rather than spin. */
        usleep((useconds_t)timeout_ms * 1000);
        return 0;
    }
    return (int)n;
}

static void pty_write(const uint8_t *buf, size_t n)
{
    while (n > 0) {
        const ssize_t w = write(s_master, buf, n);
        if (w < 0 && errno == EINTR) {
            continue;
        }
        if (w <= 0) {
            return;
        }
        buf += w;
        n -= (size_t)w;
    }
}

/* A terminal has no line rate to change: accepted, so the clients' speed
 * negotiation runs here too. */
static bool pty_baud(uint32_t baud)
{
    (void)baud;
    return true;
}

static const filesvc_port_t PTY_PORT = {.read = pty_read, .write = pty_write, .set_baud = pty_baud};

const filesvc_port_t *filesvc_port(void)
{
    const char *link = getenv("AETHER_SIM_FILESVC");
    if (!link || !*link) {
        return NULL;
    }
    if (s_master >= 0) {
        return &PTY_PORT;
    }
    s_master = posix_openpt(O_RDWR | O_NOCTTY);
    if (s_master < 0 || grantpt(s_master) != 0 || unlockpt(s_master) != 0) {
        printf("E filesvc: no pseudo-terminal: %s\n", strerror(errno));
        return NULL;
    }
    const char *name = ptsname(s_master);
    /* Raw both ways: a frame's bytes must not be translated or echoed. The
     * terminal end stays open here so the setting holds between clients. */
    const int slave = open(name, O_RDWR | O_NOCTTY);
    struct termios t;
    if (slave < 0 || tcgetattr(slave, &t) != 0) {
        printf("E filesvc: %s: %s\n", name, strerror(errno));
        return NULL;
    }
    cfmakeraw(&t);
    tcsetattr(slave, TCSANOW, &t);
    unlink(link);
    if (symlink(name, link) != 0) {
        printf("E filesvc: %s: %s\n", link, strerror(errno));
        return NULL;
    }
    printf("I filesvc: %s -> %s\n", link, name);
    return &PTY_PORT;
}
