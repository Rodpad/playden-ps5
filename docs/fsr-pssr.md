# FSR and XeSS games with PSSR

On a PS5 Pro, a game's FSR or XeSS can be answered with PSSR, Sony's own upscaler. In the game's settings, under
Graphics, set **FSR/XeSS upscaling** to **PSSR**, and turn FSR or XeSS on in the game. The game's quality modes work as
before: they choose the resolution the game draws at, and PSSR makes the output picture from it. Sharpening set in the
game does nothing: PSSR has none.

For a 4K picture the modes draw at:

| Mode | FSR | XeSS 1.3 and later |
|---|---|---|
| Ultra Performance | 1280×720 | 1280×720 |
| Performance | 1920×1080 | 1670×940 |
| Balanced | 2258×1270 | 1920×1080 |
| Quality | 2560×1440 | 2259×1271 |
| Ultra Quality | | 2560×1440 |
| Ultra Quality Plus | | 2954×1662 |

A game with an older XeSS keeps the resolutions that one has. Not every game offers every mode.

With PSSR on, more rows below it change the scaling. The scale divides the output's width and height: 3× draws at
1280×720 for a 4K picture.

- **Scaling: Performance** and the rows for the other modes: what the mode with that name uses in this game, in FSR and
  in XeSS. Keep Ultra Performance the largest: Unreal Engine games turn FSR off for a mode that goes beyond it.
- **Fixed scaling:** one scale for every mode, whatever is chosen in the game. It goes before the other rows. FSR's native
  mode (Native AA) can stay native, because Unreal Engine games don't ask for its scale.

Both work in games that ask the FSR or XeSS library for the size to draw at, as Unreal Engine's plugins do. A game that
has the sizes built in keeps its own. The game's log shows each answer and the size of the first frame:
`the game asks for the scale of FSR mode 3: 3` and `first frame: 1280x720 to 3840x2160`.

The next Play sets up the game's PS5 title again, because PSSR only runs in a title made for PS5 Pro. The game, its
settings and its saves stay; the play time the PS5 counts for it starts from zero. Setting the row back does the same.

## Which games

- Direct3D 12 games drawn by vkd3d-proton that ship AMD's FidelityFX libraries: `amd_fidelityfx_dx12.dll` (FSR 3.1), or
  `amd_fidelityfx_upscaler_dx12.dll` (FSR 4), with `amd_fidelityfx_loader_dx12.dll` or a loader in the game's program
  (Clair Obscur: Expedition 33).
- Direct3D 12 games that ship Intel's `libxess.dll`. A game may give XeSS no depth texture; PSSR then gets one with the
  same distance everywhere, which may show at the edges of moving things. FSR is the better choice in such a game when it
  has the mode you want. The log says `depth none`.
- Not: games with FSR 2 or 3.0, games with FSR built into their own program, and Vulkan games. They keep their own upscaler.
- Frame generation (FSR, XeSS) stays the game's own.

On a PS5 that isn't a Pro the rows aren't shown, and a game set to PSSR there (a recipe shared from a Pro) uses its own
upscaler. An app can't ask for the console's model, so the Home guard does (`tools/home-guard`, `console model=` in
`launch.log`); while it isn't known, the rows are shown.

Where PSSR can't run (a frame it can't take, a model that wasn't known), the call goes on to the game's own FSR or XeSS, and the
game's log says why, in lines that start with `playden-fsr:`.

## How it works

The runtime kit (capability `fsr-pssr`) has three parts of it, all in `tools/kit-pssr`:

- `fsr/`: Wine built-in libraries with the names of AMD's and Intel's. A game loads them in place of its own when the row is on
  (`kFsrPssrBuiltinOverride`). They keep AMD's and Intel's numbers for quality modes and jitter, and put a marker in the game's
  command list where the upscaler would run.
- `ps5-mesa.patch`: the Vulkan driver replaces that marker with the commands Sony's `libScePsml` writes for PSSR.
- `prospero-win.patch`: the title loads `libScePsml` at its start when its `param.json` puts it in PS5 Pro mode
  (`src/runtime/title_parameters.h`). Its functions are in a second library of that module, `libScePsml_mfsr2`, where
  `sceKernelDlsym` doesn't look, so `pw_psml.prx` in the runtime imports them and the title tells the driver where they
  are. `native-tool.patch` lets the module builder (ps5-native-app-boilerplate) name that library.

PSSR needs one of the two versions that the graphics library (`sceAgcInit`) keeps for a process, so the title and the
driver both ask for version 8: with a third version PSSR's start fails with `0x8a6c0004`. It also refuses a frame unless
the camera's near and far distances are above 0 and far is the larger (`0x8a81000d`); `pssr_map.c` puts FSR's in order.

The library reads its network from `/<random word>/common/psml_package`, a folder of the title's sandbox. The wider file
access that Playden's titles get at their start replaces that view, and PSSR started after it reports no error but crashes
on its first frame. PSSR can't start before it either: it starts a thread, and the helper that gives the access takes only
a title with one. So the title starts PSSR afterwards and answers the library's question for the random word
(`sceKernelGetFsSandboxRandomWord`) with `system`, which leads to the console's own copy. If the library's need for memory
is the same with and without the network, it didn't find it, and PSSR stays off.

A crash inside PSSR doesn't take the game down: Wine ends the call, the library tells the driver to give PSSR up for the
rest of the run, and the frame goes to the game's own FSR or XeSS.

The player's scales go to the libraries in `PW_PSSR_SCALE` ([debug] env): `all:2.5` for the fixed one, or a list like
`p:3.0,q:1.7` (`up`, `p`, `b`, `q`, `uq`, `uqp`; `fsr/pssr_scale.h`). The game's own library, when it takes over with these
set, runs XeSS in its Ultra Performance mode, the only one that takes every size.

`make_kit.py` puts them into a released kit. The kit it makes from 0.52 is the one `dependencies.lock.json` names.
