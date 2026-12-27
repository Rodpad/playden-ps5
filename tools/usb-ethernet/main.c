/* SPDX-License-Identifier: GPL-3.0-or-later
 * Copyright (c) 2026 Playden contributors
 * Playden's USB Ethernet daemon: drives a USB 2.5G/5G/10G adapter from user space and offers its
 * network to Playden's downloads as a SOCKS5 proxy on 127.0.0.1 (protocol.h, README.md).
 *
 * The bring-up, the link watch and their timings come from PS5Upload's payload/usbnet/main.c
 * (https://github.com/phantomptr/ps5upload), itself adapted from tom-ps5-usbnet
 * (https://github.com/wujiezero/tom-ps5-usbnet), both GPL-3.0-or-later.
 *
 * Threads: main (waiting for the adapter, bring-up, then the link watch), the USB receive threads
 * (vendor.c), lwIP's, the control thread (below), the proxy's accept thread and two per connection. */
#include "adapter.h"
#include "link.h"
#include "net.h"
#include "perf.h"
#include "protocol.h"
#include "proxy.h"
#include "shim.h"
#include "fwd.h"
#include "usbn_log.h"
#include "vendor.h"

#include <arpa/inet.h>
#include <netinet/in.h>
#include <sys/socket.h>
#include <sys/syscall.h>

#include <errno.h>
#include <fcntl.h>
#include <poll.h>
#include <pthread.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <unistd.h>

#define LINK_WAIT_MS 15000L /* for the chip's fastest rate, which a link can still reach while negotiating */
#define LINK_SETTLE_US 1000000
#define TICK_MS 250
#define LINK_POLL_MS 1000L
#define CONFIG_BYTES 2048
#define LINGER_MS 15000L /* after the adapter's run ended, for Playden to read why */
#define SLEEP_JUMP_S 10  /* the wall clock ran on while the monotonic one stood: the console slept */
#define QUIT_GRACE_MS 20000L /* a stop stuck in a USB request ends the process instead */
#define HELPER_ACTIVE_MS 10000L /* PS5Upload's helper asks every 2 s while it wants the adapter */
#define PEER_IDLE_POLLS 5       /* 2 s apart: PS5Upload's own daemon carried no transfer all that time */
#define PEER_QUIT_WAIT_MS 6000L
#define NO_ROUTER_MS 30000L /* a link without a router's address for this long: PS5Upload's own daemon serves it better */
#define ASIDE_BASE_S 90     /* after PS5Upload was given the adapter back, before it may be taken again */
#define ASIDE_MAX_S 1800

static pthread_mutex_t g_mu = PTHREAD_MUTEX_INITIALIZER;
static struct {
    const char *state;
    char detail[160];
    enum rtl_chip chip;
    int have_chip, have_lease;
    uint16_t product, version;
    struct net_lease any_lease; /* a link-local one too: PS5Upload's status names it */
    int have_any;
    long long started_ms;
    struct usbn_link link;
    struct net_lease lease;
    long long last_request_ms;
} g;
static volatile sig_atomic_t g_stop;
static const char *g_stop_why = "asked to stop";
static int g_ctl_fd = -1;

static long long mono_ms(void)
{
    struct timespec ts;

    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (long long)ts.tv_sec * 1000 + ts.tv_nsec / 1000000;
}

void usbn_net_assert(const char *what, const char *file, int line)
{
    say("lwIP assertion %s at %s:%d", what, file, line);
    checkpoint();
    _exit(3);
}

static void stop_for(const char *why)
{
    if (g_stop) return;
    g_stop_why = why;
    g_stop = 1;
}

static void on_term(int sig)
{
    (void)sig;
    g_stop = 1;
}

static void on_rest(void)
{
    stop_for("the console is going to rest");
}

static void on_fwd_down(int err)
{
    (void)err;
    on_rest();
}

static void set_state(const char *state, const char *detail)
{
    pthread_mutex_lock(&g_mu);
    g.state = state;
    snprintf(g.detail, sizeof g.detail, "%s", detail);
    pthread_mutex_unlock(&g_mu);
}

