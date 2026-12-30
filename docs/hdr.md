# HDR and Auto HDR

In the game's settings, under Display, **HDR** has three choices:

- **Off**: the picture is SDR, as before.
- **Game's own**: the console shows the game in HDR, and the game is told that the display has it. Turn HDR on in the game
  too. A game without HDR looks as it did, with white at 203 nits.
- **Auto HDR**: a game without HDR gets brighter highlights. A game that turns its own HDR on is left as it is.

The TV needs HDR, and HDR has to be on in the PS5's settings (Screen and Video). Without either, the game shows in SDR and
its log says so.

With Auto HDR, two more rows are listed. **Picture brightness** is how bright normal white is. **Highlight brightness** is
how bright white gets at the top of the range. White menus and subtitles are as bright as highlights: Auto HDR sees only
the finished picture. Choose less for the highlights if they glare.

Going from Off to another choice, or back, the next Play sets up the game's PS5 title again, because the console decides
between SDR and HDR when a title starts, from the title's own parameters. The game, its settings and its saves stay; the
play time the PS5 counts for it starts from zero. The other changes only need the game closed.

It works for games drawn by DXVK, vkd3d-proton or OpenGL (Zink), and for Vulkan games. A game drawn by the CPU (GDI)
stays SDR.

Frame generation makes no extra pictures while the game's own HDR is on. With Auto HDR it works, because the picture is
converted after it. PSSR and the performance overlay work with both.

## How it works

`src/runtime/title_parameters.h` sets a bit of `attribute` in the title's `param.json` (`kTitleAttributeHdr`); without it
VideoOut refuses HDR10 framebuffers with `0x80290003`. The rows go to the title's environment as `MESA_VIDEOOUT_HDR`
(`game`, or `auto:200:600` with the nits of white and of the highlights) and `DXVK_HDR=1`. Set in Environment variables,
those win.

The rest is in the runtime kit's Vulkan driver (capability `display-hdr`, `tools/kit-pssr/ps5-mesa.patch`,
`src/vulkan/wsi/wsi_common_videoout.c`). With the variable set, the bit there and an HDR display
(`sceVideoOutGetDeviceCapabilityInfo_`, bit `0x80`), its framebuffers are HDR10 (BT.2020, PQ, 10 bits), and it offers
games HDR10 and scRGB swapchains next to the SDR ones:

- An HDR10 swapchain is shown as it is.
- An SDR or scRGB one is converted by a compute pass when it is presented (`wsi_common_videoout_hdr.comp`), after PSSR,
  frame generation and the overlay. Scaling to the output is done in the same pass.

The driver can't read `param.json` in a running title: once the title has its access to `/data`, there is no `/app0` for it.
It then trusts the variable, which Playden writes only for a title it has set up for HDR.

If the console refuses the framebuffers all the same, the game shows in SDR. The log's lines start with `wsi/videoout:`,
for example `a 3840x2160 swapchain shows in HDR10, auto HDR`.

The pixel format of the framebuffers was found by KrisEnigma's PS5_Mesa branch `hdr10`; the capability bit was measured by
punktfunk's client-ps5.
