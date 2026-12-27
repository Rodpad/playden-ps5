/* SPDX-License-Identifier: GPL-3.0-or-later
 * Copyright (c) 2026 Playden contributors
 * See proxy.h. One thread accepts. Each connection has a thread that does the handshake, connects
 * through lwIP and then carries requests out, and a second one that carries the download in. Their
 * reads and writes wake every TICK_MS to see whether the connection or the run has ended. The
 * splice is adapted from tom-ps5-usbnet's src/forward.c (https://github.com/wujiezero/tom-ps5-usbnet,
 * GPL-3.0-or-later) by way of PS5Upload's payload/usbnet/fwd.c. */
#include "proxy.h"

#include "lwip_io.h"
#include "usbn_log.h"

#include <arpa/inet.h>
#include <netinet/in.h>
#include <netinet/tcp.h>
#include <sys/socket.h>
#include <sys/time.h>

#include <errno.h>
#include <poll.h>
#include <pthread.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <unistd.h>

#define TICK_MS 500
#define BACKLOG 32
#define LINKS_MAX 48
#define BUFFER_BYTES (128 * 1024)
#define LINK_STACK (256 * 1024)
#define HANDSHAKE_MS 5000
#define CONNECT_MS 8000
#define STOP_WAIT_MS 4000
#define REST_ERRNO 163 /* what the console's sockets give while it goes to rest */

struct link {
    int inner, outer; /* the kernel's (Playden's curl), lwIP's */
    int dead, refs;
};

static pthread_mutex_t g_lock = PTHREAD_MUTEX_INITIALIZER;
static int g_listen = -1, g_running, g_stop, g_open;
static unsigned g_links;
static uint64_t g_rx_bytes;
static pthread_t g_thread;
static void (*g_down_hook)(void);

static long long now_ms(void)
{
    struct timespec ts;

    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (long long)ts.tv_sec * 1000 + ts.tv_nsec / 1000000;
}

void proxy_set_down_hook(void (*hook)(void))
{
    g_down_hook = hook;
}

static void note_errno(int code)
{
    if (code == REST_ERRNO && g_down_hook) g_down_hook();
}

static int is_open(void)
{
    return __atomic_load_n(&g_open, __ATOMIC_RELAXED) && !__atomic_load_n(&g_stop, __ATOMIC_RELAXED);
}

void proxy_set_open(int open)
{
    __atomic_store_n(&g_open, open != 0, __ATOMIC_RELAXED);
}

void proxy_get_status(struct proxy_status *out)
{
    pthread_mutex_lock(&g_lock);
    out->links = g_links;
    pthread_mutex_unlock(&g_lock);
    out->rx_bytes = __atomic_load_n(&g_rx_bytes, __ATOMIC_RELAXED);
}

/* ---- SOCKS5 -------------------------------------------------------------------------- */

int socks_greeting(const uint8_t *in, size_t n, int *no_auth)
{
    size_t whole, i;

    *no_auth = 0;
    if (n >= 1 && in[0] != 5) return -1;
    if (n < 2) return 0;
    whole = 2 + (size_t)in[1];
    if (n < whole) return 0;
    for (i = 2; i < whole; i++)
        if (in[i] == 0) *no_auth = 1;
    return (int)whole;
}

int socks_request(const uint8_t *in, size_t n, uint32_t *address, uint16_t *port, uint8_t *reply)
{
    size_t whole;

    *reply = 0;
    if (n >= 1 && in[0] != 5) return -1;
    if (n < 5) return 0;
    if (in[3] == 1) whole = 4 + 4 + 2;
    else if (in[3] == 3) whole = 4 + 1 + (size_t)in[4] + 2;
    else if (in[3] == 4) whole = 4 + 16 + 2;
    else return -1;
    if (n < whole) return 0;
    if (in[1] != 1) {
        *reply = 7;
    } else if (in[3] != 1) {
        *reply = 8;
    } else {
        memcpy(address, in + 4, 4);
        *port = (uint16_t)(in[8] << 8 | in[9]);
    }
    return (int)whole;
}

/* ---- one connection -------------------------------------------------------------------- */

static int gone(struct link *l)
{
    return __atomic_load_n(&l->dead, __ATOMIC_RELAXED) || !is_open();
}

static void cut(struct link *l)
{
    __atomic_store_n(&l->dead, 1, __ATOMIC_RELAXED);
    shutdown(l->inner, SHUT_RDWR);
}

static void ended(void)
{
    pthread_mutex_lock(&g_lock);
    g_links--;
    pthread_mutex_unlock(&g_lock);
}

static void release(struct link *l)
{
    if (__atomic_sub_fetch(&l->refs, 1, __ATOMIC_ACQ_REL)) return;
    close(l->inner);
    if (l->outer >= 0) lwip_io_close(l->outer, l->dead);
    free(l);
    ended();
}