static const char *chip_name(enum rtl_chip chip)
{
    return chip == RTL_8156B ? "RTL8156B" : chip == RTL_8157 ? "RTL8157" : chip == RTL_8159 ? "RTL8159" : "";
}

/* ---- the control port ---------------------------------------------------------- */

/* ---- PS5Upload's side (shim.h) ---------------------------------------------------- */

static int g_shim_on;
/* PS5Upload gets the adapter back: its helper asked this daemon to stop, wants what only its own
 * daemon does, or cannot be answered. */
static volatile sig_atomic_t g_aside;
static const char *g_aside_why = "";
static int g_refused;

/* PS5Upload's helper is asking: it counts on this daemon for the adapter. */
static int helper_active(void)
{
    long long last = shim_last_request_ms();

    return g_shim_on && last && mono_ms() - last < HELPER_ACTIVE_MS;
}

static void stand_aside(const char *why)
{
    if (g_aside) return;
    g_aside_why = why;
    g_aside = 1;
}

/* "<when> <how often lately>": each time in a row doubles the wait, so the two programs never pass
 * the adapter back and forth. */
static void aside_read(long long *when, int *count)
{
    char text[48] = "";
    int fd = open(USBNET_ASIDE_PATH, O_RDONLY | O_NOFOLLOW);

    *when = 0;
    *count = 0;
    if (fd < 0) return;
    if (read(fd, text, sizeof text - 1) > 0 && sscanf(text, "%lld %d", when, count) != 2) *when = 0, *count = 0;
    close(fd);
    if (*count < 0 || *count > 64) *count = 64;
}

static long long aside_wait_s(int count)
{
    long long wait = ASIDE_BASE_S;

    while (--count > 0 && wait < ASIDE_MAX_S) wait *= 2;
    return wait < ASIDE_MAX_S ? wait : ASIDE_MAX_S;
}

/* Seconds until the adapter may be taken where PS5Upload may want it. */
static long long aside_left_s(void)
{
    long long when, now = (long long)time(NULL), left;
    int count;

    aside_read(&when, &count);
    if (!count || now < when) return 0; /* the clock was set back: no wait can be told */
    left = when + aside_wait_s(count) - now;
    return left > 0 ? left : 0;
}

static void aside_note(void)
{
    long long when, now = (long long)time(NULL);
    char text[48];
    int count, fd, n;

    aside_read(&when, &count);
    if (!count || now < when || now - when > 2 * aside_wait_s(count)) count = 0;
    n = snprintf(text, sizeof text, "%lld %d\n", now, count + 1);
    fd = open(USBNET_ASIDE_PATH, O_WRONLY | O_CREAT | O_TRUNC | O_NOFOLLOW, 0666);
    if (fd < 0) return;
    if (n > 0 && write(fd, text, (size_t)n) != n) say("the wait before the adapter is taken again was not noted");
    close(fd);
}

static const char *chip_name(enum rtl_chip chip);

/* Called from the shim's thread. Playden's state names are PS5Upload's, but for the ones its helper
 * takes for an adapter it must never try again ("none", "unsupported"): it gets the adapter back
 * instead, and judges for itself. */
