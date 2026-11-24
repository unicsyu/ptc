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
./host.elf               # X11 window that renders the engine/GUI (needs a display)
```

Tests (host only). Build the host objects with `make` first; `make clean` after deleting or renaming any source (see below):

```sh
make -C tests check                                          # everything
cd tests && ./ptcscript.host.elf scripts/cues.ptc            # one script
```

- `tests/ptcscript.c` runs `.ptc` scripts: lines of raw token keys (`> c1t5a50`), status asserts (`= warn`, `=~ text`), state asserts (`? dmx 101 128`, `? chan 1 at 128`, `? sel 5 4 3`), and clock steps (`~ 1500`). The full syntax is in the file's header comment. Add a test by adding a `.ptc` file to `tests/scripts/`.
- `tests/serialization.c` is a field-by-field check of the wire format.
- `tests/guishot.c` drives the UI headless from a script (`scripts/demo.shot`: keys, clock steps, link state) and writes PPM screenshots to `tests/shots/` (`make -C tests shots`; view with `convert x.ppm x.png`). Use it to check UI changes without a display.
- New test binaries need a stub `render_put_pixel()`, because the GUI objects get linked in.

## Build system details that bite

- Every module (`lib`, `engine`, `gui`, `pos/src`) compiles each `.c` twice, to `*.pi.o` (`-DPLATFORM=1`) and `*.host.o` (`-DPLATFORM=2`). `lib` builds only `.pi.o`, so lib code is Pi-only. The host gets libc through shims.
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
  - `engine_tick(e, now_ms)` advances fades and rebuilds `dmx[]`. The clock is passed in, so tests control time.
- `cmd.c`: the **single** parse → validate → execute state machine (`cmd_eval`).
  - The host calls it without `CMD_EXEC` on every keystroke, for tips; the executor (the Pi, or the host when offline) calls it with `CMD_EXEC`.
  - Confirmations come back as `CR_CONFIRM`, and the caller re-runs with `CMD_CONFIRMED`.
  - It uses a static `cmd_t` and is not reentrant.
- `cmdline.c`: the line-editing front end (EDIT/WAIT/CONFIRM/DONE, clamp rewrite, 1 s reply timeout). It emits lines for the platform to send or execute.
- `keys.h`: platform-neutral key codes and the token bytes. Letters are case-sensitive, and the shifted ones are tokens (`T` Time, `D` Default, `R` Range, `S` Load).
- `wire.c`: explicit little-endian serialization with bounds checks, used for save files and full-state sync.
- `sb.c`: a bounded string builder. The Pi's `printf` only knows `%d %u %x %c %s %p`, with no width or precision, so formatting goes through this.

**GUI (`gui/`)**: platform-independent software renderer drawing a 1280×720 logical framebuffer (`gui_config.h`) through the platform-provided `render_put_pixel(x, y, rgb)`. `gui_render(gui_t*, engine, cmdline)` draws the tab strip, status bar, the active tab and the command area (layout in `CMD.md` §6). `gui_key()` takes the keys `cmdline_key()` returns as `CLA_KEY` (tabs, scrolling, F10) and returns 0 for keys the platform owns (F12). The platform fills `gui_t.link` (link state, Pi uptime, DMX rate). `gui_draw_string` understands ANSI SGR color codes (`GUI_SGR("91")`); font glyph 0x7F is the ◆ (`GUI_GLYPH_DIAMOND`).

**Host (`host/xfb.c`)**: X11 window with an XShm framebuffer at an integer scale (`--scale N` / `$PTC_SCALE`, default 2 if it fits the screen) and a ~60 Hz loop. `translate_key()` maps X11 events to `keys.h` codes and feeds them to `cmdline_key()`, then to `gui_key()`. There is no UART link yet, so commands run on the local engine (offline mode).

**Pi (`pos/`)**: `notmain()` in `main.c`. DMX goes out on GPIO 21 via PCM/I2S at 250 kbit/s (4 µs per bit). `dmx_render_frame()` bit-packs a 513-slot frame (break, mark-after-break, 8N2 slots) into `dmx_frame_buffer` with a per-32-bit-word byte swap. `pcm_dma_start()` loops a DMA control block over that buffer forever. The main loop calls `engine_tick(e, timer_get_msec())` and re-renders into the same buffer while DMA keeps reading it (tearing is accepted). `timer_get_msec()` on Pi is `usec >> 10` (1 "ms" = 1.024 ms). The Pi build does not render the GUI yet (`render_put_pixel` is a stub). `pos/enginetest.c` programs a show entirely through command strings, as an on-hardware end-to-end test. `lib/` has fb, USB HID, EMMC/FAT and UART drivers available.

## Hardware

DMX connector: 1 = GND, 2 = B (Data−), 3 = A (Data+), a 3-pin non-compliant connector. The MAX485 has DE = RE = VCC = 5 V and DI = GPIO 21 (PCM DOUT).
