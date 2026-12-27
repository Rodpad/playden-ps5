/* SPDX-License-Identifier: GPL-3.0-or-later
 * Copyright (c) 2026 Playden contributors
 * The way out through the adapter: a SOCKS5 proxy (RFC 1928) on 127.0.0.1 whose far side is this
 * daemon's lwIP, so what Playden's curl asks for leaves on the adapter. Only CONNECT, no
 * authentication, IPv4 addresses only (Playden resolves names itself). The splice between the two
 * sockets follows tom-ps5-usbnet's src/forward.c, as adapted in PS5Upload's payload/usbnet/fwd.c. */
#ifndef USBNET_PROXY_H
#define USBNET_PROXY_H

#include <stddef.h>
#include <stdint.h>

struct proxy_status {
    unsigned links;    /* connections open now */
    uint64_t rx_bytes; /* from the network */
};

/* Listens on 127.0.0.1:port (0: any; the port listened on is returned) until proxy_stop. -1 on failure. */
int proxy_start(uint16_t port);
/* While closed (the start), every connection is refused, and open ones are cut: the adapter has no
 * link or no address, and curl then falls back to the console's network at once. */
void proxy_set_open(int open);
/* Stops listening, cuts what is open and waits a few seconds for it to end. */
void proxy_stop(void);
void proxy_get_status(struct proxy_status *out);
/* Called when a kernel socket fails with the errno the console gives while it goes to rest. */
void proxy_set_down_hook(void (*hook)(void));

/* The SOCKS5 messages, pure (tests). Each looks at the `n` bytes received so far and returns how
 * many bytes the whole message has, 0 when more are needed, or -1 when it is not one. */
int socks_greeting(const uint8_t *in, size_t n, int *no_auth);
/* *reply: 0, or the SOCKS5 error to answer (7: not CONNECT, 8: not an IPv4 address). `address` is
 * in network order. */
int socks_request(const uint8_t *in, size_t n, uint32_t *address, uint16_t *port, uint8_t *reply);

#endif
