/* SPDX-License-Identifier: GPL-3.0-or-later
 * Copyright (c) 2026 Playden contributors
 * The USB Ethernet daemon's answers to PS5Upload's helper (tools/usb-ethernet/shim.c): the key
 * file, the requests, the answers, and when PS5Upload's own daemon may be asked to stop. */
#include "shim.h"

#include <arpa/inet.h>
#include <netinet/in.h>
#include <sys/socket.h>

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

#define KEY "0123456789abcdef0123456789abcdef0123456789abcdef0123456789abcdef"
#define OTHER "ffffffffffffffffffffffffffffffffffffffffffffffffffffffffffffffff"

static int failures;

#define CHECK(what) \
    do { \
        if (!(what)) { \
            fprintf(stderr, "%s:%d: %s\n", __FILE__, __LINE__, #what); \
            failures++; \
        } \
    } while (0)

/* A status as PS5Upload's own daemon writes it (payload/usbnet/main.c, 14.0.9). */
static const char *peer_status(char *out, size_t cap, const char *state, const char *source, unsigned ava1, unsigned relay,
                               unsigned long long ava1_bytes)
{
    snprintf(out, cap,
             "{\"ok\":true,\"elf\":\"9f2c4e6a8b0d1f35\",\"pid\":88,\"state\":\"%s\",\"why\":\"\",\"chip\":\"RTL8156B\","
             "\"usb_id\":\"0bda:8156\",\"chip_version\":\"0x7410\",\"max_mbps\":2500,\"link_mbps\":2500,\"ip\":\"192.168.1.60\","
             "\"mask\":\"255.255.255.0\",\"gateway\":\"192.168.1.1\",\"source\":\"%s\",\"lease_s\":86400,\"uptime_s\":40,"
             "\"link_changes\":1,\"rx_frames\":10,\"tx_frames\":9,\"rx_bytes\":900,\"tx_bytes\":800,\"rx_drops\":0,\"mtu\":1500,"
             "\"large_wanted\":false,\"large_packets\":false,\"large_why\":\"\",\"rx_too_large\":0,\"rx_csum_chip\":0,"
             "\"rx_csum_soft\":10,\"tuning\":\"\",\"rx_mode\":\"pipelined\",\"rx_kib\":64,\"rx_buffers\":8,\"big_buffers\":0,"
             "\"rx_whole\":0,\"rx_chained\":0,\"rx_deep_on\":0,\"rx_depth\":0,\"rx_why\":\"\",\"mtu_why\":\"\","
             "\"usb_errors\":{\"out\":0,\"in\":0,\"start\":0,\"complete\":0,\"scan\":0},\"perf\":{\"links\":7,\"busy_ms\":0},"
             "\"forwards\":[{\"port\":9120,\"on\":true,\"listening\":true,\"links\":%u,\"bytes\":%llu},"
             "{\"port\":9186,\"on\":true,\"listening\":true,\"links\":%u,\"bytes\":5},"
             "{\"port\":9180,\"on\":false,\"listening\":false,\"links\":0,\"bytes\":0}]}\n",
             state, source, ava1, ava1_bytes, relay);
    return out;
}

static void key_file(void)
{
    struct shim_key key;

    CHECK(shim_key_parse(KEY "\n9f2c4e6a8b0d1f35\n", &key) == 0);
    CHECK(!strcmp(key.key, KEY) && !strcmp(key.elf, "9f2c4e6a8b0d1f35") && !key.large && !key.words[0]);
    CHECK(shim_key_parse(KEY "\n9f2c4e6a8b0d1f35\nlarge\n", &key) == 0 && key.large && !key.words[0]);
    CHECK(shim_key_parse(KEY "\n9f2c4e6a8b0d1f35\nlarge mtu16k rx_kib=128\n", &key) == 0 && key.large);
    CHECK(!strcmp(key.words, "mtu16k rx_kib=128"));
    CHECK(shim_key_parse(KEY "\n9f2c4e6a8b0d1f35\nclassic rxdeep\n", &key) == 0 && !key.large && !strcmp(key.words, "classic rxdeep"));
    /* Not a key file: nothing is answered with it. */
    CHECK(shim_key_parse("", &key) != 0);
    CHECK(shim_key_parse(KEY "\n", &key) != 0);
    CHECK(shim_key_parse("0123\n9f2c4e6a8b0d1f35\n", &key) != 0);
    CHECK(shim_key_parse(KEY "0\n9f2c4e6a8b0d1f35\n", &key) != 0);
    CHECK(shim_key_parse("0123456789ABCDEF0123456789abcdef0123456789abcdef0123456789abcdef\n9f2c\n", &key) != 0);
    CHECK(shim_key_parse(KEY "\n\"quoted\"\n", &key) != 0);
    CHECK(shim_key_same(KEY, KEY) && !shim_key_same(KEY, OTHER) && !shim_key_same(KEY, "0123") && !shim_key_same("", ""));
}

static void requests(void)
{
    struct shim_request r;

    /* As PS5Upload's helper writes them. */
    CHECK(shim_request_parse("{\"key\":\"" KEY "\",\"op\":\"ping\"}\n", &r) == 0 && !strcmp(r.op, "ping") && !strcmp(r.key, KEY));
    CHECK(shim_request_parse("{\"key\":\"" KEY "\",\"op\":\"config\",\"minion\":1,\"ip\":\"\",\"mask\":\"\",\"gateway\":\"\"}\n", &r) == 0);
    CHECK(r.minion == 1 && !r.ip[0]);
    CHECK(shim_request_parse(
              "{\"key\":\"" KEY "\",\"op\":\"config\",\"minion\":0,\"ip\":\"10.0.0.2\",\"mask\":\"255.255.255.0\",\"gateway\":\"\"}\n",
              &r) == 0);
    CHECK(r.minion == 0 && !strcmp(r.ip, "10.0.0.2") && !strcmp(r.mask, "255.255.255.0") && !r.gateway[0]);
    CHECK(shim_request_parse("status\n", &r) != 0);
    CHECK(shim_request_parse("{\"op\":\"status\"}\n", &r) != 0);
    CHECK(shim_request_parse("{\"key\":\"" KEY "\"}\n", &r) != 0);
    CHECK(shim_request_parse("{\"key\":\"" KEY KEY "\",\"op\":\"status\"}\n", &r) != 0);
    CHECK(shim_request_parse("{\"key\":\"" KEY "\",\"op\":\"config\",\"ip\":\"1234567890123456789\"}\n", &r) != 0);
}

static void answers(void)
{
    struct shim_key key;
    struct shim_status status;
    struct shim_peer peer;
    char out[4096], small[64];

    CHECK(shim_key_parse(KEY "\n9f2c4e6a8b0d1f35\nlarge rx_kib=128\n", &key) == 0);
    CHECK(shim_ping_json(out, sizeof out, &key) > 0);
    /* The helper keeps a daemon that names its build, and stops no process by the pid 0. */
    CHECK(!strcmp(out, "{\"ok\":true,\"elf\":\"9f2c4e6a8b0d1f35\",\"pid\":0}\n"));
    CHECK(strstr(out, KEY) == NULL);
    memset(&status, 0, sizeof status);
    status.state = "ready";
    status.why = "";
    status.chip = "RTL8156B";
    status.product = 0x8156;
    status.version = 0x7410;
    status.max_mbps = status.link_mbps = 2500;
    status.ip = "192.168.1.60";
    status.mask = "255.255.255.0";
    status.gateway = "192.168.1.1";
    status.source = "dhcp";
    status.fwd[0].port = 9120;
    status.fwd[0].on = status.fwd[0].listening = 1;
    status.fwd[0].links = 2;
    status.fwd[1].port = 9186;
    status.fwd[1].links = 1;
    status.fwd[2].port = 9180;
    CHECK(shim_status_json(out, sizeof out, &key, &status) > 0);
    CHECK(out[strlen(out) - 1] == '\n' && strchr(out, '\n') == out + strlen(out) - 1);
    CHECK(strstr(out, "\"state\":\"ready\"") && strstr(out, "\"ip\":\"192.168.1.60\"") && strstr(out, "\"usb_id\":\"0bda:8156\""));
    /* What the helper asked of its own daemon is said back, so it does not start one to get it. */
    CHECK(strstr(out, "\"large_wanted\":true") && strstr(out, "\"large_packets\":false") && strstr(out, "\"tuning\":\"rx_kib=128\""));
    CHECK(strstr(out, "\"forwards\":[{\"port\":9120,\"on\":true,\"listening\":true,\"links\":2,\"bytes\":0}"));
    CHECK(strstr(out, KEY) == NULL);
    /* The same reader that judges PS5Upload's own daemon reads it. */
    CHECK(shim_peer_parse(out, &peer) == 0 && peer.ok && !strcmp(peer.state, "ready") && peer.links == 3);
    status.why = "a \"quoted\" \\ reason\n";
    CHECK(shim_status_json(out, sizeof out, &key, &status) > 0 && strstr(out, "\"why\":\"a \\\"quoted\\\" \\\\ reason\""));
    CHECK(shim_status_json(small, sizeof small, &key, &status) == 0);
}

static void takeover(void)
{
    struct shim_peer before, now;
    char text[2048];

    /* Ready on a router's address and carrying nothing: it may be asked to stop. */
    CHECK(shim_peer_parse(peer_status(text, sizeof text, "ready", "dhcp", 0, 0, 0), &before) == 0 && shim_peer_idle(&before));
    CHECK(before.links == 0 && before.other_links == 0 && before.bytes == 5);
    now = before;
    CHECK(shim_peer_quiet(&before, &now));
    /* The desktop app, open and doing nothing: one connection and a few bytes every 2 s. */
    CHECK(shim_peer_parse(peer_status(text, sizeof text, "ready", "dhcp", 1, 0, 1000), &before) == 0);
    CHECK(shim_peer_parse(peer_status(text, sizeof text, "ready", "dhcp", 1, 0, 1200), &now) == 0 && now.links == 1);
    CHECK(shim_peer_quiet(&before, &now));
    /* A transfer is never cut off: bytes move, or a connection was added, or a relay runs. */
    CHECK(shim_peer_parse(peer_status(text, sizeof text, "ready", "dhcp", 1, 0, 1000 + SHIM_QUIET_BYTES), &now) == 0);
    CHECK(!shim_peer_quiet(&before, &now));
    CHECK(shim_peer_parse(peer_status(text, sizeof text, "ready", "dhcp", 2, 0, 1000), &now) == 0 && !shim_peer_quiet(&before, &now));
    CHECK(shim_peer_parse(peer_status(text, sizeof text, "ready", "dhcp", 1, 1, 1000), &now) == 0 && now.other_links == 1);
    CHECK(!shim_peer_quiet(&before, &now));
    /* Its counters started again: a new daemon, which says nothing of the last one. */
    CHECK(shim_peer_parse(peer_status(text, sizeof text, "ready", "dhcp", 1, 0, 10), &now) == 0 && !shim_peer_quiet(&before, &now));
    /* A cable straight to a computer is PS5Upload's alone. */
    CHECK(shim_peer_parse(peer_status(text, sizeof text, "ready", "static", 0, 0, 0), &now) == 0 && !shim_peer_idle(&now));
    CHECK(!shim_peer_quiet(&now, &now));
    CHECK(shim_peer_parse(peer_status(text, sizeof text, "ready", "link-local", 0, 0, 0), &now) == 0 && !shim_peer_idle(&now));
    CHECK(shim_peer_parse(peer_status(text, sizeof text, "starting", "", 0, 0, 0), &now) == 0 && !shim_peer_idle(&now));
    CHECK(shim_peer_parse(peer_status(text, sizeof text, "no_address", "", 0, 0, 0), &now) == 0 && !shim_peer_idle(&now));
    /* An answer that cannot be read says nothing, which is not "quiet": nor is the look before one. */
    CHECK(shim_peer_parse("{\"ok\":false,\"error\":\"key\"}\n", &now) != 0);
    CHECK(shim_peer_parse("{\"ok\":true,\"state\":\"ready\",\"source\":\"dhcp\"}\n", &now) != 0);
    CHECK(shim_peer_parse("", &now) != 0);
    memset(&now, 0, sizeof now);
    CHECK(!shim_peer_idle(&now) && !shim_peer_quiet(&now, &before) && !shim_peer_quiet(&before, &now));
}

/* ---- the port ---- */

static int g_statuses, g_configs, g_minion, g_quits, g_refusals;
static char g_ip[16];

static void on_status(struct shim_status *out)
{
    g_statuses++;
    out->state = "no_address";
    out->why = out->chip = out->ip = out->mask = out->gateway = out->source = "";
}

static void on_config(int minion, const char *ip, const char *mask, const char *gateway)
{
    (void)mask;
    (void)gateway;
    g_configs++;
    g_minion = minion;
    snprintf(g_ip, sizeof g_ip, "%s", ip);
}

static void on_quit(void)
{
    g_quits++;
}

static void on_refused(void)
{
    g_refusals++;
}

static uint16_t free_port(void)
{
    struct sockaddr_in a;
    socklen_t n = sizeof a;
    int fd = socket(AF_INET, SOCK_STREAM, 0);
    uint16_t port;

    memset(&a, 0, sizeof a);
    a.sin_family = AF_INET;
    a.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
    if (fd < 0 || bind(fd, (struct sockaddr *)&a, sizeof a) != 0 || getsockname(fd, (struct sockaddr *)&a, &n) != 0) exit(2);
    port = ntohs(a.sin_port);
    close(fd);
    return port;
}

static void write_file(const char *path, const char *text)
{
    FILE *f = fopen(path, "w");

    if (!f || fputs(text, f) < 0 || fclose(f) != 0) exit(2);
}

/* One line to the port as the helper sends it, and the answer. */
static int raw_ask(uint16_t port, const char *line, char *reply, size_t cap)
{
    struct sockaddr_in a;
    size_t got = 0;
    int fd = socket(AF_INET, SOCK_STREAM, 0);

    memset(&a, 0, sizeof a);
    a.sin_family = AF_INET;
    a.sin_port = htons(port);
    a.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
    reply[0] = '\0';
    if (fd < 0 || connect(fd, (struct sockaddr *)&a, sizeof a) != 0) {
        if (fd >= 0) close(fd);
        return -1;
    }
    if (send(fd, line, strlen(line), 0) != (ssize_t)strlen(line)) exit(2);
    while (got + 1 < cap) {
        ssize_t n = recv(fd, reply + got, cap - 1 - got, 0);

        if (n <= 0) break;
        got += (size_t)n;
    }
    reply[got] = '\0';
    close(fd);
    return 0;
}

static void port(void)
{
    static const struct shim_hooks hooks = {on_status, on_config, on_quit, on_refused, NULL};
    char dir[] = "/tmp/playden-shim-XXXXXX", path[64], missing[64], reply[4096];
    uint16_t at = free_port();
    struct shim_peer peer;

    if (!mkdtemp(dir)) exit(2);
    snprintf(path, sizeof path, "%s/daemon.key", dir);
    snprintf(missing, sizeof missing, "%s/none.key", dir);
    write_file(path, KEY "\n9f2c4e6a8b0d1f35\n");

    /* Nothing listens: the answer the caller takes for a free adapter. */
    CHECK(shim_peer_ask(at, path, "status", reply, sizeof reply) == -2);
    CHECK(shim_start(at, path, &hooks) == 0);
    CHECK(shim_last_request_ms() == 0);

    CHECK(raw_ask(at, "{\"key\":\"" KEY "\",\"op\":\"ping\"}\n", reply, sizeof reply) == 0);
    CHECK(!strcmp(reply, "{\"ok\":true,\"elf\":\"9f2c4e6a8b0d1f35\",\"pid\":0}\n"));
    CHECK(shim_last_request_ms() != 0);

    /* The wrong key, or none, gets no answer worth having, and the caller is told. */
    CHECK(raw_ask(at, "{\"key\":\"" OTHER "\",\"op\":\"status\"}\n", reply, sizeof reply) == 0);
    CHECK(!strcmp(reply, "{\"ok\":false,\"error\":\"key\"}\n") && g_refusals == 1 && g_statuses == 0);
    CHECK(raw_ask(at, "{\"op\":\"quit\"}\n", reply, sizeof reply) == 0 && g_refusals == 2 && g_quits == 0);
    CHECK(raw_ask(at, "status\n", reply, sizeof reply) == 0 && g_refusals == 3);

    /* shim_peer_ask is the helper's side of the same exchange. */
    CHECK(shim_peer_ask(at, path, "status", reply, sizeof reply) == 0 && g_statuses == 1);
    CHECK(shim_peer_parse(reply, &peer) == 0 && !strcmp(peer.state, "no_address") && !shim_peer_idle(&peer));
    CHECK(shim_peer_ask(at, missing, "status", reply, sizeof reply) == -1 && g_statuses == 1);

    CHECK(raw_ask(at, "{\"key\":\"" KEY "\",\"op\":\"config\",\"minion\":1,\"ip\":\"10.0.0.2\",\"mask\":\"255.0.0.0\",\"gateway\":\"\"}\n",
                  reply, sizeof reply) == 0);
    CHECK(!strcmp(reply, "{\"ok\":true}\n") && g_configs == 1 && g_minion == 1 && !strcmp(g_ip, "10.0.0.2"));
    CHECK(raw_ask(at, "{\"key\":\"" KEY "\",\"op\":\"reboot\"}\n", reply, sizeof reply) == 0);
    CHECK(!strcmp(reply, "{\"ok\":false,\"error\":\"bad_op\"}\n"));

    /* The helper started a daemon of its own since: its new key is the one that counts. */
    write_file(path, OTHER "\n00aa\nlarge\n");
    CHECK(raw_ask(at, "{\"key\":\"" KEY "\",\"op\":\"status\"}\n", reply, sizeof reply) == 0 && g_refusals == 4);
    CHECK(raw_ask(at, "{\"key\":\"" OTHER "\",\"op\":\"ping\"}\n", reply, sizeof reply) == 0);
    CHECK(!strcmp(reply, "{\"ok\":true,\"elf\":\"00aa\",\"pid\":0}\n"));

    CHECK(shim_peer_ask(at, path, "quit", reply, sizeof reply) == 0 && !strcmp(reply, "{\"ok\":true}\n") && g_quits == 1);
    /* The port stays until the caller let the adapter go: the helper waits for it to close. */
    CHECK(raw_ask(at, "{\"key\":\"" OTHER "\",\"op\":\"ping\"}\n", reply, sizeof reply) == 0);
    shim_stop();
    CHECK(shim_peer_ask(at, path, "status", reply, sizeof reply) == -2);
    /* And it can be taken again. */
    CHECK(shim_start(at, path, &hooks) == 0);
    shim_stop();
    unlink(path);
    rmdir(dir);
}

int main(void)
{
    key_file();
    requests();
    answers();
    takeover();
    port();
    if (failures) return 1;
    puts("usb_ethernet_shim: ok");
    return 0;
}
