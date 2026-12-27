/* SPDX-License-Identifier: GPL-3.0-or-later
 * Copyright (c) 2026 Playden contributors
 * PS5Upload's side of a shared adapter. Only one program can drive the adapter, and PS5Upload's
 * helper starts its own daemon (ps5u-usbnet) for it. So that Playden's downloads and PS5Upload's
 * transfers can use one adapter with nothing changed in PS5Upload, this daemon answers the helper
 * on that daemon's control port, in its protocol (PS5Upload's payload/include/usbnet_proto.h: one
 * JSON object and a newline each way, every request carrying the key the helper wrote to its key
 * file), and fwd.c serves PS5Upload's ports on the adapter. A helper that finds its port answered
 * with its key and its build's id keeps that daemon and starts none of its own.
 *
 * When PS5Upload's own daemon already has the adapter, it is asked to stop (with the helper's key,
 * as the helper does) only while it is ready and carries no transfer; its helper then finds this
 * one. A helper this cannot answer (no key file, another key) makes this daemon let go of the
 * adapter, so PS5Upload is never left without it. */
#ifndef USBNET_SHIM_H
#define USBNET_SHIM_H

#include "fwd.h"

#include <stddef.h>
#include <stdint.h>

#define SHIM_KEY_HEX 64

/* The helper's key file: the key, its build's id, and what it asked of that run. */
struct shim_key {
    char key[SHIM_KEY_HEX + 1];
    char elf[33];
    int large;      /* "large" was among the words */
    char words[48]; /* the others, as the helper wrote them */
};
/* 0, or -1 when `text` is not a key file. Pure. */
int shim_key_parse(const char *text, struct shim_key *out);
int shim_key_load_from(const char *path, struct shim_key *out);

struct shim_request {
    char key[SHIM_KEY_HEX + 2];
    char op[16];
    int minion;
    char ip[16], mask[16], gateway[16];
};
/* 0, or -1 when it is not a request (config: its fields are missing or too long). Pure. */
int shim_request_parse(const char *json, struct shim_request *out);
/* Whether two keys are the same, in time that does not depend on where they differ. */
int shim_key_same(const char *a, const char *b);

struct shim_status {
    const char *state, *why, *chip; /* PS5Upload's state names */
    unsigned product, version, max_mbps, link_mbps;
    const char *ip, *mask, *gateway, *source;
    unsigned long lease_s;
    long long uptime_s;
    unsigned link_changes;
    unsigned long long rx_frames, tx_frames, rx_bytes, tx_bytes, rx_drops;
    int rx_kib, rx_buffers;
    struct fwd_status fwd[FWD_RULES];
};
/* The answers, each one line: the length, or 0 when it does not fit. Pure. */
size_t shim_ping_json(char *out, size_t cap, const struct shim_key *key);
size_t shim_status_json(char *out, size_t cap, const struct shim_key *key, const struct shim_status *status);

/* What PS5Upload's own daemon says of itself. */
struct shim_peer {
    int ok;
    char state[16], source[12];
    unsigned links;       /* connections it carries now, on all its ports */
    unsigned other_links; /* those not on PS5Upload's main port: a relay or Minion in use */
    unsigned long long bytes; /* carried so far, on all its ports */
};
/* 0, or -1 when it is not a status. Pure. */
int shim_peer_parse(const char *json, struct shim_peer *out);
/* Whether the adapter could be taken from it at all: ready, on an address from a router. */
int shim_peer_idle(const struct shim_peer *peer);
/* Whether nothing but an open desktop app used it between two looks: PS5Upload's app keeps one
 * connection and sends a few bytes every 2 s on it, which is not a transfer. No connection was
 * added, none is on another port, and fewer than SHIM_QUIET_BYTES moved. */
#define SHIM_QUIET_BYTES (16u * 1024u)
int shim_peer_quiet(const struct shim_peer *before, const struct shim_peer *now);

struct shim_hooks {
    void (*status)(struct shim_status *out);
    void (*config)(int minion, const char *ip, const char *mask, const char *gateway);
    void (*quit)(void);
    /* A request that could not be answered: its key is not the key file's, or there is none. */
    void (*refused)(void);
    void (*rest)(void); /* the console's sockets say it is going to rest */
};
/* Answers on 127.0.0.1:port until shim_stop. -1 when the port is taken. */
int shim_start(uint16_t port, const char *key_path, const struct shim_hooks *hooks);
void shim_stop(void);
/* Milliseconds (CLOCK_MONOTONIC) of the last request that was answered, 0 before one. */
long long shim_last_request_ms(void);

/* One request to PS5Upload's own daemon, with the key file's key: 0 and its answer, -2 when nothing
 * listens there, -1 otherwise (no key file among it). */
int shim_peer_ask(uint16_t port, const char *key_path, const char *op, char *reply, size_t cap);

#endif
