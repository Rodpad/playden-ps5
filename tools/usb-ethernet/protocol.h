// protocol.h - What Playden and its USB Ethernet daemon agree on.
// Copyright (c) 2026 Playden contributors
// SPDX-License-Identifier: GPL-3.0-or-later
//
// The daemon (tools/usb-ethernet, usb-ethernet.elf in Playden's title) drives a USB Ethernet adapter the console's
// system has no driver for, with its own TCP/IP stack. Playden sends it to the payload loader while the setting is on
// (platform/ps5/usb_ethernet.h) and downloads through its SOCKS5 proxy. Both ports are on 127.0.0.1 only.
//
// Control port: one request per connection, one line, "status" or "quit". The answer to status is "key=value" lines:
//   protocol=1
//   state=<USBNET_ST_*>
//   detail=<text or empty>        why, for failed and unsupported
//   chip=RTL8157
//   usb_id=0bda:8157              the adapter's, or the one that isn't supported
//   link_mbps=5000
//   ip=192.168.1.40
//   links=4                       download connections open now
//   rx_bytes=123456
//   end=1                         the answer is whole
// quit is answered with "end=1". Nothing here is a secret, and any program on the console can ask: the proxy gives it
// no more network than the console's own.
//
// "shared=1" in the status: PS5Upload's helper is being answered too.
//
// Read by C (the daemon) and C++ (Playden).
#ifndef PLAYDEN_USB_ETHERNET_PROTOCOL_H
#define PLAYDEN_USB_ETHERNET_PROTOCOL_H

#define USBNET_PROTOCOL 1
// Next to PS5Upload's own ports (9180 to 9187), so both can run.
#define USBNET_CONTROL_PORT 9191
#define USBNET_PROXY_PORT 9192
// PS5Upload's adapter daemon listens here while it has the adapter: only one program can drive it. So that both can
// use one adapter, Playden's daemon answers PS5Upload's helper on this port in that daemon's place (shim.h) and joins
// connections that arrive on the adapter for PS5Upload's ports to the same ports on 127.0.0.1 (fwd.h).
#define USBNET_PS5UPLOAD_PORT 9185
#define USBNET_PS5UPLOAD_KEY_PATH "/data/ps5upload/usbnet/daemon.key"
#define USBNET_AVA1_PORT 9120
#define USBNET_MINION_PORT 9180
#define USBNET_RELAY_PORT 9186
#define USBNET_PROXY_LINE_MAX 108

#define USBNET_NAME "playden-usbnet"
#define USBNET_LOG_DIR "/data/playden/logs"
#define USBNET_LOG_PATH USBNET_LOG_DIR "/usb-ethernet.log"
// When this daemon last let PS5Upload have the adapter back, so that it is not taken again at once.
#define USBNET_ASIDE_PATH USBNET_LOG_DIR "/usb-ethernet-aside"

// Playden asks for the status every few seconds. A daemon nobody asked for this long stops: Playden was closed.
#define USBNET_SILENT_S 45

#define USBNET_ST_NONE "none"                // no supported adapter plugged in; still looking
#define USBNET_ST_BUSY "busy"                // PS5Upload has the adapter
#define USBNET_ST_STARTING "starting"        // bringing the adapter up
#define USBNET_ST_NO_LINK "no_link"          // no cable, or nothing at the other end
#define USBNET_ST_NO_ADDRESS "no_address"    // a link, waiting for an address from the router
#define USBNET_ST_READY "ready"              // the proxy takes connections
#define USBNET_ST_STOPPING "stopping"
#define USBNET_ST_FAILED "failed"            // bring-up failed or the adapter was lost; detail says
#define USBNET_ST_UNSUPPORTED "unsupported"  // an adapter this can't drive

#endif
