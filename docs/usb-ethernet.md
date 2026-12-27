# USB ethernet adapter

Playden can download games through a 2.5, 5 or 10 Gb USB ethernet adapter instead of the PS5's own network. The PS5's
ethernet port is 1 Gb, so this helps when your internet connection is faster than that, or when the PS5 is on Wi-Fi.
It is **experimental**. The setting is on by default and does nothing until a supported adapter is plugged in.

## What you need

- An adapter with a Realtek **RTL8156B** (2.5 Gb), **RTL8157** (5 Gb) or **RTL8159** (10 Gb) chip, with Realtek's own
  USB ID (`0bda:8156`, `0bda:8157`, `0bda:815a`). The first RTL8156 (without the B) and 1 Gb adapters are not supported.
  An adapter that works with [PS5Upload](https://github.com/phantomptr/ps5upload)'s USB ethernet works here.
- A cable from the adapter to a router or switch port that is as fast as the adapter, on a network that hands out
  addresses (DHCP) and reaches the internet.
- A fast USB port on the PS5. The adapter stays plugged in beside the PS5's own network, which Playden keeps using for
  everything else.

## Use it

Plug the adapter in. Settings › Downloads › **USB ethernet adapter** is on unless you turned it off, and the row says what the adapter is doing: its chip, link
speed and address once it is in use, or what is missing. Downloads from Steam, GOG, Epic and EA go through it. Sign-ins,
the library, cloud saves, artwork, updates and web access stay on the PS5's own network.

Whenever the adapter can't carry a download (no cable, no address, a network without internet, the adapter unplugged),
that download goes over the PS5's own network instead, and nothing has to be restarted.

Only one program can drive the adapter. When PS5Upload's own USB ethernet is started, Playden lets go of the adapter
within a second, says it cannot use the adapter because PS5Upload is using it, and downloads over the PS5's own network until PS5Upload's USB
ethernet is turned off; it then takes the adapter back by itself within a few seconds. If PS5Upload's doesn't come up while Playden is open, start it once more, or turn Playden's setting
off first. Without an adapter, or with one Playden can't drive, the row says so and nothing else changes.

## Known limits

- Not tested on a console by its author yet. PS5Upload, whose driver this is, reports that its own development saw
  the console power off without explanation, and that an adapter can need to be unplugged and plugged back in between
  runs. If the row says the adapter failed, unplug it, plug it back in, and turn the setting off and on.
- Playden stops the adapter when it quits, when the setting is turned off and when the console goes to rest. A
  download that runs in rest mode uses the PS5's own network.
- The adapter is not a network the PS5 itself knows: games, the PS5's own downloads and other homebrew don't use it.
- IPv4 only, with an address from DHCP.
- How fast a download is also depends on the store's servers and on how fast the console writes the game. Settings ›
  Downloads › **Downloads for slow networks** (8 pieces at a time) can help on a fast connection too.

## How it works

The PS5's system has no driver for these adapters. Playden sends a small program, `usb-ethernet.elf`
([tools/usb-ethernet](../tools/usb-ethernet)), to the payload loader on `127.0.0.1:9021`. It drives the adapter from user
space with the driver PS5Upload adapted from tom-ps5-usbnet, runs its own network stack (lwIP) on it, and listens on
`127.0.0.1:9192` as a SOCKS5 proxy that Playden's downloads connect through. Playden asks it for its state on
`127.0.0.1:9191`; the program ends when Playden stops asking. Its log is `/data/playden/logs/usb-ethernet.log`.
