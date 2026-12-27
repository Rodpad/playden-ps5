/* SPDX-License-Identifier: GPL-3.0-or-later
 * Copyright (c) 2026 Playden contributors
 * See shim.h. The requests and answers are those of PS5Upload's payload/usbnet/main.c and
 * payload/src/usbnet.c (GPL-3.0), written anew here. */
#include "shim.h"

#include <arpa/inet.h>
#include <netinet/in.h>
#include <sys/socket.h>
#include <sys/time.h>

#include <errno.h>
#include <fcntl.h>
#include <poll.h>
#include <pthread.h>
#include <stdarg.h>
#include <stdio.h>
#include <string.h>
#include <time.h>
#include <unistd.h>

#define REQUEST_MAX 1024
#define IO_MS 2000
#define REST_ERRNO 163

/* ---- the key file ---------------------------------------------------------------------- */

static int is_hex(const char *text, size_t n)
{
    size_t i;

    for (i = 0; i < n; i++)
        if (!((text[i] >= '0' && text[i] <= '9') || (text[i] >= 'a' && text[i] <= 'f'))) return 0;
    return 1;
}

/* The line at *text into out (without its end), *text moved past it. -1 when it does not fit. */
static int take_line(const char **text, char *out, size_t cap)
{
    const char *end = *text;
    size_t n;

    while (*end && *end != '\n' && *end != '\r') end++;
    n = (size_t)(end - *text);
    if (n >= cap) return -1;
    memcpy(out, *text, n);
    out[n] = '\0';
    while (*end == '\r') end++;
    if (*end == '\n') end++;
    *text = end;
    return 0;
}

int shim_key_parse(const char *text, struct shim_key *out)
{
    char third[sizeof out->words + 8];
    const char *words;

    memset(out, 0, sizeof *out);
    if (take_line(&text, out->key, sizeof out->key) != 0 || strlen(out->key) != SHIM_KEY_HEX || !is_hex(out->key, SHIM_KEY_HEX))
        return -1;
    if (take_line(&text, out->elf, sizeof out->elf) != 0 || !out->elf[0] || !is_hex(out->elf, strlen(out->elf))) return -1;
    if (take_line(&text, third, sizeof third) != 0) return -1;
    words = third;
    if (!strncmp(words, "large", 5) && (words[5] == '\0' || words[5] == ' ')) {
        out->large = 1;
        words += words[5] ? 6 : 5;
    }
    if (strlen(words) >= sizeof out->words) return -1;
    memcpy(out->words, words, strlen(words) + 1);
    return 0;
}

int shim_key_load_from(const char *path, struct shim_key *out)
{
    char text[256];
    ssize_t n;
    int fd = open(path, O_RDONLY), rc;

    memset(out, 0, sizeof *out);
    if (fd < 0) return -1;
    n = read(fd, text, sizeof text - 1);
    close(fd);
    if (n <= 0) return -1;
    text[n] = '\0';
    rc = shim_key_parse(text, out);
    memset(text, 0, sizeof text);
    return rc;
}

int shim_key_same(const char *a, const char *b)
{
    unsigned char diff = 0;
    size_t i;

    if (strlen(a) != SHIM_KEY_HEX || strlen(b) != SHIM_KEY_HEX) return 0;
    for (i = 0; i < SHIM_KEY_HEX; i++) diff |= (unsigned char)(a[i] ^ b[i]);
    return diff == 0;
}

/* ---- JSON, as much as these flat objects need -------------------------------------------- */

/* The value after "name": in `json`, or NULL. Only names that are not also a string's text here. */
static const char *value_of(const char *json, const char *name)
{
    char quoted[40];
    const char *at = json;
    int n = snprintf(quoted, sizeof quoted, "\"%s\"", name);

    if (n <= 0 || (size_t)n >= sizeof quoted) return NULL;
    while ((at = strstr(at, quoted)) != NULL) {
        const char *p = at + n;

        while (*p == ' ' || *p == '\t') p++;
        if (*p == ':') {
            p++;
            while (*p == ' ' || *p == '\t') p++;
            return p;
        }
        at += n;
    }
    return NULL;
}

/* 1 and the string, 0 when the name is missing, -1 when its value is no plain string that fits. */
static int get_string(const char *json, const char *name, char *out, size_t cap)
{
    const char *p = value_of(json, name);
    size_t n = 0;

    out[0] = '\0';
    if (!p) return 0;
    if (*p++ != '"') return -1;
    while (*p && *p != '"') {
        if (*p == '\\' || n + 1 >= cap) return -1;
        out[n++] = *p++;
    }
    out[n] = '\0';
    return *p == '"' ? 1 : -1;
}

