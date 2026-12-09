# CLAUDE.md

This file provides guidance to Claude Code (claude.ai/code) when working with code in this repository.

## What this is

PTC (Pi Theater Control): a bare-metal lighting console for the Raspberry Pi (BCM2835, ARM1176, Pi Zero/A+/B class) that outputs DMX512, plus an X11 host app that runs the same engine and GUI on Linux. The library code is ported from CS140e. The command-line grammar the console is meant to support is in `CMD.md`.

## Build

Toolchains: `arm-none-eabi-gcc` for the Pi, `gcc` with `libX11`/`libXext` for the host.

```sh
make            # builds everything; copies host/xfb.host.elf -> ./host.elf and pos/main.bin -> ./main.bin
make pi         # Pi firmware only (pos/main.bin)
make clean
make -C pos enginetest   # pos/enginetest.bin: drives a hard-coded patch + cue stack through engine_tick()
make -C pos findchan     # pos/findchan.bin: hardware probe that walks raw DMX slots to find a fixture's gating channel
make viz                 # viz/ptcviz: the 3D stage preview (SDL2 + GLEW + OpenGL 3.3), run beside host.elf
viz/blender/run.sh       # the path-traced preview in Blender (Cycles), also beside host.elf
./host.elf               # X11 window that renders the engine/GUI (needs a display)
```

Tests (host only). Build the host objects with `make` first; `make clean` after deleting or renaming any source (see below):

```sh
make -C tests check                                          # everything
cd tests && ./ptcscript.host.elf scripts/cues.ptc            # one script
```

- `tests/ptcscript.c` runs `.ptc` scripts: lines of raw token keys (`> c1t5a50`), status asserts (`= warn`, `=~ text`), state asserts (`? dmx 101 128`, `? chan 1 at 128`, `? sel 5 4 3`), and clock steps (`~ 1500`). The full syntax is in the file's header comment. Add a test by adding a `.ptc` file to `tests/scripts/`.
- `tests/serialization.c` is a field-by-field check of the wire format.
- `tests/linktest.c` runs the host↔Pi protocol end to end in memory.
- `tests/fxtest.c` covers effects in the engine (definitions, blending, units, stacking, splitting, fades, script errors, budget, helpers) and prints the host cost of a 24-fixture effect. It also runs every `fx/*.lua` for 3 s.
- `tests/surftest.c` drives the control surface with MIDI bytes against an offline engine: faders, buttons, jog, blackout, the manual crossfade (also through the wire), strip text, colors and the cue display.
- `tests/luatest.c` checks `lua/port/pmath.c` against libm, number formatting and parsing against printf/strtod, and runs the shared Lua bench (`lua/port/bench.c`).
- `tests/guishot.c` drives the UI headless from a script (`scripts/demo.shot`: keys, clock steps, link state) and writes PPM screenshots to `tests/shots/` (`make -C tests shots`; view with `convert x.ppm x.png`). Use it to check UI changes without a display.
- New test binaries need a stub `render_put_pixel()`, because the GUI objects get linked in.

## Build system details that bite

- Every module (`lib`, `engine`, `gui`, `pos/src`) compiles each `.c` twice, to `*.pi.o` (`-DPLATFORM=1`) and `*.host.o` (`-DPLATFORM=2`). `lib` builds only `.pi.o`, so lib code is Pi-only. The host gets libc through shims.
- Header dependencies are tracked (`-MMD -MP` in `scripts/Makefile.gcc`, `.d` files next to the objects). Before that, editing a struct in a header silently linked stale objects (it crashed `linktest`). Test binaries are only relinked by `make -C tests`.
- `make clean` also cleans `tests/` (it deletes every `.d`; test objects left behind would never rebuild after a header change, which crashed tests twice).
- Linking is done by `find`: the host links **every `*.host.o` in the repo** outside `host/` (and `tests/`), and the Pi links **every `*.pi.o`** outside `pos/`, plus `pos/src/*.pi.o`. A stale object from a deleted or renamed source is still linked, so run `make clean` after removing files. Each binary must provide its own `notmain()` (Pi) or `main()` (host) and its own `render_put_pixel()`.
- Include paths come from every `include/` directory in the tree (`-I` for each), so header names must be unique across modules.
- Pi binaries link with `scripts/memmap.ld`. `.list` disassembly is written next to each `.bin`.