static int again(int code)
{
    return code == EAGAIN || code == EWOULDBLOCK || code == EINTR;
}

static int inner_send(struct link *l, const uint8_t *p, size_t n)
{
    while (n) {
        ssize_t w = send(l->inner, p, n, 0);

        if (w > 0) {
            p += w;
            n -= (size_t)w;
            continue;
        }
        if (w < 0 && errno == ENOBUFS && !gone(l)) {
            usleep(10000);
        } else if (w == 0 || !again(errno) || gone(l)) {
            if (w < 0) note_errno(errno);
            return -1;
        }
    }
    return 0;
}

static int outer_send(struct link *l, const uint8_t *p, size_t n)
{
    while (n) {
        long w = lwip_io_write(l->outer, p, n);

        if (w > 0) {
            p += w;
            n -= (size_t)w;
        } else if (w != LWIP_IO_TIMEOUT || gone(l)) {
            return -1;
        }
    }
    return 0;
}

/* The download: from the network to Playden. */
static void *inward_main(void *opaque)
{
    struct link *l = opaque;
    uint8_t *buffer = malloc(BUFFER_BYTES);

    while (buffer) {
        long n = lwip_io_read(l->outer, buffer, BUFFER_BYTES);

        if (n == LWIP_IO_TIMEOUT && !gone(l)) continue;
        if (n > 0 && inner_send(l, buffer, (size_t)n) == 0) {
            __atomic_add_fetch(&g_rx_bytes, (uint64_t)n, __ATOMIC_RELAXED);
            continue;
        }
        if (n == 0) {
            /* The server is done; what Playden still sends goes on until it closes its side. */
            shutdown(l->inner, SHUT_WR);
            free(buffer);
            release(l);
            return NULL;
        }
        break;
    }
    free(buffer);
    cut(l);
    release(l);
    return NULL;
}

/* Requests: from Playden to the network, `buffer` holding `have` bytes that came with the handshake. */
static void carry_out(struct link *l, uint8_t *buffer, size_t have)
{
    if (have && outer_send(l, buffer, have) != 0) {
        cut(l);
        return;
    }
    for (;;) {
        ssize_t n = recv(l->inner, buffer, BUFFER_BYTES, 0);

        if (n > 0 && outer_send(l, buffer, (size_t)n) == 0) continue;
        if (n < 0 && again(errno) && !gone(l)) continue;
        if (n == 0 && !gone(l)) {
            lwip_io_shutdown(l->outer);
            return;
        }
        if (n < 0) note_errno(errno);
        cut(l);
        return;
    }
}

static int spawn(void *(*main)(void *), void *argument)
{
    pthread_attr_t attr;
    pthread_t thread;
    int result;

    pthread_attr_init(&attr);
    pthread_attr_setstacksize(&attr, LINK_STACK);
    pthread_attr_setdetachstate(&attr, PTHREAD_CREATE_DETACHED);
    result = pthread_create(&thread, &attr, main, argument);
    pthread_attr_destroy(&attr);
    return result;
}

static int answer(struct link *l, uint8_t code)
{
    const uint8_t text[10] = {5, code, 0, 1, 0, 0, 0, 0, 0, 0};

    return inner_send(l, text, sizeof text);
}

/* Reads until `whole` says the message is there. Returns its length, or -1. */
struct handshake {
    uint32_t address;
    uint16_t port;
    uint8_t reply;
    int no_auth;
};

static int read_message(struct link *l, uint8_t *in, size_t cap, size_t *have, int request, struct handshake *h,
                        long long until)
{
    for (;;) {
        int whole = request ? socks_request(in, *have, &h->address, &h->port, &h->reply) : socks_greeting(in, *have, &h->no_auth);
        ssize_t n;

        if (whole) return whole;
        if (*have == cap || gone(l) || now_ms() >= until) return -1;
        n = recv(l->inner, in + *have, cap - *have, 0);
        if (n < 0 && again(errno)) continue;
        if (n <= 0) return -1;
        *have += (size_t)n;
    }
}

/* The handshake and the connection. Returns 0 once both ends are joined; *have bytes of `buffer`
 * then already came after the handshake. */
