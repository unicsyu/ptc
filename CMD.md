# PTC command line

Spec for the console command line. Design decisions and their reasoning are recorded in `DESIGN_QA.md`
(question IDs like E9, G6, F16 refer to it). All open questions were resolved in round 3.

The model is absolute cues, live output (no blind), and EOS-style syntax.

## 1. Keys

### Tokens

The command buffer holds one byte per key, and that byte string is exactly what gets sent to the Pi.
Letters are **case-sensitive**: uppercase means Shift+letter.

| key | token | key | token | key | token |
|---|---|---|---|---|---|
| `c` | Chan | `r` | Record | `i` | Color |
| `t` | Thru | `u` | Update | `l` | Pos |
| `a` | At | `g` | Goto Cue (one token) | `k` | Focus |
| `+` | And (list) | `m` | Move | `f` | Full |
| `q` | Cue | `d` | Delete | `o` | Out |
| `p` | Patch | `s` | Save | `T` | Time |
| `S` | Load | `D` | Default | `R` | Range |
| `C` | Copy | `e` | Effect | `E` | Load Effect |
| `b` | Bump | | | | |
| `0`–`9` | digit | `.` | decimal point | Space | number separator |

`w` is Wheel (type definitions only, see §4). Free keys: `h j n v x z`, the rest of the Shift layer, arrows (scroll only), Tab, Home/End, keypad.

### Editing and immediate keys

These keys never enter the buffer.