## Architecture

**Platform shim.** `lib/include/libshim.h` and `mem.h`/`pictl.h` switch on `PLATFORM`. On Pi, `printf`→`printk`, `malloc`/`kalloc`/`kfree` map to the custom aligned allocator (its identifiers are deliberately Chinese, e.g. `预制菜拼好饭`), and `kalloc_init()` must be called first. On host, `printk`→`printf`, `kalloc`/`kfree`→`malloc`/`free`, and `timer_get_msec()` is an inline `clock_gettime`. Engine and GUI code must use only these shimmed names so it builds for both platforms.

**Engine (`engine/`)**: the show model, compiled for both platforms. The authoritative user-facing spec is `CMD.md`; the reasoning behind each decision is in `DESIGN_QA.md`, an append-only record (question IDs like E9 or F16 are cited in comments).
- `engine.h`: `show_engine_t`.
  - `types[1..32]` are the fixture types (offsets per property, channel count, pan/tilt degree ranges, fixed defaults).
  - `chan[1..999]` holds the patched fixtures (`{type, address}` + live values + `manual`/`fading` bitmasks + per-property fade slots).
  - `cues` is a list sorted by number. Each cue is an absolute snapshot of `(chan, prop, value)`.
  - The selection, `current_cue`, and `dmx[0..512]` (`[0]` is the start code).
  - The type is the source of truth: a fixture's DMX slots are always derived from its type at tick time. Every value is stored 0–255.
  - Color wheels: a type may carry a wheel table (`wheel_offset`, `wheel[]` = DMX value + approximate RGB). `engine_has_prop()` then reports R/G/B/W as present, so Color, cues and fades work unchanged, and `engine_wheel_pick()` maps the color's fade *target* (hue only) to the nearest entry at tick time. Wire format 3 carries the table; format 2 files still load.
  - `engine_reset` keeps the Lua state but drops every definition and instance (`engine_fx_clear_all`), including ones fading out.
  - `engine_tick(e, now_ms)` advances fades, runs effects (`engine/src/fx.c`, every `FX_PERIOD_MS`), and rebuilds `dmx[]`. The clock is passed in, so tests control time.
  - Effects (FX.md): `fx[1..32]` hold definitions (script text + parsed header), `fxi[]` the running instances in start order (= stacking order). Effects never touch `val[]`: they write `fx_val[]`/`fx_mask` per device, and output uses `engine_out()`. The Lua state (`e->vm`) is created on the first definition and survives `engine_reset` (mirrors reset on every sync); `engine_fx_free` closes it. On the command line, `e` is Effect and `E` is Load Effect, which reads `<repo>/fx/NN-*.lua` through `cmd_io.fx_read` (host: `showdir.c`; ptcscript: `<script dir>/fx/`, so `tests/scripts/fx/` holds the test effects). Cues store effects (`cue_t.fx`); Goto keeps matching effects and fades their parameters. Wire format 4 carries scripts, running effects and cue effects. Connected, `linkhost_line()` turns `E n` into an `LM_FXDEF` transfer of the file's text, since the Pi has no `fx/`. On screen: the Live tab shows `engine_out()` values (magenta = effect), Patch has a third sub-view (`PV_EFFECTS`), and `fx_msg` (carried in STATE) shows under the command line while an effect is failed. `tests/fxdir.h` is the shared `fx_read` for ptcscript and guishot.
- `cmd.c`: the **single** parse → validate → execute state machine (`cmd_eval`).
  - The host calls it without `CMD_EXEC` on every keystroke, for tips; the executor (the Pi, or the host when offline) calls it with `CMD_EXEC`.
  - Confirmations come back as `CR_CONFIRM`, and the caller re-runs with `CMD_CONFIRMED`.
  - It uses a static `cmd_t` and is not reentrant.