static int join(struct link *l, uint8_t *buffer, size_t *have)
{
    struct handshake h = {0, 0, 0, 0};
    long long until = now_ms() + HANDSHAKE_MS;
    const uint8_t chosen[2] = {5, 0}, none[2] = {5, 0xff};
    int whole, refused = 0;

    *have = 0;
    whole = read_message(l, buffer, BUFFER_BYTES, have, 0, &h, until);
    if (whole < 0) return -1;
    if (!h.no_auth) {
        (void)inner_send(l, none, sizeof none);
        return -1;
    }
    *have -= (size_t)whole;
    memmove(buffer, buffer + whole, *have);
    if (inner_send(l, chosen, sizeof chosen) != 0) return -1;
    whole = read_message(l, buffer, BUFFER_BYTES, have, 1, &h, until);
    if (whole < 0) return -1;
    if (h.reply) {
        (void)answer(l, h.reply);
        return -1;
    }
    *have -= (size_t)whole;
    memmove(buffer, buffer + whole, *have);
    l->outer = lwip_io_connect(h.address, h.port, CONNECT_MS, TICK_MS, &refused);
    if (l->outer < 0) {
        (void)answer(l, refused ? 5 : 4);
        return -1;
    }
    return answer(l, 0);
}

static void *link_main(void *opaque)
{
    struct link *l = opaque;
    uint8_t *buffer = malloc(BUFFER_BYTES);
    size_t have = 0;

    if (buffer && join(l, buffer, &have) == 0) {
        l->refs = 2;
        if (spawn(inward_main, l) == 0) {
            carry_out(l, buffer, have);
        } else {
            l->refs = 1;
            cut(l);
        }
    } else {
        l->dead = 1;
    }
    free(buffer);
    release(l);
    return NULL;
}

/* ---- listening ------------------------------------------------------------------------- */

static void take(int fd)
{
    struct timeval tick = {TICK_MS / 1000, (TICK_MS % 1000) * 1000};
    struct link *l = NULL;
    int on = 1, room;

    pthread_mutex_lock(&g_lock);
    if (is_open() && g_links < LINKS_MAX && (l = calloc(1, sizeof *l)) != NULL) g_links++;
    pthread_mutex_unlock(&g_lock);
    if (!l) {
        close(fd);
        return;
    }
#ifdef SO_NOSIGPIPE
    setsockopt(fd, SOL_SOCKET, SO_NOSIGPIPE, &on, sizeof on);
#endif
    setsockopt(fd, SOL_SOCKET, SO_RCVTIMEO, &tick, sizeof tick);
    setsockopt(fd, SOL_SOCKET, SO_SNDTIMEO, &tick, sizeof tick);
    setsockopt(fd, IPPROTO_TCP, TCP_NODELAY, &on, sizeof on);
    /* Room for a slow moment of the disk; a console that allows less keeps its own size. */
    for (room = 1024 * 1024; room > 64 * 1024 && setsockopt(fd, SOL_SOCKET, SO_SNDBUF, &room, sizeof room) != 0;) room /= 2;
    l->inner = fd;
    l->outer = -1;
    l->refs = 1;
    if (spawn(link_main, l) != 0) {
        l->dead = 1;
        release(l);
    }
}

static void *accept_main(void *unused)
{
    (void)unused;
    while (!__atomic_load_n(&g_stop, __ATOMIC_RELAXED)) {
        struct pollfd p = {g_listen, POLLIN, 0};
        int fd;

        if (poll(&p, 1, 200) <= 0) continue;
        fd = accept(g_listen, NULL, NULL);
        if (fd >= 0) {
            take(fd);
        } else {
            note_errno(errno);
            usleep(50000);
        }
    }
    return NULL;
}

int proxy_start(uint16_t port)
{
    struct sockaddr_in a;
    socklen_t length = sizeof a;
    int on = 1;

    g_listen = socket(AF_INET, SOCK_STREAM, 0);
    if (g_listen < 0) return -1;
    setsockopt(g_listen, SOL_SOCKET, SO_REUSEADDR, &on, sizeof on);
    memset(&a, 0, sizeof a);
    a.sin_family = AF_INET;
    a.sin_port = htons(port);
    a.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
    __atomic_store_n(&g_stop, 0, __ATOMIC_RELAXED);
    if (bind(g_listen, (struct sockaddr *)&a, sizeof a) != 0 || listen(g_listen, BACKLOG) != 0 ||
        getsockname(g_listen, (struct sockaddr *)&a, &length) != 0 || pthread_create(&g_thread, NULL, accept_main, NULL) != 0) {
        close(g_listen);
        g_listen = -1;
        return -1;
    }
    g_running = 1;
    return ntohs(a.sin_port);
}

void proxy_stop(void)
{
    long long until = now_ms() + STOP_WAIT_MS;
    struct proxy_status s;

    if (!g_running) return;
    __atomic_store_n(&g_stop, 1, __ATOMIC_RELAXED);
    pthread_join(g_thread, NULL);
    close(g_listen);
    g_listen = -1;
    g_running = 0;
    for (;;) {
        proxy_get_status(&s);
        if (!s.links || now_ms() >= until) break;
        usleep(20000);
    }
    if (s.links) say("%u connections still open at stop", s.links);
}
