/* SPDX-License-Identifier: GPL-3.0-or-later
 * Adapted from tom-ps5-usbnet (https://github.com/wujiezero/tom-ps5-usbnet, GPL-3.0-or-later),
 * src/forward_lwip.c, by way of PS5Upload's payload/usbnet/fwd_lwip.c; the outgoing connection is
 * Playden's. One thread reads a connection while another writes or shuts it down:
 * LWIP_NETCONN_FULLDUPLEX with LWIP_NETCONN_SEM_PER_THREAD makes that safe. */
#include "lwip_io.h"

#include "lwip/sockets.h"
#include "lwip/sys.h"

#include <errno.h>
#include <string.h>

int lwip_io_connect(uint32_t address, uint16_t port, int timeout_ms, int tick_ms, int *refused)
{
    struct sockaddr_in to;
    struct timeval tick = {tick_ms / 1000, (tick_ms % 1000) * 1000};
    struct pollfd wait;
    int fd = lwip_socket(AF_INET, SOCK_STREAM, 0), on = 1, error = 0;
    int idle = 30, interval = 10, count = 3;
    socklen_t length = sizeof error;
    u32_t nonblocking = 1, blocking = 0;

    *refused = 0;
    if (fd < 0) return -1;
    memset(&to, 0, sizeof to);
    to.sin_len = sizeof to;
    to.sin_family = AF_INET;
    to.sin_port = lwip_htons(port);
    to.sin_addr.s_addr = address;
    lwip_ioctl(fd, (long)FIONBIO, &nonblocking);
    if (lwip_connect(fd, (struct sockaddr *)&to, sizeof to) != 0 && errno != EINPROGRESS) goto failed;
    wait.fd = fd;
    wait.events = POLLOUT;
    wait.revents = 0;
    if (lwip_poll(&wait, 1, timeout_ms) <= 0) goto failed;
    if (lwip_getsockopt(fd, SOL_SOCKET, SO_ERROR, &error, &length) != 0 || error != 0) {
        *refused = error == ECONNREFUSED || error == ECONNRESET;
        goto failed;
    }
    lwip_ioctl(fd, (long)FIONBIO, &blocking);
    lwip_setsockopt(fd, SOL_SOCKET, SO_RCVTIMEO, &tick, sizeof tick);
    lwip_setsockopt(fd, SOL_SOCKET, SO_SNDTIMEO, &tick, sizeof tick);
    lwip_setsockopt(fd, IPPROTO_TCP, TCP_NODELAY, &on, sizeof on);
    lwip_setsockopt(fd, SOL_SOCKET, SO_KEEPALIVE, &on, sizeof on);
    lwip_setsockopt(fd, IPPROTO_TCP, TCP_KEEPIDLE, &idle, sizeof idle);
    lwip_setsockopt(fd, IPPROTO_TCP, TCP_KEEPINTVL, &interval, sizeof interval);
    lwip_setsockopt(fd, IPPROTO_TCP, TCP_KEEPCNT, &count, sizeof count);
    return fd;
failed:
    lwip_close(fd);
    return -1;
}

/* Out of memory for a moment is a wait, not the end of the connection. */
static long moved(ssize_t n)
{
    int code = errno;

    if (n >= 0) return (long)n;
    if (code == ENOMEM || code == ENOBUFS) sys_msleep(10);
    else if (code != EWOULDBLOCK && code != EAGAIN && code != EINTR) return -1;
    return LWIP_IO_TIMEOUT;
}

long lwip_io_read(int fd, void *data, size_t length)
{
    return moved(lwip_read(fd, data, length));
}

long lwip_io_write(int fd, const void *data, size_t length)
{
    long n = moved(lwip_write(fd, data, length));

    return n == 0 ? LWIP_IO_TIMEOUT : n;
}

void lwip_io_shutdown(int fd)
{
    lwip_shutdown(fd, SHUT_WR);
}

void lwip_io_close(int fd, int reset)
{
    if (reset) {
        struct linger now = {1, 0};

        lwip_setsockopt(fd, SOL_SOCKET, SO_LINGER, &now, sizeof now);
    }
    lwip_close(fd);
}