- `cmdline.c`: the line-editing front end (EDIT/WAIT/CONFIRM/DONE, clamp rewrite, 1 s reply timeout). It emits lines for the platform to send or execute.
- `keys.h`: platform-neutral key codes and the token bytes. Letters are case-sensitive, and the shifted ones are tokens (`T` Time, `D` Default, `R` Range, `S` Load).
- `wire.c`: explicit little-endian serialization with bounds checks, used for save files and full-state sync. Running fades are carried as elapsed/remaining ms and rebuilt against the receiver's `e->now_ms` (deserialize keeps `now_ms`).
- `link.c`: the host↔Pi protocol (framing, CRC, both endpoints), platform independent; spec in `CMD.md` §7. The Pi endpoint (`linkpi_*`) executes CMD frames with `cmd_eval` and holds each RESULT until the STATE it caused is queued. The host endpoint (`linkhost_*`) reassembles chunked STATE and hands frames to callbacks. `tests/linktest.c` joins both ends with in-memory pipes (corruption, chunking, upload, fade mirroring).
- `surface.c` (`surface.h`): the Behringer X-Touch in Mackie Control mode (CMD.md §8), platform independent. MIDI bytes in; out: live operations (`engine_op`, `liveop.c`: level, select, crossfade, blackout, pan/tilt nudge), immediate lines (Next/Prev/Bump/Update), and MIDI feedback (motors, LEDs, scribble strips with SysEx, the 7-segment cue display), sent only on change. Fader input counts only while the fader is touched. The manual crossfade (`engine_xfade`) is a Goto with `XF_SPAN_MS` fades re-anchored to the fader position every tick (`engine_xf_anchor`, effects included). Blackout is an output-only flag. The tempo (`bpm_milli`, `beat_origin`; `engine_tap`, `engine_set_bpm`, `engine_beat`) is tapped with Click / F9 and read by effects as the Lua globals `beat` and `bpm`. Blackout and the crossfade travel in wire format 5, the tempo in 6; connected, live ops go to the Pi as `LM_OP` and are applied to the mirror at once. Host: `host/xtouch.c` opens `/dev/snd/midiC<card>D0` (found in `/proc/asound/cards`, `$PTC_MIDI` overrides) and reopens it after an unplug.
- `sb.c`: a bounded string builder. The Pi's `printf` only knows `%d %u %x %c %s %p`, with no width or precision, so formatting goes through this.

**GUI (`gui/`)**: platform-independent software renderer drawing a 1280×720 logical framebuffer (`gui_config.h`) through the platform-provided `render_put_pixel(x, y, rgb)`. `gui_render(gui_t*, engine, cmdline)` draws the tab strip, status bar, the active tab and the command area (layout in `CMD.md` §6). `gui_key()` takes the keys `cmdline_key()` returns as `CLA_KEY` (tabs, scrolling, F10) and returns 0 for keys the platform owns (F12). The platform fills `gui_t.link` (link state, Pi uptime, DMX rate). `gui_draw_string` understands ANSI SGR color codes (`GUI_SGR("91")`); font glyph 0x7F is the ◆ (`GUI_GLYPH_DIAMOND`).
- Damage tracking (`gui_damage.h`): every pixel the GUI draws goes through `gui_draw_char`/`gui_draw_rect`. Between `gui_damage_begin()` and `_end()` they record ops instead; `_end()` hashes each 32x16 tile from the ops touching it, and `gui_damage_flush(max)` redraws only tiles whose hash changed, clipped, straight into a framebuffer, a few at a time if asked (dirty tiles stay dirty across frames). It never reads the screen back. It is what makes HDMI affordable on the Pi (numbers in `DESIGN_QA.md`, "HDMI on the Pi"). `tests/guishot` checks it against a full render after every line and key of the walkthrough.

