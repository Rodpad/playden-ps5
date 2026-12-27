/* SPDX-License-Identifier: GPL-3.0-or-later
 * The host's sockets in place of the adapter's lwIP (tools/usb-ethernet/lwip_io.c), for
 * usb_ethernet_proxy_test: the proxy itself is the daemon's. */
#include "lwip_io.h"
#include "usbn_log.h"

#include <arpa/inet.h>
#include <netinet/in.h>
#include <sys/socket.h>
#include <sys/time.h>

#include <errno.h>
#include <fcntl.h>
#include <poll.h>
#include <string.h>
#include <unistd.h>

/* The adapter's network fails once this many bytes came in; negative: never. */
long long host_adapter_fail_after = -1;
long long host_adapter_bytes;
int host_adapter_connects;

void say(const char *fmt, ...)
{
    (void)fmt;
}

int lwip_io_connect(uint32_t address, uint16_t port, int timeout_ms, int tick_ms, int *refused)
{
    struct sockaddr_in to;
    struct timeval tick = {tick_ms / 1000, (tick_ms % 1000) * 1000};
    struct pollfd wait;
    int fd = socket(AF_INET, SOCK_STREAM, 0), error = 0;
    socklen_t length = sizeof error;

    *refused = 0;
    if (fd < 0) return -1;
    __atomic_add_fetch(&host_adapter_connects, 1, __ATOMIC_RELAXED);
    memset(&to, 0, sizeof to);
    to.sin_family = AF_INET;
    to.sin_port = htons(port);
    to.sin_addr.s_addr = address;
    fcntl(fd, F_SETFL, fcntl(fd, F_GETFL) | O_NONBLOCK);
    if (connect(fd, (struct sockaddr *)&to, sizeof to) != 0 && errno != EINPROGRESS) goto failed;
    wait.fd = fd;
    wait.events = POLLOUT;
    wait.revents = 0;
    if (poll(&wait, 1, timeout_ms) <= 0) goto failed;
    if (getsockopt(fd, SOL_SOCKET, SO_ERROR, &error, &length) != 0 || error != 0) {
        *refused = error == ECONNREFUSED;
        goto failed;
    }
    fcntl(fd, F_SETFL, fcntl(fd, F_GETFL) & ~O_NONBLOCK);
    setsockopt(fd, SOL_SOCKET, SO_RCVTIMEO, &tick, sizeof tick);
    setsockopt(fd, SOL_SOCKET, SO_SNDTIMEO, &tick, sizeof tick);
    return fd;
failed:
    close(fd);
    return -1;
}

static long moved(ssize_t n)
{
    if (n >= 0) return (long)n;
    return errno == EWOULDBLOCK || errno == EAGAIN || errno == EINTR ? LWIP_IO_TIMEOUT : -1;
}

long lwip_io_read(int fd, void *data, size_t length)
{
    long long limit = __atomic_load_n(&host_adapter_fail_after, __ATOMIC_RELAXED);
    long n;

    if (limit >= 0) {
        long long left = limit - __atomic_load_n(&host_adapter_bytes, __ATOMIC_RELAXED);

        if (left <= 0) return -1;
        if ((long long)length > left) length = (size_t)left;
    }
    n = moved(recv(fd, data, length, 0));
    if (n > 0) __atomic_add_fetch(&host_adapter_bytes, n, __ATOMIC_RELAXED);
    return n;
}

long lwip_io_write(int fd, const void *data, size_t length)
{
    long n = moved(send(fd, data, length, 0));

    return n == 0 ? LWIP_IO_TIMEOUT : n;
}

void lwip_io_shutdown(int fd)
{
    shutdown(fd, SHUT_WR);
}

void lwip_io_close(int fd, int reset)
{
    if (reset) {
        struct linger now = {1, 0};

        setsockopt(fd, SOL_SOCKET, SO_LINGER, &now, sizeof now);
    }
    close(fd);
}
