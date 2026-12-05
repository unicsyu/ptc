# Lua for PTC

Lua 5.4.7 from <https://www.lua.org/ftp/lua-5.4.7.tar.gz>
(SHA-256 `9fbf5e28ef86c69858f6d3d34eccc32e911c1a28b4120ff3e84aaa70cfbf1e30`), MIT license (`LICENSE`).
It runs on the bare-metal Pi with no C library, and on the host. Scripts get the same results on both.

## Layout

- `src/`: the Lua sources we use. That's the core plus `lauxlib`, `lbaselib`, `ltablib`, `lmathlib` and `lcorolib`. Left out: `lua.c`, `luac.c`, `linit.c`, `liolib`, `loslib`, `loadlib`, `ldblib`, `lstrlib` and `lutf8lib`.
- `port/`: the PTC side.
  - `ptclua.c`: states, the arena allocator, the instruction budget and the sandboxed libraries.
  - `pmath.c`: math, and number ↔ text conversion.
  - `luaport.c`: the few libc string functions the Pi lacks.
  - `pjmp.S`: setjmp/longjmp for the Pi.
  - `bench.c`: the speed and correctness bench.
- `include/ptclua.h`: the API the rest of PTC uses. Lua's own headers stay in `src/` and are not on the repo-wide include path.

## Changes to the Lua sources

Everything is marked `PTC` in the source.
- `luaconf.h`, "Local configuration" section, switched on by `LUA_PTC` (both platforms) and `LUA_PTC_NOFILE` (Pi):
  - number formatting and parsing go to `pmath.c`;
  - math functions are redirected to `pm_*`;
  - seeds are fixed instead of using `time()` or addresses;
  - `print()` output goes to `ptclua_write`;
  - on the Pi, `pjmp_*` replaces setjmp/longjmp, ctype and `strcoll` are simple ASCII macros, and `loadfile`/`dofile` return an error.
- `lauxlib.c`: file loading, `luaL_fileresult`/`luaL_execresult` and the malloc-based `luaL_newstate` are compiled out under `LUA_PTC_NOFILE`.
- `lmathlib.c`: `math.random` starts from a fixed seed under `LUA_PTC`, so the host mirror and the Pi draw the same numbers.

## Pi requirements

No C library. Lua needs only what `lib/` already has (`memcpy`, `memset`, `strlen`, `strstr`, `printk`, `kalloc`), plus `luaport.c` and libgcc. Libgcc is the compiler's arithmetic helper library, and every Pi binary now links it (`scripts/Makefile.ld`). Only binaries that use Lua link `lua/`; so far that is `pos/luatest.bin`.

## Determinism

- **Same math and text on both sides.** The host links the same `pmath.c`, not its libm, so math and number text are bit-identical with the Pi's.
- **Same floating-point steps.** The Pi uses soft-float doubles and the host uses SSE2, both IEEE round-to-nearest. Lua is built with `-ffp-contract=off`, so no fused multiply-add changes rounding.
- **Checked against libm.** `tests/luatest.c` compares `pmath.c` with the host's libm: within 1–2 ulp, `sqrt` exact. Formatting and parsing are exact.

## Tests

- `make -C tests check` runs `tests/luatest.c` on the host.
- On the Pi: `make -C pos luatest && pi --reboot pos/luatest.bin < /dev/null`. It prints the same bench twice, first with caches as the bootloader left them, then with the instruction cache on.