static void shim_status(struct shim_status *out)
{
    static struct net_lease lease;
    struct net_counts counts;
    const char *state;

    net_counts(&counts);
    fwd_get_status(out->fwd);
    pthread_mutex_lock(&g_mu);
    state = g.state;
    if (strcmp(state, USBNET_ST_READY) && strcmp(state, USBNET_ST_NO_LINK) && strcmp(state, USBNET_ST_NO_ADDRESS) &&
        strcmp(state, USBNET_ST_FAILED))
        state = USBNET_ST_STARTING;
    lease = g.any_lease;
    out->state = state;
    out->why = "";
    out->chip = g.have_chip ? chip_name(g.chip) : "";
    out->product = g.product;
    out->version = g.version;
    out->max_mbps = !g.have_chip ? 0 : g.chip == RTL_8159 ? 10000 : g.chip == RTL_8157 ? 5000 : 2500;
    out->link_mbps = g.link.up ? g.link.mbps : 0;
    out->ip = g.have_any ? lease.ip : "";
    out->mask = g.have_any ? lease.mask : "";
    out->gateway = g.have_any ? lease.gateway : "";
    out->source = g.have_any && lease.source ? lease.source : "";
    out->lease_s = g.have_any ? lease.lease_seconds : 0;
    out->uptime_s = (mono_ms() - g.started_ms) / 1000;
    pthread_mutex_unlock(&g_mu);
    out->rx_frames = counts.rx_frames;
    out->tx_frames = counts.tx_frames;
    out->rx_bytes = counts.rx_bytes;
    out->tx_bytes = counts.tx_bytes;
    out->rx_drops = counts.rx_drops;
    out->rx_kib = vnd_rx_kib();
    out->rx_buffers = vnd_rx_buffers();
    g_refused = 0;
}

static void shim_config(int minion, const char *ip, const char *mask, const char *gateway)
{
    (void)mask;
    (void)gateway;
    fwd_set_minion(minion);
    /* An address set by hand is for a cable straight to a computer, which no download can use. */
    if (ip[0]) stand_aside("PS5Upload sets the adapter's address itself");
}

static void shim_quit(void)
{
    stand_aside("PS5Upload asked for the adapter");
}

static void shim_refused(void)
{
    if (++g_refused >= 3) stand_aside("PS5Upload's helper cannot be answered");
}

static void on_rest(void);

static int shim_on(void)
{
    static const struct shim_hooks hooks = {shim_status, shim_config, shim_quit, shim_refused, on_rest};
    struct shim_key key;
    int ok = shim_key_load_from(USBNET_PS5UPLOAD_KEY_PATH, &key) == 0;

    memset(&key, 0, sizeof key);
    /* Without its key the helper could not be answered, and it starts no daemon of its own while
     * something it cannot name holds the port. */
    if (!ok || shim_start(USBNET_PS5UPLOAD_PORT, USBNET_PS5UPLOAD_KEY_PATH, &hooks) != 0) return -1;
    g_shim_on = 1;
    say("answering PS5Upload's helper too");
    return 0;
}

/* The port closed, which PS5Upload's helper waits for before it starts its own daemon: only once
 * the adapter was let go. */
static void shim_off(void)
{
    int counted = helper_active() || g_aside;

    if (!g_shim_on) return;
    if (counted) aside_note();
    shim_stop();
    g_shim_on = 0;
    if (g_aside) say("PS5Upload has the adapter back: %s", g_aside_why);
}

static int status_text(char *out, size_t cap)
{
    struct proxy_status proxy;
    uint32_t id;
    int n, shared = helper_active();

    proxy_get_status(&proxy);
    pthread_mutex_lock(&g_mu);
    id = g.product ? 0x0bdau << 16 | g.product : adapter_other();
    n = snprintf(out, cap,
                 "protocol=%d\nstate=%s\ndetail=%s\nchip=%s\nusb_id=%04x:%04x\nlink_mbps=%u\nip=%s\nlinks=%u\nrx_bytes=%llu\nshared=%d\nend=1\n",
                 USBNET_PROTOCOL, g.state, g.detail, g.have_chip ? chip_name(g.chip) : "", (unsigned)(id >> 16),
                 (unsigned)(id & 0xffff), g.link.up ? g.link.mbps : 0, g.have_lease ? g.lease.ip : "", proxy.links,
                 (unsigned long long)proxy.rx_bytes, shared);
    pthread_mutex_unlock(&g_mu);
    return n > 0 && (size_t)n < cap ? n : 0;
}