static int get_number(const char *json, const char *name, unsigned long long *out)
{
    const char *p = value_of(json, name);
    unsigned long long v = 0;
    int digits = 0;

    if (!p) return 0;
    while (*p >= '0' && *p <= '9' && digits < 18) {
        v = v * 10 + (unsigned)(*p++ - '0');
        digits++;
    }
    if (!digits) return -1;
    *out = v;
    return 1;
}

int shim_request_parse(const char *json, struct shim_request *out)
{
    unsigned long long minion = 0;

    memset(out, 0, sizeof *out);
    if (json[0] != '{') return -1;
    if (get_string(json, "key", out->key, sizeof out->key) != 1) return -1;
    if (get_string(json, "op", out->op, sizeof out->op) != 1) return -1;
    if (strcmp(out->op, "config")) return 0;
    if (get_string(json, "ip", out->ip, sizeof out->ip) < 0 || get_string(json, "mask", out->mask, sizeof out->mask) < 0 ||
        get_string(json, "gateway", out->gateway, sizeof out->gateway) < 0 || get_number(json, "minion", &minion) < 0)
        return -1;
    out->minion = minion != 0;
    return 0;
}

struct text {
    char *out;
    size_t cap, n;
    int full;
};

static void put(struct text *t, const char *fmt, ...) __attribute__((format(printf, 2, 3)));
static void put(struct text *t, const char *fmt, ...)
{
    va_list ap;
    int n;

    if (t->full) return;
    va_start(ap, fmt);
    n = vsnprintf(t->out + t->n, t->cap - t->n, fmt, ap);
    va_end(ap);
    if (n < 0 || (size_t)n >= t->cap - t->n) t->full = 1;
    else t->n += (size_t)n;
}

/* ,"name":"value" with what JSON needs escaped; control characters are left out. */
static void put_string(struct text *t, const char *name, const char *value)
{
    put(t, ",\"%s\":\"", name);
    for (; value && *value; value++) {
        if (*value == '"' || *value == '\\') put(t, "\\%c", *value);
        else if ((unsigned char)*value >= 0x20) put(t, "%c", *value);
    }
    put(t, "\"");
}

size_t shim_ping_json(char *out, size_t cap, const struct shim_key *key)
{
    struct text t = {out, cap, 0, 0};

    /* pid 0: the helper stops a daemon by its pid when it does not close its port, and this one
     * is not the helper's to stop that way; it closes the port when asked. */
    put(&t, "{\"ok\":true,\"elf\":\"%s\",\"pid\":0}\n", key->elf);
    return t.full ? 0 : t.n;
}

size_t shim_status_json(char *out, size_t cap, const struct shim_key *key, const struct shim_status *s)
{
    struct text t = {out, cap, 0, 0};
    int i;

    put(&t, "{\"ok\":true,\"elf\":\"%s\",\"pid\":0", key->elf);
    put_string(&t, "state", s->state);
    put_string(&t, "why", s->why);
    put_string(&t, "chip", s->chip);
    if (s->product) put(&t, ",\"usb_id\":\"0bda:%04x\"", s->product);
    else put(&t, ",\"usb_id\":\"\"");
    put(&t, ",\"chip_version\":\"0x%04x\",\"max_mbps\":%u,\"link_mbps\":%u", s->version, s->max_mbps, s->link_mbps);
    put_string(&t, "ip", s->ip);
    put_string(&t, "mask", s->mask);
    put_string(&t, "gateway", s->gateway);
    put_string(&t, "source", s->source);
    put(&t, ",\"lease_s\":%lu,\"uptime_s\":%lld,\"link_changes\":%u", s->lease_s, s->uptime_s, s->link_changes);
    put(&t, ",\"rx_frames\":%llu,\"tx_frames\":%llu,\"rx_bytes\":%llu,\"tx_bytes\":%llu,\"rx_drops\":%llu", s->rx_frames,
        s->tx_frames, s->rx_bytes, s->tx_bytes, s->rx_drops);
    /* What the helper asked of its own daemon is said back as asked, so it does not start one to
     * get it. Large packets are not in use here: the internet's packets are 1500 bytes. */
    put(&t, ",\"mtu\":%d,\"large_wanted\":%s,\"large_packets\":false", s->ip && s->ip[0] ? 1500 : 0, key->large ? "true" : "false");
    put_string(&t, "large_why", key->large ? "Playden shares the adapter, and its downloads need the usual packet size" : "");
    put(&t, ",\"rx_too_large\":0,\"rx_csum_chip\":0,\"rx_csum_soft\":%llu", s->rx_frames);
    put_string(&t, "tuning", key->words);
    put_string(&t, "rx_mode", "pipelined");
    put(&t, ",\"rx_kib\":%d,\"rx_buffers\":%d,\"big_buffers\":0,\"rx_whole\":0,\"rx_chained\":0,\"rx_deep_on\":0,\"rx_depth\":0",
        s->rx_kib, s->rx_buffers);
    put_string(&t, "rx_why", key->words[0] ? "Playden shares the adapter with its own receive settings" : "");
    put_string(&t, "mtu_why", "");
    put(&t, ",\"usb_errors\":{\"out\":0,\"in\":0,\"start\":0,\"complete\":0,\"scan\":0},\"forwards\":[");
    for (i = 0; i < FWD_RULES; i++)
        put(&t, "%s{\"port\":%u,\"on\":%s,\"listening\":%s,\"links\":%u,\"bytes\":%llu}", i ? "," : "", s->fwd[i].port,
            s->fwd[i].on ? "true" : "false", s->fwd[i].listening ? "true" : "false", s->fwd[i].links,
            (unsigned long long)s->fwd[i].bytes);
    put(&t, "]}\n");
    return t.full ? 0 : t.n;
}

