# usb-ethernet: third-party code and credits

The USB Ethernet daemon is part of Playden (GPL-3.0-or-later, see ../../LICENSE). It is experimental. It builds on:

## PS5Upload — GPL-3.0

https://github.com/phantomptr/ps5upload (`payload/usbnet`, ps5u-usbnet). The adapter driver, the lwIP port and the link
bring-up are its files, taken with their headers, which name each file's origin. Changed here: finding the adapter
(`adapter.c`: no time limit, and adapters that can't be driven are named), the lwIP options (`lwipopts.h`: a larger
receive window and pool, for downloads) and the log (`usbn_log.c`: Playden's log folder). `fwd.c` and `fwd_lwip.c`
are its forwarding of PS5Upload's own ports, unchanged but for an include. `main.c`, `proxy.c`, `lwip_io.c`, `shim.c`
and `protocol.h` are Playden's: besides joining connections that come in on the adapter to PS5Upload, as its daemon
does, this one carries Playden's downloads out through it, and answers PS5Upload's helper in its daemon's protocol
(`shim.c`, written from PS5Upload's `payload/include/usbnet_proto.h`) so that both programs can use one adapter.

## tom-ps5-usbnet — GPL-3.0-or-later

https://github.com/wujiezero/tom-ps5-usbnet (wujiezero, and the testers it thanks). PS5Upload's driver is adapted from
it, file by file:

| Here | From |
|---|---|
| `adapter.c`, `adapter.h` | `src/adapter.c`, `include/adapter.h` (finding the adapter, configurations, ECM pass-through) |
| `vendor.c`, `vendor.h`, `vendor_regs.c` | `src/vendor.c`, `include/vendor.h`, `src/vendor_regs.c` (bulk transfers, the chip bring-up after Linux `r8152`) |
| `rtl.c`, `rtl.h`, `ncm.c`, `ncm.h`, `frame.h` | the same names (descriptor and aggregate codecs) |
| `net.c`, `net.h` | `src/net.c`, `include/net.h` (lwIP on the bulk link) |
| `proxy.c`, `lwip_io.c`, `lwip_io.h` | `src/forward.c`, `src/forward_lwip.c`, `include/forward_lwip.h` (joining an lwIP connection to one on 127.0.0.1) |
| `sys_arch.c`, `arch/cc.h`, `arch/sys_arch.h` | `port/` (lwIP on pthreads) |
| `lwipopts.h`, `link.c`, `main.c` | values and logic from `include/lwipopts.h` and `src/main.c` |

tom-ps5-usbnet in turn credits the Linux `r8152` driver (GPL-2.0) as the reference for the chip's initialization
sequence; the register tables follow it.

## lwIP — BSD-3-Clause

https://savannah.nongnu.org/projects/lwip/ (Adam Dunkels and contributors). The git submodule `../../third_party/lwip`
(COPYING there), built with this daemon's own options (`lwipopts.h`).