| key | effect |
|---|---|
| Enter | Submit the line (see §5). If the line is waiting for a confirm, Enter confirms. |
| Esc | Clear the line. On an empty line, clear the selection (sends a clear-selection command). If waiting for a confirm, Esc cancels. |
| Backspace | Delete the last byte (a keyword, digit, `.` or space). On a line already marked ◆, clear it. |
| PgDn / PgUp | Next / Previous cue. Sent immediately; the line is left untouched. |
| Pause | Bump the current cue: fire its effects again (e.g. a flash). Sent immediately as `b`; the line is left untouched. |
| F1–F4 | Tabs: Live, Cue List, Patch, DMX Output. F3 on the Patch tab switches its sub-view (Channels / Types / Effects). |
| ↑ ↓ | Scroll the active tab by one row |
| ← → | Patch tab: Channels / Types / Effects sub-view |
| Ctrl+F / Ctrl+B | Scroll a page down / up |
| F10 | Debug: show the raw key bytes under the command line (U12) |
| F11 | The hit: Bump Cue 99 (`bq99`), where a show keeps its hit (the final's: a white flash on everything, `fx/13-hit.lua`). Sent immediately. Like the X-Touch's F1. |
| F9 | Tap tempo (like the X-Touch's Click): effects read the beat (FX.md §3.2). The tempo shows in the status bar, with a square that flashes on each beat. |
| F12 | Bootload the Pi (host only): runs `$PTC_BOOT_CMD` (default `pi --reboot <repo>/main.bin`, which power-cycles the Pi first) with stdin = `/dev/null`, and reads the tty from its output. |

Next and Prev travel on the wire as the internal tokens `>` and `<`. Clear-selection is `!`. None of the three can be typed.

## 2. Grammar

Spaces are only meaningful **between two numbers**, where they separate them. A space anywhere else is ignored, and so is a repeated space.

```ebnf
line        = select | actions | effect_line | cue_cmd | patch_cmd | delete_cmd | copy_cmd | file_cmd | fx_load | bump ;

(* channels: selection + live actions *)
select      = "c" chanlist [ actions ] ;           (* no actions = select only *)
actions     = action { action } [ time ] ;         (* no leading "c" = applies to the current selection *)
action      = "a" level
            | "i" pct " " pct " " pct [ " " pct ]  (* R G B [W], percent *)
            | "l" deg " " deg                      (* pan tilt, degrees 0..range *)
            | "k" pct ;                            (* focus, percent *)
level       = pct | "f" | "o" ;                    (* At 50 / At Full / At Out *)
chanlist    = span { "+" span } ;
span        = int [ "t" int ] ;                    (* reversed spans are valid *)
time        = "T" decimal ;                        (* seconds; must end the line *)

(* effects, FX.md *)
effect_line = [ "c" chanlist ] "e" effect ;        (* no "c" = on the current selection *)
effect      = "o" [ time ]                         (* Effect Out: stop every effect on these channels *)
            | int "o" [ time ]                     (* Effect n Out: stop effect n on them *)
            | int { " " param } [ time ] ;         (* Effect n: start it, or change its parameters *)
param       = decimal | "." digit { digit } | "." ; (* a lone "." keeps that parameter *)
fx_load     = "E" int ;                            (* Load Effect: <repo>/fx/NN-*.lua into slot n *)
bump        = "b" [ "q" cuenum ] ;                 (* Bump [Cue n]: fire its effects again; no cue = current (Pause key) *)

(* cues *)
cue_cmd     = "r" "q" cuenum [ time ]              (* Record Cue *)
            | "u" "q" cuenum [ time ]              (* Update Cue *)
            | "g" cuenum [ time ]                  (* Goto Cue *)
            | "m" "q" cuenum " " cuenum ;          (* Move Cue from to *)
cuenum      = int [ "." int [ "." int ] ] ;

(* patch *)
patch_cmd   = "p" "c" chanlist " " int "a" int     (* Patch Chan <list> <type> At <address> *)
            | "p" int typeattr { typeattr } ;      (* define/edit type <int>; several attributes per line *)
typeattr    = "c" int                              (* total channel count, mandatory before use *)
            | "a" int                              (* dimmer offset *)
            | "i" int " " int " " int [ " " int ]  (* R G B [W] offsets *)
            | "l" int " " int [ "R" int " " int ]  (* pan tilt offsets [pan-range tilt-range] *)
            | "k" int                              (* focus offset *)
            | "D" int " " int                      (* default: offset, raw DMX value *)
            | "w" int " " wheelent { "+" wheelent } ; (* color wheel: offset, then its colors *)
wheelent    = int " " pct " " pct " " pct ;        (* DMX value, then roughly what it looks like, R G B % *)

delete_cmd  = "d" "c" chanlist                     (* unpatch channels *)
            | "d" "q" cuenum
            | "d" "p" int ;                        (* delete type *)

copy_cmd    = "C" "q" cuenum "q" cuenum            (* Copy Cue <from> Cue <to> *)
            | "C" "c" int "c" chanlist ;           (* Copy Chan <source> Chan <targets> *)

file_cmd    = "s" int                              (* Save slot *)
            | "S" int ;                            (* Load slot *)

int         = digit { digit } ;
decimal     = int [ "." digit { digit } ] ;
```

Examples (keys, then display):

| keys | display |
|---|---|
| `c1t5a50` | Chan 1 Thru 5 At 50 |
| `c1+3+7t9af` | Chan 1 + 3 + 7 Thru 9 At Full |
| `a30T2.5` | At 30 Time 2.5 (on the selection) |
| `c2i100 0 50l90 45` | Chan 2 Color 100 0 50 Pos 90 45 |
| `rq1.5T3` | Record Cue 1.5 Time 3 |
| `g2T0` | Goto Cue 2 Time 0 |
| `mq1 2` | Move Cue 1 2 |
| `p1c12a1i3 4 5l6 7R540 270D8 255` | Patch 1 Chan 12 At 1 Color 3 4 5 Pos 6 7 Range 540 270 Default 8 255 |
| `pc1t4 1a101` | Patch Chan 1 Thru 4 1 At 101 |
| `dq3` | Delete Cue 3 |
| `Cq1q3` | Copy Cue 1 Cue 3 |
| `Cc1c3t5` | Copy Chan 1 Chan 3 Thru 5 |
| `s3` / `S3` | Save 3 / Load 3 |
| `c1t12e1 2 80` | Chan 1 Thru 12 Effect 1 2 80 |
| `e1 . 60` | Effect 1 . 60 (keep the first parameter, set the second) |
| `c5eoT2` | Chan 5 Effect Out Time 2 |
| `E1` | Load Effect 1 |
| `bq4` | Bump Cue 4 (Pause = Bump the current cue) |

## 3. Values and ranges

| item | range | storage | out of range |
|---|---|---|---|
| channel | 1–999 | index into `chan[1000]` | error |
| type | 1–32 | index into `types[33]` | error |
| DMX address | 1–512, and the fixture must fit (`addr + count - 1 ≤ 512`) | | error |
| At / Focus | 0–100 %, Full = 100, Out = 0 | 0–255 | clamp |
| Color R G B W | 0–100 % | 0–255 | clamp |
| Pos pan/tilt | 0–range degrees (default range 540 × 270) | 0–255 | clamp |
| Default value | 0–255 raw DMX | 0–255 | clamp |
| offsets | 1–chan count of the type | | error |
| cue number | each part 0–999, encoded `x·10⁶ + y·10³ + z`; cue 0 is invalid | uint32 | error |
| time | seconds, decimals allowed | ms in uint32 | |

Cue numbers: `1` = 1.0.0 and `1.5` = 1.5.0. The display trims trailing `.0`.

Clamping is done **on the host while typing**: the buffer is rewritten (`a150` → `a100`) and a warning tip is shown (F17). The Pi clamps as well, as a defensive measure.

## 4. Semantics

### Selection (F16)
- A line starting with `Chan` sets the selection (in the order written) and keeps it.
- A line starting with an action uses the current selection. If nothing is selected: error "no channels selected".
- After a ◆ (completed) line, typing an action starts a new line on the current selection.
- The selection is Pi state; the host mirrors it.

### Live actions
- Every action writes live output and marks the property **manual**.
- Without `Time`, it snaps. With `Time t`, it fades over t seconds, and Time applies to every action on the line.
- An action cancels any fade running on the same channel property.
- Channels in the list that aren't patched are skipped, with a warning. So are properties a fixture lacks.
- Color with three values on an RGBW fixture sets W to 0. A fourth value on an RGB fixture is dropped, with a warning.
- **Copy Chan s Chan list** copies channel s's live values (fade targets) onto each target, snapping, as manual values, for the properties both fixtures have. Pan and tilt copy in degrees, so different ranges keep the same angle (clamped to the target's range). The targets become the selection. An unpatched source is an error; unpatched targets are skipped with a warning.

### Cues
- **Record Cue n [Time t]** snapshots every patched channel × every mapped property. The default time is 3 s.
  It clears all manual flags, and n becomes the current cue. Recording onto an existing cue asks for confirmation.
- **Update Cue n** re-snapshots the live state into an existing cue (no confirm) and keeps its time. **Update Cue n Time t** changes only the time.
  Both fail if cue n doesn't exist.
- **Goto Cue n [Time t]** fades every stored value to cue n over the cue's time, or over t if given.
  It clears the manual flags on the properties it touches. Stored values for unpatched channels are ignored.
- **Next / Prev** go to the adjacent cue in number order, using the time of the target cue. At either end they do nothing.
- **Move Cue a b** renumbers a cue and keeps the list sorted. Moving onto an existing cue asks for confirmation.
- **Copy Cue a Cue b** duplicates cue a (its values and time) as cue b. Copying onto an existing cue asks for confirmation. Live output and the current cue do not change.
- **Delete Cue n** removes it. If n is the current cue, the current cue resets to none (E37).
- While any manual flag is set, or an effect was started or stopped by hand since the last Record/Update/Goto, the current cue is shown as *modified*.
- **Effects in cues** (FX.md §6): Record and Update also store the running effects (definition, channels in order, parameters; a parameter mid-fade is stored at its target). Copy Cue copies them.
  Goto, Next and Prev, over the cue time:
  - an effect the cue has that already runs on exactly the same channels keeps running (same phase), and its parameters fade to the cue's;
  - the cue's other effects start, fading in;
  - running effects the cue doesn't have fade out. A cue without effects stops them all.
  - the effects then stack in the cue's recorded order (those fading out underneath), whatever order they ran in before.
  - An effect whose definition is no longer loaded is skipped.

### Patch
- A type is the source of truth. A fixture stores only `{type, address}`, so editing a type takes effect live (E9).
- `Chan <total>` must be set before a type can be patched.
- `Patch Chan <list> <type> At <addr>` assigns addresses `addr`, `addr + count`, ... in the order the channels were written.
  Re-patching a channel asks for confirmation. Overlapping addresses are allowed, with a warning.
- `Delete Chan` unpatches. The channel's values stay in cues and come back if it is re-patched (E5).
- `Delete Patch <type>`: fixtures of a deleted type are ignored in output and in the UI until the type is redefined (E16).
- Defaults (`D`) are always output and never stored in cues.
- **Color wheels** (`w`): a type can list its wheel colors, e.g. `p3w5 5 100 100 100+15 100 0 0` (wheel on slot 5; DMX 5 is white, 15 is red). Up to 16 entries; a new `w` replaces the whole table.
  - A wheel fixture takes Color like an RGB fixture: `c2i100 0 0` stores R/G/B/W on the channel (and in cues). The output sends the DMX value of the nearest wheel entry.
  - Matching compares hue and saturation, not brightness, since a wheel cannot dim. Color 0 0 0 counts as open white. W is mixed in, like on the swatch.
  - The wheel always moves at once, to the fade's target color. It never passes through other colors during a timed fade.
  - Pick each entry's DMX value from the middle of its range, and leave out split colors and the spin range, so the engine never sends them.
  - A type may have RGB channels and a wheel at the same time; both are driven.

### Effects
Effects are Lua scripts; the format, blending and stacking are in `FX.md`.
- `Load Effect n` reads `<repo>/fx/NN-*.lua` (NN = n with two digits, e.g. `fx/01-wave.lua`) into slot n. A script with an error is reported with its file and line, and the slot keeps its previous script. Running effects of that slot use the new script at once.
- `Effect n p1 p2 ...` starts effect n on the channels, with parameters in the order the script declares them; the tip line names them and marks the next one in brackets.
  - Parameters left out keep their current value on a running effect, or take the default. A lone `.` keeps a parameter and moves on to the next one. Values outside the script's min/max are clamped, with a warning.
  - On exactly the channels it already runs on, the effect keeps running (same phase) with the new parameters. An effect whose script says `retrigger = true` (e.g. `fx/06-flash.lua`) starts over instead, so `c20e6` fires the flash again; a Goto into a cue that has it fires it too. On some of them, those channels move to a new run of the effect, which starts from its current parameters.
  - Effects on the same property stack in the order they were started. Unpatched channels are skipped.
  - `Time t` fades the effect in. On a running effect (same channels), it fades the parameters to their new values instead.
- **Bump** (`b`, or the Pause key for the current cue): `Bump Cue n` fires cue n's effects again, now, on top of what is running. Effects already running on the same channels restart at t = 0 with the cue's parameters; the cue's other effects start at once (no fade). Values and the current cue don't change, so from the rainbow cue `bq4` adds cue 4's flash. Bumping effects that weren't running marks the cue modified; `Effect Out` stops them. A cue without effects only warns.
- `Effect Out` stops every effect on the channels; `Effect n Out` only effect n. `Time t` fades out.
- A script error, or more than 10,000 Lua instructions in one frame, stops that effect only. Its channels return to their cue/manual values.
- Effects never change the stored values: cues and Copy Chan see the values under the effects. The Live tab shows the output, in magenta where an effect drives it.
- Show files and the link carry the effects (wire format 4): definitions with their script text, running effects, and the effects in cues. Connected, `Load Effect` reads the file on the host and sends the text to the Pi (`LM_FXDEF`), which compiles it and answers like any command. The host mirror runs the same scripts, so its view matches the stage.

### Files
`Save n` / `Load n` use numbered show slots 1–99 (`SHOWn.PTC`, the show in `wire.h` format).
- Connected: the Pi writes to or reads from the root directory of its SD card's FAT32 partition. Every save is read back and compared before it reports OK. On Save, the host writes the STATE bytes the Pi sent just before its RESULT to `<repo>/shows/SHOWn.PTC`.
- Offline: the host uses only its local `shows/`.
- Save asks before overwriting an existing slot; Load always asks; Load of a missing slot is an error and changes nothing.
- A loaded show keeps the engine's version counting up, so a connected host always sees the change.
- The command line waits up to 10 s for a Save/Load reply (1 s for everything else). A save takes about 0.1 s on the Pi; the card is initialized once at boot (about 2 s).

## 5. Preview vs. execution

A single parser (`engine/`, compiled for both host and Pi) runs over the byte string. It reports a state and a message:

| state | meaning | host display | Enter |
|---|---|---|---|
| INCOMPLETE | a valid prefix | `expects: …` hint | blocked |
| SYNTAX | an invalid token at position k | red error | blocked |
| WARN | complete, with a semantic issue (unpatched, missing cue, will overwrite, clamped) | yellow tip | allowed |
| OK | complete | none | allowed |

- **Host (connected):** preview only. Enter sends `CMD(seq, bytes)` and locks input until the Pi's `RESULT` and the state update after it arrive, or for at most 1 s; after that, it shows a "no reply" warning.
  - On OK, the line gets a ◆.
  - `NEED_CONFIRM` shows the Pi's prompt. Enter resends with the confirm flag; Esc cancels.
  - On an error, the line stays for editing.
- **Host (offline):** Enter executes on the local engine. On reconnect, the user is asked whether to keep the Pi's show or upload the local one (F20).
- **Pi:** re-parses and re-validates against the true state, executes, and replies `OK`, `WARN(text)`, `ERR(text)` or `NEED_CONFIRM(text)`.

Confirms: Record or Move onto an existing cue, re-patching a channel, Delete (cue, chan or type), Save over an existing slot, Load.

## 6. Screen

The UI is in `gui/` (platform independent, 1280×720 logical, 8×16 font). Top to bottom:

1. **Tab strip**: F1 Live, F2 Cue List, F3 Patch (sub-view shown in the label), F4 DMX Output.
2. **Status bar**: the link (a red `OFFLINE: local engine` pill when there is no Pi, U10), current cue (`(modified)` when any manual value is set), next cue, a fade progress bar, the selection, Pi uptime and DMX frame rate.
3. **Tab content**:
   - **Live**: one tile per patched channel, in channel order: number (highlighted when selected), intensity (`FL` = 255, otherwise percent), color swatch and Focus, Pos in degrees. The values are the output. Values are magenta when an effect drives them (the header then says `fx`), red when set manually since the last cue, blue while fading up and green while fading down (F26); white otherwise.
   - **Cue List**: on the right, **Running effects**: each running effect in stacking order with its channels, state (running, fading in/out, stopped by an error) and current parameters; in red, `changed` when its parameters differ from the current cue's and `not in cue` when the current cue doesn't have it (what an Update would store). On the left, the cues: number, time, value count (`+n fx` when the cue has effects); the current cue is highlighted with its fade progress and `modified` flag, the next cue is marked `N`.
   - **Patch**: three sub-views, switched with Left/Right or F3: Channels (chan, type, address, slot range, properties), Types (channel count, offset per property, pan/tilt range, defaults) and Effects (the loaded definitions with their file, what they write and how, and their parameters with default and range; then the running effects in stacking order with their channels, current parameters and state: running, fading in, fading out, stopped by an error). Channels of an undefined type are shown in red (E16); a definition that doesn't compile is red.
   - **DMX Output**: all 512 slots, 32 per row, each cell colored by the channel that owns it; the owner's number marks its first slot. Overlapping fixtures are red.
4. **Command area**: the tip or reply (green OK, yellow warn/confirm, red error, grey hint; for Effect, the effect's parameters), then the line in words after `Live:` (`Confirm (Enter/Esc):` while confirming), with ◆ once executed. A line too long for the screen shows its end. Below it, in red, the last script error while an effect is stopped by it (until it is reloaded or stopped).

Strings drawn by the GUI may carry ANSI SGR color codes (`\x1b[<n>m`, n = 0, 39, 30–37, 90–97; F27).

The host window scale is `--scale N` or `$PTC_SCALE` (default: 2 if the screen fits it, else 1; H4).

## 7. Host link

The Pi boots on the mini UART (bootloader), then moves the pins to the PL011 at the same 1152000 baud, so the same USB adapter keeps working. Everything the Pi prints after that travels as LOG frames; the host prints them and appends them to `pi.log`.

Frame: `'P' 'T' | u8 type | u8 seq | u16 len | payload | u32 crc32` (little-endian; the CRC covers type..payload). Bad frames are dropped and counted, never retransmitted (C9).

| type | direction | payload | notes |
|---|---|---|---|
| CMD | host → Pi | u8 flags (1 confirmed, 2 immediate), key bytes | answered by one RESULT with the same seq |
| PING | host → Pi | — | every 1 s; answered by PONG |
| STATE_REQ | host → Pi | — | Pi sends STATE |
| UPLOAD | host → Pi | u32 total, u32 offset, bytes | replaces the Pi's show (F20); RESULT for the last chunk |
| RESULT | Pi → host | u8 status, u32 version, message | sent after the STATE it caused (F19) |
| STATE | Pi → host | u32 version, u32 total, u32 offset, bytes | the show in `wire.h` format, 1 KB chunks; every 5 s and after every change |
| LIVE | Pi → host | u32 version, u32 current cue, u16 n, DMX[n] | ~10 Hz; the DMX tab shows these values when connected |
| LOG | Pi → host | text | all `printk` output (C3) |
| PONG | Pi → host | u32 uptime ms, u32 DMX Hz, u32 version | status bar |
| OP | host → Pi | a live operation (`engine.h` `LO_*`) | from a control surface (§8); no RESULT, the next STATE shows it |

Running fades travel inside STATE as elapsed/remaining times, so the host's mirror animates them on its own clock.

Host behavior:
- **Startup:** finds the tty with `pi --list` (`$PTC_LIST_CMD` overrides) and pings it. No answer within 3 s: shown as offline, with the reason.
- **Connected:** the mirror takes the Pi's show. Lines go to the Pi, and the line unlocks on RESULT (or after 1 s with "no reply").
- **Offline:** lines run on the local engine. When the Pi then connects and there were offline changes, a prompt asks: **Enter** uses the Pi's show, **F8** uploads this computer's show.
- **`host.elf --keys SCRIPT [--shots DIR]`** plays keys after start (`{Enter}`, `{F2}`, `{wait 500}`, `{shot name}`, `{quit}`, ...), for demos and tests without a keyboard.
- **`host/ptcctl.host.elf [--boot] [--yes] ARGS...`** runs command lines against the Pi from the shell and prints results (`?dmx 1 16`, `?show`, `~1000` to wait).

## 8. Control surface (Behringer X-Touch)

Any Mackie Control unit works; the X-Touch must be in **MC** mode with the USB interface. The host finds it in `/proc/asound/cards` ("X-Touch") and opens `/dev/snd/midiC<card>D0` (`$PTC_MIDI` names another device), and reopens it every 2 s if unplugged. The mapping is `engine/src/surface.c`, platform independent (for the Pi later, over USB-MIDI); `tests/surftest.c` covers it.

| X-Touch | Console |
|---|---|
| Faders 1–8 | intensity of the channel on that strip, by hand (manual, like `c n a v`): only while touched |
| Global View | the faders show channel banks (off) or the selection, in selection order (lit) |
| Bank ◀ ▶ / Channel ◀ ▶ | page the faders by 8 / by 1 |
| Select | select that channel; **Shift**+Select adds or removes it (bank mode) |
| Mute | channel to 0; again: back to the level before |
| Master fader | **manual crossfade** to the next cue (Flip off) or the previous one (Flip lit) |
| ▶▶ Fast forward / ◀◀ Rewind | Next / Prev |
| ▶ Play | Bump (like Pause) |
| ■ Stop | Blackout on/off (blinks while on) |
| ● Record | Update the current cue (lit while modified) |
| Jog wheel | pan of the selected channels; tilt while **Scrub** is lit; the tempo (0.1 BPM per step) while **Shift** is held |
| F1 | **the hit**: Bump Cue 99, like F11 on the console |
| Click | **tap tempo**: two or more taps set the BPM, each tap lands on a beat, the first of a sequence (after 2 s without taps) on a bar. Flashes on each beat |

- **Motors** follow the live levels (cues, fades, typed commands, other faders), except under a hand: a held fader is never moved, and the surface ignores fader messages from a fader nobody touches.
- **Scribble strips:** channel number on top, level in % below (`MUTE`, `no dim`, or `-` when not patched). The backlight is the fixture's live color (white without color; off when no channel is patched there). The 10-digit display shows the tempo in BPM (left three digits) and the current cue (right), the 2-digit one the bank number (`SE` for selection mode).
- **Manual crossfade:** moving the master from the bottom starts a Goto to the next cue whose fades follow the fader instead of the clock (values, effect parameters, effects fading in and out). At the top the cue is complete; the master then ignores itself until released, and the motor brings it back to 0. Let go half way and it stays there, held. A Goto (typed, Next, Prev) takes over from wherever it is. On screen: `Master n%` in the status bar and `current, master n%` in the Cue List.
- **Blackout** only changes the output: intensity 0 (the dimmer, or R/G/B/W on a fixture without one). Values, cues and the screen's levels are untouched; the status bar shows **BLACKOUT**.
- **Connected,** each action goes to the Pi as an OP frame and is applied to the mirror at once; Next/Prev/Bump/Update go as immediate lines. Blackout and the crossfade are saved and synced (wire format 5), and so is the tempo (format 6: BPM and the beat phase, rebuilt against the receiver's clock).