int shim_peer_parse(const char *json, struct shim_peer *out)
{
    const char *at;

    memset(out, 0, sizeof *out);
    at = value_of(json, "ok");
    if (json[0] != '{' || !at) return -1;
    out->ok = !strncmp(at, "true", 4);
    if (get_string(json, "state", out->state, sizeof out->state) != 1) return -1;
    if (get_string(json, "source", out->source, sizeof out->source) < 0) return -1;
    /* Every port's connections; a status without the list says nothing of them, which is not none. */
    at = strstr(json, "\"forwards\"");
    if (!at) return -1;
    while ((at = strstr(at, "{\"port\"")) != NULL) {
        unsigned long long port = 0, links = 0, bytes = 0;

        if (get_number(at, "port", &port) != 1 || get_number(at, "links", &links) != 1 || get_number(at, "bytes", &bytes) != 1)
            return -1;
        out->links += (unsigned)links;
        if (port != 9120) out->other_links += (unsigned)links;
        out->bytes += bytes;
        at += 7;
    }
    return 0;
}

int shim_peer_idle(const struct shim_peer *peer)
{
    return peer->ok && !strcmp(peer->state, "ready") && !strcmp(peer->source, "dhcp");
}

int shim_peer_quiet(const struct shim_peer *before, const struct shim_peer *now)
{
    if (!shim_peer_idle(before) || !shim_peer_idle(now)) return 0;
    if (now->other_links || now->links > before->links || now->bytes < before->bytes) return 0;
    return now->bytes - before->bytes < SHIM_QUIET_BYTES;
}

/* ---- the port -------------------------------------------------------------------------- */

static int g_fd = -1, g_running, g_stop;
static pthread_t g_thread;
static struct shim_hooks g_hooks;
static char g_key_path[128];
static long long g_last_ms;

static long long now_ms(void)
{
    struct timespec ts;

    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (long long)ts.tv_sec * 1000 + ts.tv_nsec / 1000000;
}

long long shim_last_request_ms(void)
{
    return __atomic_load_n(&g_last_ms, __ATOMIC_RELAXED);
}

static void send_all(int fd, const char *text, size_t n)
{
    while (n) {
        ssize_t w = send(fd, text, n, 0);

        if (w < 0 && errno == EINTR) continue;
        if (w <= 0) return;
        text += w;
        n -= (size_t)w;
    }
}

/* One line from fd, within IO_MS. Its length, or 0. */
static size_t read_line(int fd, char *out, size_t cap)
{
    long long until = now_ms() + IO_MS;
    size_t got = 0;

    while (got + 1 < cap && !memchr(out, '\n', got)) {
        struct pollfd p = {fd, POLLIN, 0};
        long long left = until - now_ms();
        ssize_t n;

        if (left <= 0 || poll(&p, 1, (int)left) <= 0) break;
        n = recv(fd, out + got, cap - 1 - got, 0);
        if (n < 0 && errno == EINTR) continue;
        if (n <= 0) break;
        got += (size_t)n;
    }
    out[got] = '\0';
    return memchr(out, '\n', got) ? got : 0;
}