**Host (`host/`)**: `xfb.c` is the X11 console: XShm framebuffer at an integer scale (`--scale N` / `$PTC_SCALE`), ~60 Hz loop. `translate_key()` maps X11 events to `keys.h` codes → `cmdline_key()` → `gui_key()`. Connected, its engine is a mirror of the Pi and lines go over the link; offline, lines run locally and a reconnect after offline changes asks Enter (Pi's show) / F8 (upload). `--keys` plays a key script and `{shot name}` dumps the framebuffer: use it to test the real app without typing into a window (the window manager here may refuse focus to xdotool). `showdir.c` holds the local show slots. `ptclink.c` is the Linux transport (tty via `pi --list`, raw 1152000 baud, F12 boot child with stdin=/dev/null, pings, Pi logs to stdout and `pi.log`). `ptcctl.c` is a CLI on the same transport for scripting the real Pi (`host/ptcctl.host.elf --boot --yes 'pc1 1a1' '?dmx 1 8'`). `lib/include/errno.h` shadows libc's on the shared include path, so host code that needs `errno` includes `/usr/include/errno.h` explicitly.

**Stage preview (`viz/`)**: `viz/ptcviz` draws the rig in 3D (floor pools, haze beams, bodies, channel labels) from what `host.elf` sends, so shows can be built without the lights.
- `host/vizout.c` sends every frame that changed (and once a second) as Art-Net ArtDmx, universe 0, to 127.0.0.1:6454 and :6455 (`$PTC_ARTNET=host[:port],...`, `off`). It also sends "PTC-Viz" patch packets (`viz/vizproto.h`: address and type map per patched channel, split in parts, a generation number per change). It sends `engine.dmx`, which is the Pi's real output when connected.
- `ptcviz` decodes the DMX through the patch: dimmer, RGBW or color wheel (the entry at or below the value), pan/tilt over the type's ranges (hung: tilt center points down, pan 0 leans downstage), and zoom on Focus. Positions come from `viz/stage.txt` (format in the file; reloaded on save), and unplaced channels go on an automatic truss.
- `viz/blender/` is the path-traced version: `run.sh` starts Blender (`$BLENDER`, else the newest `~/opt/blender-*/blender`) with `ptc_live.py`, which listens on UDP 6455 (`host.elf` sends to 6454 and 6455 by default), builds the stage from the same `stage.txt` plus the patch, and every 1/30 s sets each fixture's spot light, head and lens from the DMX. It touches only what changed, so Cycles keeps refining a still look. The viewport renders through the FOH camera, with haze and power in the sidebar's PTC tab. `run.sh --render out.png [--samples N] [--wait S]` renders a still headless (about 3 s at 128 samples on the RTX 5090 with OptiX). Blender is Z-up: ptcviz's (x, y, z) is Blender's (x, -z, y).
- Venues: `venue classroom` in `stage.txt` builds the tiered Y2E2 lecture room (`viz/blender/classroom.py`, modeled from photos, symmetric, sizes estimated: 12 x 11 m, 3.8 m ceiling, front wall at z = -5.5, five curved rows rising 0.2 m) instead of the plain stage. Its ceiling panels are real emitters on the House lights slider. ptcviz draws the same room in simple shapes (`classroom()` in `ptcviz.c`; keep the two models in step) and leaves out any wall between the camera and the room, so it can be seen from outside.
- It is a standalone program with its own Makefile and object name (`ptcviz`, not `*.host.o`), so the host link never picks it up. It includes `gui/include/font.h` for its labels.

**Pi (`pos/`)**: `notmain()` in `main.c` boots with DMX all zero and an empty show, starts the host link, turns on the instruction cache and branch prediction (`icache_enable()` in `mem.h`; the data cache stays off by decision, so DMA buffers need no cache maintenance), then loops: `hostlink_poll()`, and every 5 ms `engine_tick(e, timer_get_msec())` + `dmx_render_frame()` into the buffer the DMA keeps reading (tearing accepted). DMX goes out on GPIO 21 via PCM/I2S at 250 kbit/s; `pcm_dma_start()` loops a DMA control block (channel 0) over `dmx_frame_buffer`. `timer_get_msec()` on Pi is `usec >> 10` (1 "ms" = 1.024 ms). `pos/src/hostlink.c` glues `link.c` to the PL011 and redirects `printk` (`printk_hook` in `cstr.c`) into LOG frames. The Pi build does not render the GUI yet (`render_put_pixel` is a stub). Test binaries: `enginetest.c` (show programmed through command strings), `findchan.c` (raw slot walker), `uarttest.c` + `tools/uarttest.py` (PL011 echo/burst check), `luatest.c` (Lua speed/correctness, caches off then instruction cache on), `hdmitest.c` (the CPU budget for drawing the GUI on HDMI with the damage renderer, on the embedded `shows/SHOW20.PTC`: run `make show` first).
- HDMI: `lib/src/fb.c` `framebuffer_init()` asks the GPU for 1280x720x32 with no overscan; `main.bin` does not use it yet.
- USB: `lib/src/piusb.c` is a DWC2 host driver for one device on the root port (no hub support): enumeration, control transfers, HID boot keyboard, interrupt polling. It is linked into every Pi binary but nothing calls it. The sibling `../launchpad` project has a newer copy with USB-MIDI (`usb_midi_full_init`, `pos/src/usbmidi.c`), the planned route for the X-Touch on the Pi.

**Pi UART (`lib/src/pl011.c`), measured on hardware:**
- `pl011_switch()` waits for the mini UART, sets the UART clock to 48 MHz via the mailbox (`mailbox_process` lives in `emmc.c`), brings up the PL011 at the same baud and moves GPIO 14/15 to ALT0.
- TX is one-shot DMA on channel 5, one 32-bit word per byte (the DMA engine has no byte width). Firmware DMA mask is 0x7f35, so channels 1 and 3 are taken.
- RX is the UART interrupt (FIFO half full + receive timeout) into a ring. RX DMA was tried and dropped: the PL011 only raises its DMA request near a full FIFO, so message tails stuck there, and draining them by CPU raced the DMA (lost and reordered bytes).
- `lib/src/irq.S` + `irq_c.c` are a minimal IRQ layer: vectors copied to 0x0, IRQ stack at 0x9000000, `irq_attach(n, fn)`.
- `start.S` zeroes `.bss` (`__bss_start__`/`__bss_end__` from `memmap.ld`); before that, statics were whatever RAM held.

**Lua (`lua/`)**: Lua 5.4.7 for effect scripts (FX.md), built for both platforms. Details are in `lua/README.md`.
- On the Pi, Lua needs no libc: only `lib/` plus `lua/port/luaport.c` and libgcc.
- `pmath.c` replaces libm and printf/strtod for Lua on **both** platforms, so the Pi and the host mirror compute bit-identical results. Lua is compiled with `-ffp-contract=off`.
- `ptclua.h` is the API: one state per fixed arena (memory cap), an instruction budget on every run or call, and sandboxed libraries (base/table/math/coroutine; no io/os/string/debug).
- Lua's own headers are in `lua/src/`, deliberately not on the repo-wide include path. Port files that include both Lua headers and Pi lib headers must avoid `cstr.h`, which clashes with `stdio.h` (see `ptclua.c`).
- `lua/port/fxvm.c` (`fxvm.h`) is the effects side of Lua: definitions in their own environments, the `fx{}` header check, the C helpers (`wave`, `noise`, `hsv`, …), and allocation-free `render` calls. The engine uses only this header.
- Every Pi binary links `lua/` (the engine needs it); `main.bin` is about 265 KB.
- Every Pi binary links `-lgcc` for division and soft-float helpers. `lib/src/pimath.c` no longer defines `__aeabi_*`/`__divsi3`: those clashed with libgcc, and their signed versions were wrong.

**Show files:**
- Pi: `pos/src/showfs.c` keeps slot n as `SHOWn.PTC` in the SD card's FAT32 root directory, on top of `lib/src/emmc.c` + `pifat.c`. `fat32_init` accepts partition types 0x0B and 0x0C. Saving is unlink + create, the same path as the bootloader's "Load to eMMC", followed by a read-back compare.
- Host: `host/showdir.c` keeps slots in `<repo>/shows/`.
- Both plug into `cmd_io`. `tests/ptcscript.c` installs in-memory slots, and `scripts/files.ptc` covers the semantics.
- `pos/sdtest.c` is a read-only SD probe that lists the root directory.
- The Pi lib has no `memcmp`.

**Setup scripts:** `setups/*.cmd` hold command lines (one per line, `#` comments), e.g. `setups/movers.cmd` defines the bench movers' types (2, 3, with color wheels) and patches them as 101–103.
- `tools/typeinto.py FILE` types a script into a running `host.elf` window. It sends key events with `xdotool --window`; the client window is the one sized at an exact multiple of 1280×720, not the WM frame that is also named "PTC". It checks the reply color after each line and stops on anything but OK.
- `host/ptcctl.host.elf --yes --file FILE` runs a script without the GUI, but only while no console has the tty open.

**The show (the final, a DJ set of seven tracks with background videos):** the pars follow the videos, a rave layer makes it hit.
- `fx/21-*.lua` … `fx/27-*.lua` hold one effect per track. Its `look` parameter picks one repeated visual pattern of that video; its `bpm` parameter is 0, the show's tempo (the DJ plays the whole set at about 128; a number would pin a look to its own tempo). Every look counts beats from its trigger (`b = t * bpm / 60`, `retrigger = true`), so a Goto on the video's cut lines it up, and going to the cue again (or Pause) restarts it.
- `fx/12-rave.lua` runs on pars and movers together (`c1t8+101t103`), recorded after the look so it stacks on top: punch (each beat hits and falls away), drop (bars of white 16th strobe when triggered), and the movers' beams (style, color set, color cycle). Movement follows the tapped tempo (`beat`) so it never jumps on a cue; hits and colors follow the trigger. `fx/13-hit.lua` in cue 99 is the hit: F11 / X-Touch F1 send `HIT_LINE` (`bq99`).
- `setups/show.cmd` (after `final.cmd`) loads every effect (01–13, 21–27) and records cue N.L = track N, look L plus the rave layer with per-look settings, N.L.9 = the same look as a drop, cue 99 = the hit, all Time 0; it ends with the rig dark. `setups/cuesheet.txt` lists where each cue starts in each video (bar, time).
- `make show` compiles `final.cmd` + `show.cmd` into the show file `shows/SHOW20.PTC` (`SHOW_SLOT=n` for another slot), saved at 128 BPM (`SHOW_BPM`) so everything is in time before anyone taps, with `tests/mkshow.host.elf [--bpm N] OUT.PTC FILE.cmd...`: it runs the lines through `cmd_eval` on an offline engine (confirmations answered yes, stops at the first error), writes the engine, then reads the file back and checks that it plays. The `.cmd` files stay the source; rebuild after editing them or an effect.
- `tools/showpreview.py MEDIA_DIR [TRACK...]` renders `preview/trackN.mp4`: the video with the movers' beams and the 8 pars under it, playing the show file through the engine with `tests/showrun.host.elf --bpm` at the track's own tempo (cues fired on the cue sheet's times). `tests/fxrun.host.elf` renders one script alone through the real `fxvm` to raw RGB frames.
- `tools/practice.py MEDIA_DIR` serves a standalone practice page (`tools/practice.html`, http://127.0.0.1:8140/): the videos in set order with the rig drawn in sync under them (the show played through `showrun` with every cue on time), the cue to be on, the next one with a countdown, and a scored Go key (Enter). Each track plays at 128 (`--bpm`), sped up or slowed down from its own tempo as the DJ will play it (T: original speed); cue times stay on the video's own clock. It never talks to PTC: the cue sheet's times are the show's time code and are used only here. It caches remuxed mp4s (AAC audio, which browsers can play) and the engine runs in `preview/practice/`, redone when the show file or cue sheet changes.

Hardware test loop: `pi --reboot <bin> < /dev/null` power-cycles the Pi, loads, and exits; then talk to `/dev/ttyUSB0` at 1152000 (`tools/uarttest.py`, `tools/readtty.py SECONDS` for raw mini-UART output, `ptcctl`).

## Hardware

DMX connector: 1 = GND, 2 = B (Data−), 3 = A (Data+), a 3-pin non-compliant connector. The MAX485 has DE = RE = VCC = 5 V and DI = GPIO 21 (PCM DOUT).
