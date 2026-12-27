/* SPDX-License-Identifier: GPL-3.0-or-later
 * Adapted from tom-ps5-usbnet (https://github.com/wujiezero/tom-ps5-usbnet, GPL-3.0-or-later),
 * include/forward_lwip.h, by way of PS5Upload's payload/usbnet/fwd_lwip.h.
 * lwIP's sockets, kept apart from the console's, whose names and constants differ. */
#ifndef USBNET_LWIP_IO_H
#define USBNET_LWIP_IO_H

#include <stddef.h>
#include <stdint.h>

#define LWIP_IO_TIMEOUT (-2L)

/* Connects within timeout_ms; its reads and writes then wake every tick_ms. The socket, or -1 with
 * *refused saying whether the other end answered no. `address` is in network order. */
int lwip_io_connect(uint32_t address, uint16_t port, int timeout_ms, int tick_ms, int *refused);
/* Bytes moved, 0 at the end (read), LWIP_IO_TIMEOUT when nothing moved in a tick, -1 on an error. */
long lwip_io_read(int fd, void *data, size_t length);
long lwip_io_write(int fd, const void *data, size_t length);
void lwip_io_shutdown(int fd);
void lwip_io_close(int fd, int reset);

#endif
