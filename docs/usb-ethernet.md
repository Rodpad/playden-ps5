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

Without an adapter, or with one Playden can't drive, the row says so and nothing else changes.

## With PS5Upload

Only one program can drive the adapter, and [PS5Upload](https://github.com/phantomptr/ps5upload) starts its own
daemon for it. Both work on one adapter with nothing to change in PS5Upload: Playden's daemon answers PS5Upload's helper
in that daemon's place, and passes connections that arrive on the adapter for PS5Upload's ports on to PS5Upload, at the
same address. The row then ends with "Shared with PS5Upload."

- **PS5Upload started first.** Playden waits while PS5Upload's daemon carries a transfer and says it cannot use the
  adapter because PS5Upload is using it. Once that daemon has carried no transfer for ten seconds (the desktop app may
  be open and connected: its one connection only sends a few bytes every two seconds), Playden asks it to stop, as
  PS5Upload itself does, and takes the adapter; PS5Upload finds Playden's daemon in its place. The adapter is away for
  about 20 seconds, and the desktop app connects again by itself.
- **Playden started first.** PS5Upload finds Playden's daemon and uses it.
- **Playden closed.** Its daemon keeps running for PS5Upload until PS5Upload stops asking for the adapter.
- **Rest mode.** Everything stops, as PS5Upload's own daemon does. After it, whichever program starts first has the
  adapter and the other joins as above.

PS5Upload gets the adapter back for itself, within seconds, when it asks for it (its USB ethernet turned off, a new
build of it, a changed setting of its adapter), when the adapter gets no address from a router for 30 seconds or is set
to a fixed address (a cable straight to a computer, which no download can use), or when Playden's daemon fails. Playden
then waits at least 90 seconds, and longer each time in a row, before it takes the adapter again.

While it is shared, PS5Upload's large packets and receive tuning are not in use: its transfers run with the usual
packet size. Its status still reports them as asked for.

On a console where PS5Upload's USB ethernet has never run, Playden cannot answer it (the key its helper writes is not
there yet): PS5Upload's daemon then starts beside Playden's, which lets go of the adapter within a second and shares it
once PS5Upload is idle.

## Known limits

- Not tested on a console by its author yet. PS5Upload, whose driver this is, reports that its own development saw
  the console power off without explanation, and that an adapter can need to be unplugged and plugged back in between
  runs. If the row says the adapter failed, unplug it, plug it back in, and turn the setting off and on.
- Playden stops the adapter when it quits and when the setting is turned off, unless PS5Upload is using it too, and
  always when the console goes to rest. A download that runs in rest mode uses the PS5's own network.
- Sharing with PS5Upload follows PS5Upload 14.0.9's daemon protocol. A later PS5Upload that changes it gets the adapter
  for itself, as before, and Playden says it is in use by PS5Upload.
- The adapter is not a network the PS5 itself knows: games, the PS5's own downloads and other homebrew don't use it.
- IPv4 only, with an address from DHCP.
- How fast a download is also depends on the store's servers, on how fast the console unpacks the pieces and on how
  fast it writes the game. A Steam download that starts while the adapter is in use works on 12 pieces at a time
  instead of 4 (8 with **Downloads for slow networks**): on the first console run, 4 pieces at a time held a download
  at about 58 MB/s with the adapter mostly idle, each piece taking longer to unpack than to download. A download that
  was already running keeps its number until it is paused and resumed. GOG, Epic and EA downloads are unchanged.

## How it works

The PS5's system has no driver for these adapters. Playden sends a small program, `usb-ethernet.elf`
([tools/usb-ethernet](../tools/usb-ethernet)), to the payload loader on `127.0.0.1:9021`. It drives the adapter from user
space with the driver PS5Upload adapted from tom-ps5-usbnet, runs its own network stack (lwIP) on it, and listens on
`127.0.0.1:9192` as a SOCKS5 proxy that Playden's downloads connect through. Playden asks it for its state on
`127.0.0.1:9191`; the program ends when Playden stops asking. Its log is `/data/playden/logs/usb-ethernet.log`.