static void answer(int fd)
{
    static char reply[4096]; /* one request at a time */
    char line[REQUEST_MAX + 1];
    struct shim_request request;
    struct shim_key key;
    struct shim_status status;
    size_t n = 0;

    if (!read_line(fd, line, sizeof line)) return;
    if (shim_request_parse(line, &request) != 0 || shim_key_load_from(g_key_path, &key) != 0 ||
        !shim_key_same(request.key, key.key)) {
        memset(line, 0, sizeof line);
        memset(&key, 0, sizeof key);
        send_all(fd, "{\"ok\":false,\"error\":\"key\"}\n", 27);
        if (g_hooks.refused) g_hooks.refused();
        return;
    }
    memset(line, 0, sizeof line);
    memset(request.key, 0, sizeof request.key);
    __atomic_store_n(&g_last_ms, now_ms(), __ATOMIC_RELAXED);
    if (!strcmp(request.op, "ping")) {
        n = shim_ping_json(reply, sizeof reply, &key);
    } else if (!strcmp(request.op, "status")) {
        memset(&status, 0, sizeof status);
        g_hooks.status(&status);
        n = shim_status_json(reply, sizeof reply, &key, &status);
    } else if (!strcmp(request.op, "config")) {
        g_hooks.config(request.minion, request.ip, request.mask, request.gateway);
        n = (size_t)snprintf(reply, sizeof reply, "{\"ok\":true}\n");
    } else if (!strcmp(request.op, "quit")) {
        g_hooks.quit();
        n = (size_t)snprintf(reply, sizeof reply, "{\"ok\":true}\n");
    } else {
        n = (size_t)snprintf(reply, sizeof reply, "{\"ok\":false,\"error\":\"bad_op\"}\n");
    }
    memset(&key, 0, sizeof key);
    if (n) send_all(fd, reply, n);
}

static void *shim_main(void *unused)
{
    (void)unused;
    while (!__atomic_load_n(&g_stop, __ATOMIC_RELAXED)) {
        struct pollfd p = {g_fd, POLLIN, 0};
        struct timeval limit = {IO_MS / 1000, 0};
        int fd, on = 1;

        if (poll(&p, 1, 200) <= 0) continue;
        fd = accept(g_fd, NULL, NULL);
        if (fd < 0) {
            if (errno == REST_ERRNO && g_hooks.rest) g_hooks.rest();
            usleep(50000);
            continue;
        }
        setsockopt(fd, SOL_SOCKET, SO_SNDTIMEO, &limit, sizeof limit);
#ifdef SO_NOSIGPIPE
        setsockopt(fd, SOL_SOCKET, SO_NOSIGPIPE, &on, sizeof on);
#endif
        (void)on;
        answer(fd);
        close(fd);
    }
    return NULL;
}

static struct sockaddr_in loopback(uint16_t port)
{
    struct sockaddr_in a;

    memset(&a, 0, sizeof a);
    a.sin_family = AF_INET;
    a.sin_port = htons(port);
    a.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
    return a;
}

int shim_start(uint16_t port, const char *key_path, const struct shim_hooks *hooks)
{
    struct sockaddr_in a = loopback(port);
    int on = 1;

    if (g_running) return 0;
    g_hooks = *hooks;
    snprintf(g_key_path, sizeof g_key_path, "%s", key_path);
    g_fd = socket(AF_INET, SOCK_STREAM, 0);
    if (g_fd < 0) return -1;
    setsockopt(g_fd, SOL_SOCKET, SO_REUSEADDR, &on, sizeof on);
    __atomic_store_n(&g_stop, 0, __ATOMIC_RELAXED);
    if (bind(g_fd, (struct sockaddr *)&a, sizeof a) != 0 || listen(g_fd, 8) != 0 ||
        pthread_create(&g_thread, NULL, shim_main, NULL) != 0) {
        close(g_fd);
        g_fd = -1;
        return -1;
    }
    g_running = 1;
    return 0;
}

void shim_stop(void)
{
    if (!g_running) return;
    __atomic_store_n(&g_stop, 1, __ATOMIC_RELAXED);
    pthread_join(g_thread, NULL);
    close(g_fd);
    g_fd = -1;
    g_running = 0;
}

int shim_peer_ask(uint16_t port, const char *key_path, const char *op, char *reply, size_t cap)
{
    struct sockaddr_in a = loopback(port);
    struct timeval limit = {IO_MS / 1000, 0};
    struct shim_key key;
    char request[SHIM_KEY_HEX + 64];
    int fd = socket(AF_INET, SOCK_STREAM, 0), n, have_key;

    reply[0] = '\0';
    if (fd < 0) return -1;
    setsockopt(fd, SOL_SOCKET, SO_SNDTIMEO, &limit, sizeof limit);
    if (connect(fd, (struct sockaddr *)&a, sizeof a) != 0) {
        int refused = errno == ECONNREFUSED;

        close(fd);
        return refused ? -2 : -1;
    }
    have_key = shim_key_load_from(key_path, &key) == 0;
    n = have_key ? snprintf(request, sizeof request, "{\"key\":\"%s\",\"op\":\"%s\"}\n", key.key, op) : 0;
    memset(&key, 0, sizeof key);
    if (n > 0 && (size_t)n < sizeof request) {
        send_all(fd, request, (size_t)n);
        n = read_line(fd, reply, cap) ? 0 : -1;
    } else {
        n = -1;
    }
    memset(request, 0, sizeof request);
    close(fd);
    return n;
}
