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

Tests (host only). Build the host objects with `make` (or `make deps`) first:

```sh
make -C tests && ./tests/serialization.host.elf   # round-trips a sample show_engine_t; prints "PASS"
```

There is only one test, `tests/serialization.c`. To add another, put a new `foo.c` with its own `main()` in `tests/`, add `foo.host.elf` to `TARGETS` in `tests/Makefile`, and define a stub `render_put_pixel()` (the GUI objects are linked in and need it).

## Build system details that bite

- Every module (`lib`, `engine`, `gui`, `pos/src`) compiles each `.c` twice, to `*.pi.o` (`-DPLATFORM=1`) and `*.host.o` (`-DPLATFORM=2`). `lib` builds only `.pi.o`, so lib code is Pi-only. The host gets libc through shims.
- Linking is done by `find`: the host links **every `*.host.o` in the repo** outside `host/` (and `tests/`), and the Pi links **every `*.pi.o`** outside `pos/`, plus `pos/src/*.pi.o`. A stale object from a deleted or renamed source is still linked, so run `make clean` after removing files. Each binary must provide its own `notmain()` (Pi) or `main()` (host) and its own `render_put_pixel()`.
- Include paths come from every `include/` directory in the tree (`-I` for each), so header names must be unique across modules.
- Pi binaries link with `scripts/memmap.ld`. `.list` disassembly is written next to each `.bin`.

## Architecture

**Platform shim.** `lib/include/libshim.h` and `mem.h`/`pictl.h` switch on `PLATFORM`. On Pi, `printf`→`printk`, `malloc`/`kalloc`/`kfree` map to the custom aligned allocator (its identifiers are deliberately Chinese, e.g. `预制菜拼好饭`), and `kalloc_init()` must be called first. On host, `printk`→`printf`, `kalloc`/`kfree`→`malloc`/`free`, and `timer_get_msec()` is an inline `clock_gettime`. Engine and GUI code must use only these shimmed names so it builds for both platforms.

**Engine (`engine/`)**: all show state lives in `show_engine_t`:
- `device_list_head`: patched fixtures (`device_t`). `dmx_chan[prop]` is 1-based **relative to the fixture** and the output slot is `dmx_chan[prop] + dmx_offset`, so a fixture at DMX address N uses `dmx_offset = N-1`. Channel 0 means "property unmapped".
- `cue_list_head`: cues, each a list of `transition_t {device_id, dmx_property, dmx_value}` plus a `duration` in ms. **`device_id` is the device's position in the device list** (`find_device_by_index`), not a stored ID.
- `active_transitions_head`: live fades. `engine_tick()` interpolates them into `device_t.dmx_val`, then copies every device into `dmx_val[1..512]`. `dmx_val[0]` is the DMX start code and must stay 0. A live transition holds a **pointer** into its cue's transition, so the cue must outlive the fade.
- Nothing in `engine/` turns a cue into live transitions yet. `cue_go()` exists only in `pos/enginetest.c`. That file's header comment is the best documentation of the engine's programming model.
- `engine_cmdline_key()` / `cmdline_buffer` / `cmdline_display`: the keyboard command line. Single letters are command tokens (see the key encoding in `CMD.md`), and `engine_update_cmdline_display()` expands them for display. No parser or executor exists yet: Enter just clears the buffer.
- `serialize_*`/`deserialize_*` produce a flat little-endian dump of the persistent state, not the cmdline or the live state. It is meant for persistence and for the host↔Pi link described in comments in `host/xfb.c` (host sends commands; Pi streams serialized state back). That link is not implemented.

**GUI (`gui/`)**: platform-independent software renderer drawing a 1280×720 logical framebuffer (`gui_config.h`) through the platform-provided `render_put_pixel(x, y, rgb)`. `gui_render_engine_state()` draws the cue list, DMX values and command line from a `show_engine_t`.

**Host (`host/xfb.c`)**: X11 window with an XShm framebuffer at 2× scale and a ~60 Hz loop. It feeds X11 **keysyms** straight into `engine_cmdline_key()`. Note that Enter is `0xff0d` and Backspace is `0xff08`, not ASCII.

**Pi (`pos/`)**: `notmain()` in `main.c`. DMX goes out on GPIO 21 via PCM/I2S at 250 kbit/s (4 µs per bit). `dmx_render_frame()` bit-packs a 513-slot frame (break, mark-after-break, 8N2 slots) into `dmx_frame_buffer` with a per-32-bit-word byte swap. `pcm_dma_start()` loops a DMA control block over that buffer forever. The main loop calls `engine_tick()` and re-renders into the same buffer while DMA keeps reading it (tearing is accepted). `timer_get_msec()` on Pi is `usec >> 10` (1 "ms" = 1.024 ms). The Pi build does not render the GUI yet (`render_put_pixel` is a stub). `lib/` has fb, USB HID, EMMC/FAT and UART drivers available.

## Hardware

DMX connector: 1 = GND, 2 = B (Data−), 3 = A (Data+), a 3-pin non-compliant connector. The MAX485 has DE = RE = VCC = 5 V and DI = GPIO 21 (PCM DOUT).