static void handle(int fd)
{
    char line[32], out[640];
    size_t have = 0;
    int n = 0;

    while (have < sizeof line - 1 && !memchr(line, '\n', have)) {
        ssize_t got = recv(fd, line + have, sizeof line - 1 - have, 0);

        if (got < 0 && errno == EINTR) continue;
        if (got <= 0) return;
        have += (size_t)got;
    }
    line[have] = '\0';
    if (!strncmp(line, "status\n", 7)) {
        pthread_mutex_lock(&g_mu);
        g.last_request_ms = mono_ms();
        pthread_mutex_unlock(&g_mu);
        n = status_text(out, sizeof out);
    } else if (!strncmp(line, "quit\n", 5)) {
        /* PS5Upload still counts on the adapter: it is served until its helper stops asking. */
        if (helper_active()) say("Playden asked to stop; PS5Upload is still served");
        else stop_for("asked to stop");
        n = snprintf(out, sizeof out, "end=1\n");
    }
    if (n > 0) (void)send(fd, out, (size_t)n, 0);
}

static void *ctl_main(void *unused)
{
    long long stopping_since = 0;

    (void)unused;
    for (;;) {
        struct pollfd p = {g_ctl_fd, POLLIN, 0};
        struct timeval to = {2, 0};
        int fd, on = 1;

        if (g_stop && !stopping_since) stopping_since = mono_ms();
        if (stopping_since && mono_ms() - stopping_since > QUIT_GRACE_MS) {
            say("the stop did not finish: exit");
            checkpoint();
            _exit(4);
        }
        if (poll(&p, 1, 500) <= 0) continue;
        fd = accept(g_ctl_fd, NULL, NULL);
        if (fd < 0) {
            if (errno == 163) on_rest();
            usleep(50000);
            continue;
        }
        setsockopt(fd, SOL_SOCKET, SO_SNDTIMEO, &to, sizeof to);
        setsockopt(fd, SOL_SOCKET, SO_RCVTIMEO, &to, sizeof to);
#ifdef SO_NOSIGPIPE
        setsockopt(fd, SOL_SOCKET, SO_NOSIGPIPE, &on, sizeof on);
#endif
        (void)on;
        handle(fd);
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

static int ctl_start(void)
{
    struct sockaddr_in a = loopback(USBNET_CONTROL_PORT);
    pthread_t t;
    pthread_attr_t attr;
    int on = 1, rc;

    g_ctl_fd = socket(AF_INET, SOCK_STREAM, 0);
    if (g_ctl_fd < 0) return -1;
    setsockopt(g_ctl_fd, SOL_SOCKET, SO_REUSEADDR, &on, sizeof on);
    if (bind(g_ctl_fd, (struct sockaddr *)&a, sizeof a) != 0 || listen(g_ctl_fd, 8) != 0) return -1;
    pthread_attr_init(&attr);
    pthread_attr_setstacksize(&attr, 256 * 1024);
    pthread_attr_setdetachstate(&attr, PTHREAD_CREATE_DETACHED);
    rc = pthread_create(&t, &attr, ctl_main, NULL);
    pthread_attr_destroy(&attr);
    return rc ? -1 : 0;
}

/* PS5Upload's own adapter daemon answers on its port: the adapter is its for now. */
static int ps5upload_has_it(void)
{
    struct sockaddr_in a = loopback(USBNET_PS5UPLOAD_PORT);
    int fd = socket(AF_INET, SOCK_STREAM, 0), taken;

    if (fd < 0) {
        if (errno == 163) on_rest();
        return 0;
    }
    taken = connect(fd, (struct sockaddr *)&a, sizeof a) == 0;
    close(fd);
    return taken;
}

static int g_yielded;

/* Nobody asks any more: not Playden, and not PS5Upload's helper. */
static int silent(void)
{
    long long now = mono_ms(), helper = g_shim_on ? shim_last_request_ms() : 0;
    int result;

    pthread_mutex_lock(&g_mu);
    result = now - g.last_request_ms > USBNET_SILENT_S * 1000LL;
    pthread_mutex_unlock(&g_mu);
    return result && (!helper || now - helper > USBNET_SILENT_S * 1000LL);
}

/* What PS5Upload's own daemon says of itself: 0 with *idle set, -2 when nothing listens. */
static int peer_look(int *idle)
{
    static char reply[16 * 1024];
    static struct shim_peer before;
    struct shim_peer peer;
    int rc = shim_peer_ask(USBNET_PS5UPLOAD_PORT, USBNET_PS5UPLOAD_KEY_PATH, "status", reply, sizeof reply);

    if (rc != 0 || shim_peer_parse(reply, &peer) != 0) memset(&peer, 0, sizeof peer);
    /* Against the look before: the first one of a quiet stretch never counts. */
    *idle = shim_peer_quiet(&before, &peer);
    before = peer;
    return rc;
}

/* PS5Upload's own daemon, idle, is asked to stop as its helper would ask it. 0 once its port closed. */
static int peer_retire(void)
{
    static char reply[256];
    long long until = mono_ms() + PEER_QUIT_WAIT_MS;

    say("PS5Upload's adapter daemon carries no transfer: asking it to stop, to serve both");
    if (shim_peer_ask(USBNET_PS5UPLOAD_PORT, USBNET_PS5UPLOAD_KEY_PATH, "quit", reply, sizeof reply) != 0) return -1;
    while (mono_ms() < until && !g_stop) {
        usleep(100000);
        if (!ps5upload_has_it()) return 0;
    }
    return -1;
}

/* ---- the adapter ------------------------------------------------------------------- */

/* Before each look at the USB bus. */
static int keep_looking(void)
{
    static int looked;
    int named = 0, idle_polls = 0;

    /* Until the adapter is free: PS5Upload's own daemon has it, or was just given it back. */
    while (!g_shim_on) {
        int idle = 0, rc;

        if (silent()) stop_for("no word from Playden");
        if (g_stop) return 0;
        rc = peer_look(&idle);
        if (rc == -2) {
            struct shim_key key;
            int has_key = shim_key_load_from(USBNET_PS5UPLOAD_KEY_PATH, &key) == 0;

            memset(&key, 0, sizeof key);
            /* No PS5Upload on this console, as far as can be told: the adapter is Playden's alone,
             * and PS5Upload's daemon takes it if it ever starts (run_network). */
            if (!has_key) break;
            if (aside_left_s() == 0 && shim_on() == 0) break;
        } else if (idle && aside_left_s() == 0) {
            /* A transfer that starts now still finds a daemon: this one, some seconds later. */
            if (++idle_polls >= PEER_IDLE_POLLS && peer_retire() == 0 && shim_on() == 0) break;
            if (idle_polls >= PEER_IDLE_POLLS) idle_polls = 0;
        } else {
            idle_polls = 0;
        }
        /* Which adapter it has, for Playden to name: read once, without touching it again. */
        if (!named) {
            uint16_t product = adapter_present();

            named = 1;
            pthread_mutex_lock(&g_mu);
            g.product = product;
            pthread_mutex_unlock(&g_mu);
        }
        set_state(USBNET_ST_BUSY, "");
        sleep(2);
    }
    if (silent()) stop_for("no word from Playden or PS5Upload");
    if (g_stop || g_aside) return 0;
    /* "none" only once the bus was looked at: Playden takes it for a daemon that runs well. */
    if (looked) set_state(adapter_other() ? USBNET_ST_UNSUPPORTED : USBNET_ST_NONE, "");
    looked = 1;
    return 1;
}

static int stopping(void)
{
    return g_stop || g_aside || vnd_gone();
}

/* Waits for the chip's fastest rate, which a link that comes up slower can still reach while
 * negotiating. */
static int wait_for_link(void)
{
    long long started = mono_ms();
    int up = 0;

    while (mono_ms() - started < LINK_WAIT_MS && !stopping()) {
        uint16_t status = vnd_regs_phy_status();

        if (rtl_phy_link(status)) {
            up = 1;
            if (rtl_phy_mbps(status) >= vnd_regs_max_mbps()) break;
        }
        usleep(100000);
    }
    return up ? 0 : -1;
}

/* Once a second: the PHY, the address, the state, and whether the proxy takes connections. */
static void watch(long long now, char ip[16])
{
    static long long no_router_since;
    static char served[16];
    struct net_lease lease;
    const char *state;
    uint16_t status = 0;
    int have, any, serve, ok = vnd_regs_read_phy(&status) == 0, changed;

    pthread_mutex_lock(&g_mu);
    changed = usbn_link_phy(&g.link, ok, status);
    pthread_mutex_unlock(&g_mu);
    if (changed == 1) {
        say("link %s, %u Mbit/s", g.link.up ? "up" : "down", g.link.mbps);
        if (g.link.up && vnd_regs_enabled() == 0) say("the MAC is no longer enabled: the chip reset itself, replug the adapter");
        vnd_regs_mark_link(g.link.up);
        net_link(g.link.up);
        checkpoint();
    } else if (changed == 2) {
        say("link now %u Mbit/s", g.link.mbps);
    }
    any = have = net_address(&lease) == 0;
    /* An address lwIP gave itself reaches nothing on the internet. */
    if (have && !strcmp(lease.source, "link-local")) have = 0;
    pthread_mutex_lock(&g_mu);
    state = usbn_link_state(&g.link, have, now);
    g.lease = lease;
    g.have_lease = have;
    g.any_lease = lease;
    g.have_any = any;
    g.state = state;
    pthread_mutex_unlock(&g_mu);
    proxy_set_open(!strcmp(state, USBNET_ST_READY));
    /* PS5Upload's ports, on the adapter's address, only while its helper asks. */
    serve = have && helper_active();
    if (served[0] && (!serve || strcmp(lease.ip, served))) {
        fwd_stop();
        served[0] = '\0';
    }
    if (serve && !served[0]) {
        if (fwd_start(lease.ip) == 0) snprintf(served, sizeof served, "%s", lease.ip);
        else say("PS5Upload's ports could not be opened on the adapter");
    }
    /* A link and no router: a cable straight to a computer, which PS5Upload's own daemon serves. */
    if (g.link.up && !have && helper_active()) {
        if (!no_router_since) no_router_since = now;
        if (now - no_router_since > NO_ROUTER_MS) stand_aside("no router answers on the adapter");
    } else {
        no_router_since = 0;
    }
    if (have && strcmp(lease.ip, ip)) {
        say("address %s from %s", lease.ip, lease.source);
        snprintf(ip, 16, "%s", lease.ip);
        checkpoint();
    }
}

static void run_network(void)
{
    static const struct vnd_settings joining = {8, 1, 16 * 1024};
    struct vnd_settings serving = {0, 1, g.chip == RTL_8159 ? VND_TX_BYTES : VND_LINUX_TX_BYTES};
    char ip[16] = "";
    long long last_poll = 0, wall = (long long)time(NULL), mono = mono_ms();

    vnd_configure(&joining);
    if (wait_for_link() == 0) {
        uint16_t status = vnd_regs_phy_status();

        pthread_mutex_lock(&g_mu);
        usbn_link_phy(&g.link, 1, status);
        pthread_mutex_unlock(&g_mu);
        vnd_regs_mark_link(1);
        net_link(1);
        usleep(LINK_SETTLE_US);
        say("link up, %u Mbit/s", g.link.mbps);
    } else {
        say("no Ethernet link yet");
    }
    if (vnd_regs_open_filter() != 0) {
        say("the packet filter could not be set");
        set_state(USBNET_ST_FAILED, "The adapter's packet filter could not be set.");
        return;
    }
    if (net_up("", "", "") != 0) say("DHCP did not start");
    serving.rx_depth = vnd_rx_serving_depth();
    vnd_configure(&serving);
    if (proxy_start(USBNET_PROXY_PORT) < 0) {
        say("proxy port %d could not listen, errno %d", USBNET_PROXY_PORT, errno);
        set_state(USBNET_ST_FAILED, "The download port could not be opened.");
        net_stop();
        return;
    }
    set_state(USBNET_ST_NO_ADDRESS, "");
    checkpoint();
    while (!stopping()) {
        long long now = mono_ms(), w = (long long)time(NULL);

        if ((w - wall) - (now - mono) / 1000 > SLEEP_JUMP_S) stop_for("the console slept with the adapter running");
        wall = w;
        mono = now;
        if (now - last_poll >= LINK_POLL_MS) {
            last_poll = now;
            watch(now, ip);
        }
        perf_tick(now);
        if (silent()) stop_for("no word from Playden or PS5Upload");
        /* PS5Upload's own adapter daemon was started, by a helper this one could not answer: the
         * adapter is its from here. */
        if (!g_shim_on && ps5upload_has_it()) {
            g_yielded = 1;
            break;
        }
        usleep(TICK_MS * 1000);
    }
    say("serving ended: %s", g_yielded ? "PS5Upload takes the adapter" : g_aside ? g_aside_why : vnd_gone() ? "the adapter was lost" : g_stop_why);
    set_state(g_yielded || g_aside ? USBNET_ST_BUSY : USBNET_ST_STOPPING, "");
    checkpoint();
    proxy_set_open(0);
    proxy_stop();
    fwd_stop();
    net_stop();
}

/* The one configuration whose only interface is the vendor's. */
static int find_vendor(struct adapter *a, unsigned *bulk_in, unsigned *bulk_out)
{
    static uint8_t config[CONFIG_BYTES];
    int index;

    for (index = 0; index < 8; index++) {
        struct rtl_usb_interface iface;
        int len = adapter_read_config(a, index, config, sizeof config);

        if (len <= 0) continue;
        if (rtl_parse_config(config, (size_t)len, 0, 0, &iface) == 0 && iface.class_code == 0xff) {
            *bulk_in = iface.bulk_in;
            *bulk_out = iface.bulk_out;
            return index;
        }
    }
    return -1;
}

static void run(struct adapter *a)
{
    static const struct vnd_hooks hooks = {net_frames};
    static const struct link_ops link = {vnd_tx_reserve, vnd_tx_commit};
    struct rtl_usb_device device = {0x0bda, a->product, 0, 0, 0};
    uint8_t mac[6];
    unsigned bulk_in = 0, bulk_out = 0;
    enum rtl_chip chip;
    uint16_t version;
    int vendor, vendor_set, rx_kib;

    pthread_mutex_lock(&g_mu);
    g.product = a->product;
    pthread_mutex_unlock(&g_mu);
    set_state(USBNET_ST_STARTING, "");
    checkpoint();
    version = vnd_regs_read_version(a->fd);
    pthread_mutex_lock(&g_mu);
    g.version = version;
    pthread_mutex_unlock(&g_mu);
    if (rtl_identify_target(&device, version, &chip) != 0) {
        const char *found = rtl_version_chip(version);
        char why[128];

        snprintf(why, sizeof why, "This one is %s%s, version 0x%04x.", found ? "an " : "an unknown chip", found ? found : "", version);
        say("chip version %#06x on 0bda:%04x is not supported", version, a->product);
        set_state(USBNET_ST_UNSUPPORTED, why);
        a->unusable = 1;
        return;
    }
    pthread_mutex_lock(&g_mu);
    g.chip = chip;
    g.have_chip = 1;
    pthread_mutex_unlock(&g_mu);
    say("chip %s, version %#06x", chip_name(chip), version);
    vendor = find_vendor(a, &bulk_in, &bulk_out);
    if (vendor < 0) {
        say("this adapter has no vendor configuration");
        set_state(USBNET_ST_UNSUPPORTED, "It has no configuration Playden can drive.");
        a->unusable = 1;
        return;
    }
    if (adapter_read_mac(a, mac) != 0) {
        set_state(USBNET_ST_FAILED, "Its hardware address could not be read.");
        return;
    }
    vendor_set = adapter_select_config(a, vendor) == 0;
    /* Every run PS5Upload's reference did on a console went through the ECM configuration once; a
     * failure there costs nothing. */
    if (vendor_set && a->ecm_index >= 0) (void)adapter_pass_through_ecm(a);
    if (!vendor_set || adapter_select_config(a, vendor) != 0) {
        set_state(USBNET_ST_FAILED, "It did not switch to the mode Playden drives.");
        return;
    }
    a->data_iface = 0;
    if (adapter_driver_active(a)) {
        say("a kernel driver has the adapter: stopping");
        set_state(USBNET_ST_UNSUPPORTED, "The PS5's own system is using it.");
        a->unusable = 1;
        return;
    }
    vnd_regs_attach(a->fd, chip, version);
    rx_kib = vnd_auto_rx_kib(chip, 0, 0, 0);
    vnd_set_rx(rx_kib, VND_RX_PIPELINED);
    vnd_regs_want_rx_kib(rx_kib);
    checkpoint();
    if (vnd_regs_bring_up(mac) != 0) {
        say("chip bring-up failed");
        set_state(USBNET_ST_FAILED, "It did not start. Unplug it and plug it back in.");
        return;
    }
    if (vnd_open(a->fd, chip, bulk_in, bulk_out, &hooks) == 0) {
        /* A console that did not take the larger receive transfers: the chip's own size again. */
        if (rx_kib && vnd_rx_kib() != rx_kib && vnd_regs_set_rx_kib(0) != 0) say("the chip's early size was not put back");
        say("receive: %d transfers of %d KiB", vnd_rx_buffers(), vnd_rx_kib());
        vnd_set_large(0, MAX_FRAME);
        net_set_mtu(1500, MAX_FRAME); /* the internet's */
        if (net_start(mac, &link) != 0) {
            say("the network stack did not start: errno %d", errno);
            set_state(USBNET_ST_FAILED, "There isn't enough memory for its network.");
        } else if (vnd_start() == 0) {
            run_network();
        } else {
            set_state(USBNET_ST_FAILED, "Its receive thread did not start.");
        }
    } else {
        set_state(USBNET_ST_FAILED, "Its USB transfers could not be opened.");
    }
    memset(mac, 0, sizeof mac);
    /* PS5Upload is bringing the chip up by now: it is not stopped under it. */
    if (g_yielded) a->yielded = 1;
    else vnd_regs_stop();
    vnd_close();
}

int main(void)
{
    struct sigaction sa;
    long long ended;
    int fd, ran_out = 0;

#ifdef SYS_thr_set_name
    (void)syscall(SYS_thr_set_name, -1, USBNET_NAME);
#endif
    signal(SIGPIPE, SIG_IGN);
    memset(&sa, 0, sizeof sa);
    sa.sa_handler = on_term;
    sigemptyset(&sa.sa_mask);
    sigaction(SIGTERM, &sa, NULL);
    /* The payload loader hands its connection over as stdio: let it go. */
    fd = open("/dev/null", O_RDWR);
    if (fd >= 0) {
        dup2(fd, STDIN_FILENO);
        dup2(fd, STDOUT_FILENO);
        dup2(fd, STDERR_FILENO);
        if (fd > STDERR_FILENO) close(fd);
    }
    g.state = USBNET_ST_STARTING;
    g.last_request_ms = g.started_ms = mono_ms();
    if (ctl_start() != 0) return 1; /* another one runs */
    usbn_log_open();
    proxy_set_down_hook(on_rest);
    fwd_set_down_hook(on_fwd_down);
    checkpoint();
    (void)adapter_main(run, keep_looking);
    /* Whatever ended the run, PS5Upload's helper finds its port free and starts its own daemon. */
    if (g_shim_on && !g_stop && !g_aside) {
        stand_aside("the adapter's run ended");
        ran_out = 1;
    }
    shim_off();
    if (g_aside && !ran_out) set_state(USBNET_ST_BUSY, "");
    else if (!g_yielded && (adapter_gone || vnd_gone())) set_state(USBNET_ST_FAILED, "It stopped answering. Unplug it and plug it back in.");
    say("adapter run over: %s %s", g.state, g.detail);
    checkpoint();
    ended = mono_ms();
    while (!g_stop && mono_ms() - ended < LINGER_MS) usleep(100000);
    say("exit: %s", g_stop ? g_stop_why : "the adapter's run ended");
    checkpoint();
    return 0;
}
