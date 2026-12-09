# PTC Design Q&A

Raw record of design decisions. Each question has context and a suggestion; write the answer under **A:**.
"Suggested" is only a starting point. Leave an answer blank if it's undecided, and write "skip" if it doesn't matter yet.

## 0. Already decided (2026-11-23)

- Prev/Next cue are **Page Up / Page Down**, not Backspace/Space.
- `g` is the full "Go To Cue", EOS-style (one key, no `q` after it).
- `u` no longer means Focus; Focus gets a different key (see G3).
- Enter never executes locally. The whole command string is sent to the Pi, and the Pi does the final evaluation and replies.
- The host engine only gives tips while typing (syntax errors, object not found, ...). Its state lags the Pi's.
- Preview and execution should be **one state machine**, with execution as a mode of it.
- Every channel command goes live immediately. There is no blind mode.
- Channel numbering and fixture types still need design (sections 1–2 below).
- Record Cue gets an optional fade-time parameter.
- The host↔Pi transport is UART. The existing serialization code is meant for it.
- Cues are absolute: each cue is a complete state.

---

## 1. Engine design choices

### Channels (logical fixture numbers)

**E1. Channel number range.** Channels are logical numbers (Chan 1, Chan 101, ...), separate from DMX addresses. What is the maximum? A fixed lookup table `device_t *chan[MAX_CHAN+1]` gives O(1) lookup and costs 4 bytes per slot.
Suggested: 999.

**A:** Yeah since we only have 1 universe, 999 makes sense

**E2. One fixture per channel?** Can one channel number control more than one fixture (EOS "multi-part" or "two lamps on chan 5")? Or is it strictly one channel = one fixture?
Suggested: strictly one-to-one.

**A:** This does not really matter? I think we can assume 1 chan is one logical DMX fixture, but the real setup may have lights with the same address.

**E3. Lookup structure.** Options: (a) a fixed array indexed by channel number, (b) a sorted linked list keyed by channel, (c) both: the array for lookup and the list for serialization and iteration.
Suggested: (c).

**A:** (a) but need smart ways to handle sparse channels and iteration for serialization.

**E4. What cues reference.** Transitions should reference the **channel number** and a **property** (not a DMX address, not a list position), so re-patching a channel to a new address or type keeps its cues valid. Agree?

**A:** sounds good

**E5. Delete Chan vs. cue data.** When a channel is deleted from the patch, what happens to its values stored in cues? (a) Kept but ignored at playback, and they come back if it's re-patched. (b) Removed from every cue. (c) Refuse the delete while cues reference it.
Suggested: (a).

**A:** a

**E6. Re-patching a channel that already exists.** `Patch Chan 5 ...` when chan 5 is already patched: silently overwrite, overwrite with a tip warning, or reject?
Suggested: overwrite, with a host tip "chan 5 already patched, will re-patch".

**A:** `Patch Chan 5 ... Enter` -> Engine: Overwrite? -> Enter = confirm (EOS-style confirmation)

**E7. Overlapping DMX addresses.** Two channels patched onto overlapping DMX slots: allow (last one written wins), warn, or reject?
Suggested: allow, with a warning tip.

**A:** Allow, with a warning tip.

### Fixture types

**E8. Type identity.** Types are referred to by number (`Patch 1 ...`). What's the maximum number of types? Do types get a name, for the UI?
Suggested: up to 32 types, number only for now.

**A:** Sounds good

**E9. Type is the source of truth.** A device stores only `{chan, type_id, dmx_address}`, and its channel map comes from the type. Editing a type then changes every fixture of that type immediately. Agree? (The alternative is copying the map into each device at patch time, so later edits to the type don't apply.)

**A:** Yes!

**E10. Property offsets.** What do Color and Pos patch to?
- (a) Explicit, one offset per component: `Patch 1 Color 3 4 5`, `Patch 1 Pos 6 7`.
- (b) A single start offset, with R, G, B (or pan, tilt) on consecutive channels after it.

Suggested: (a), which mirrors the value counts of `Chan .. Color R G B` and `Chan .. Pos X Y`.

**A:** Sounds good, since they are not necessarily consecutive in the DMX address space.

**E11. Supported properties.** The engine enum has DIMMER, PAN, TILT, COLOR, GOBOS, FOCUS, SHUTTER, APERTURE, TEMPERATURE, C_RED/GREEN/BLUE/WHITE, but CMD.md only exposes At, Color (RGB), Pos and Focus. Keep only those four groups for now and trim the enum? Or keep the enum and add the others later? Is White (RGBW) needed?

**A:** White is actually good to have! but let's keep the rest as optional for now

**E12. Default values for unmapped channels.** Many moving heads stay dark unless some channel (shutter, lamp, dimmer mode) sits at a specific value. That's why `findchan.c` exists. Should a type carry fixed defaults for such channels, e.g. `Patch 1 Default <offset> <value>`? Those values would always be output and never stored in cues.
Suggested: yes.

**A:** Yes please do!

**E13. 16-bit properties.** Should pan, tilt or dimmer support coarse+fine channel pairs, now or later? If later, the representation should leave room for it (values stored as 16-bit internally?).

**A:** Not now I guess

**E14. Channel count of a type.** By default, `chan_count` = the highest mapped offset (including defaults). `[Chan <total>]` overrides it, for fixtures with unused trailing channels. It's needed for the auto-increment in `Patch Chan 1 Thru 4 <type> <addr>`. Agree? Is `Chan` the right keyword to reuse for "total channels"?

**A:** I think there's way to specify total channels in my patching scheme? Let's mandate it instead of optional

**E15. Editing types that are in use.** If type 1 is in use and you change `Patch 1 Color ...`, the change applies live (per E9). Should the patch addresses of fixtures auto-shift if `chan_count` grows and they now overlap, or stay put?
Suggested: stay put, warn about overlap.

**A:** Whichever easiest, only crazy people will do a patch mid-show

**E16. Deleting and listing types.** Need `Delete Patch <type>` (or similar)? What if fixtures still use the type?

**A:** Yeah... tricky one, we want to have that, and it depends on if we are patching by reference. If so, just ignore in the show enumeration

### Values and units

**E17. At / Focus units.** Percent 0–100, mapped to 0–255? Allow decimals (`At 50.5`)? Is the stored value a percent or 0–255?
Suggested: input as an integer percent; store 0–255 internally; display percent.

**A:** Yes!

**E18. Color units.** R G B as 0–255, or as percent?

**A:** Either works, use EOS-style

**E19. Pos units.** Raw 0–255, percent, or degrees (which would need a pan/tilt range per type)?

**A:** Let's do degrees actually.

**E20. Full / Out shortcuts.** EOS has `Full` (100%) and `Out` (0%). Wanted? (They would need keys.)

**A:** Oh yes! then we need f for full and o for out... need to remap

### Live output and fades

**E21. Manual change during a fade.** A channel command on a property that's mid-fade from a cue: the manual value wins immediately and that property's fade is cancelled. Agree?

**A:** Yes!

**E22. Manual commands: snap or fade?** Do `Chan .. At 50` changes snap instantly, or fade over some "manual time"?
Suggested: snap.

**A:** Snap, unless a time is specified (currently not in there, need keyword Time, just like EOS)

**E23. Fade storage.** I suggest replacing the `active_transitions` linked list with per-device, per-property fade slots (`start_val`, `target`, `start_tick`, `end_tick`). No allocation in the tick path, no dangling pointers into deleted cues, and only one fade per property at a time. Agree?

**A:** Sounds good! Better design!

**E24. Fade curve.** Linear (as now), or something like S-curve? Is it the same curve for every property?

**A:** All linear for now

**E25. Split timing.** Are a single fade time per cue enough, or do you want separate up/down times, delays, follows, or auto-follow?
Suggested: single time only, for now.

**A:** Single for now, will do more later

### Cues

**E26. Cue number encoding.** `x.y.z` with each part < 1000, encoded as `x*1000^2 + y*1000 + z` (max about 1e9, fits uint32). Cue 0 = "no cue". Is a 3-level depth really needed, or is `x.y` enough?

**A:** EOS does 3 level, and we use like 10 bits per level so should still fit in a uint32. Indexing may be hard tho...

**E27. Short cue numbers.** Typing `1` means 1.0.0 and `1.5` means 1.5.0, and the display trims trailing `.0`. Correct?

**A:** Yes!

**E28. Record: what gets captured.** Absolute mode: a snapshot of **every patched channel × every mapped property**? Or only channels that are non-zero / have been touched?
Suggested: every patched channel, every mapped property.

**A:** Every patched channel, Every mapped property

**E29. Record onto an existing cue.** Overwrite silently, overwrite with a tip, or reject (requiring Delete first)?

**A:** EOS style confirm

**E30. Default fade time.** When `Record Cue x` is given without a time: 0 s, a fixed default (e.g. 3 s), or a configurable show setting?

**A:** Fixed default, e.g., 3 s

**E31. Fade-time units and range.** Seconds with decimals (`2.5`), stored as ms in uint32? Is there a maximum?

**A:** Seconds with decimals, stored as ms in uint32.

**E32. Changing a cue's time later.** Is there a way to change just the time without re-recording (e.g. `Cue 5 Time 3`)? Or is re-recording the only way?

**A:** Yes, `Cue 5 Time 3` should change just the time without re-recording.

**E33. Goto Cue fade time.** Does `Goto Cue x` use cue x's own time, or a separate fixed "goto time"?

**A:** Just use cue time unless a `Time` keyword specifies time.

**E34. Next / Prev fade time.** Does Next use the target cue's time? Prev: the target's time, the time of the cue you're leaving, or a fixed back-time?

**A:** Time of whichever cue transitioned into

**E35. Next at the end / Prev at the start.** Do nothing, wrap around, or report an error?

**A:** Nothing.

**E36. Current cue after manual changes.** After a manual channel change, does the current cue still show as current, marked "modified"? Is there anything else to it?

**A:** Mark it.

**E37. Deleting the current cue.** Keep `current_cue_number` pointing at a cue that no longer exists (so Next still works off its number), or reset it?

**A:** Everything is manual now, reset to no cue.

**E38. Move Cue onto an existing number.** Reject, or overwrite?

**A:** EOS style confirm for overwrite

**E39. Multiple cue lists.** `cue_list_t` has a name, which suggests more than one list. Is it single list only, or is multi-list planned?

**A:** Let's do single list for now, but leave room for multi-list in the future.

### Engine scheduling

**E40. Tick rate and deadline.** The engine README says the engine "should run in a different thread … with a deadline." On the Pi, it's currently one loop with `delay_us(10000)`. Is a single cooperative loop OK (tick, then UART poll, then render DMX), or do you want timer interrupts or a scheduler?

**A:** Yes! But as the engine state goes bigger, we should use DMA to bang it out to the host

**E41. Tick time base.** On the Pi, `timer_get_msec()` is `usec >> 10` (1.024 ms). It wraps after about 49 days. Fix it to real ms?

**A:** This is fine.

**E42. Persistence.** Save/load the show to the SD card (EMMC/FAT drivers exist)? Should it autosave after every change, or use explicit Save/Load commands? Load on boot?

**A:** Should have new commands

**E43. Undo.** Wanted, now or ever?

**A:** Not now, too much

---

## 2. Input grammar and key mapping

### Key map

**G1. Current letter map.** c Chan, t Thru, a At, r Record, q Cue, g Goto Cue, d Delete, m Move, p Patch, i Color, o Pos. Keep it as is?

**A:** Keep, and use `y` for time, `f` for full, `o` for out, `k` for focus and `l` for Pos, `s` for save.

**G2. Which commands are single keys.** `g` = Goto Cue (decided). Is `r` the full "Record Cue", and `m` the full "Move Cue"? Or do they take `q` after them (`r q 5`)? `d` has to take an object (`d q 5`, `d c 1`).

**A:** `Goto Cue` is a single Token, represented by `g`, and Record and Move need to take `q` after them (`r q 5`, `m q 5`).

**G3. Focus key.** `f` is unused. Use it for Focus?

**A:** See above

**G4. What `u` is now.** Free it, or reserve it for something (Update)?

**A:** Reserve if not used

**G5. Time key.** Needed for `Record Cue x Time t`. Candidates: `e`, `/`, `l`.

**A:** `y` for time, and if getting shifted is easy, let's use `T` instead.

**G6. Number separator.** Multi-value arguments need one: `Color 255 0 128`, `Pos 10 20`, `Move Cue 1 2`, `Patch Chan 1 Thru 4 <type> <addr>`. Space is free now that Prev/Next moved to PgUp/PgDn. Use Space?

**A:** Let's do the EOS style? I don't have a preference

**G7. List separator.** `,` as in CMD.md, or EOS-style `+` (and `-` for "except")?

**A:** + is good, - may be too much

**G8. Decimal point.** `.` for cue parts and fade time. Confirm.

**A:** Yes

**G9. Uppercase / Shift.** Is Shift meaningful (e.g. Shift+letter for a second layer of keywords), or should uppercase be treated the same as lowercase?

**A:** See above, will have to use if running out of keys, worried about linux side capture.

**G10. Other keys.** Arrow keys, Tab, Home/End, numeric keypad: do any of them mean something (e.g. keypad digits = digits, keypad Enter = Enter)?

**A:** not mapped yet, can do later as hotkeys

### Editing keys

**G11. Backspace.** Delete the last **token** (a whole keyword, or one digit)?

**A:** Token, and digit, or decimal

**G12. Clear line.** Esc clears the whole command line?

**A:** sounds good! EOS we are approaching!

**G13. Command history.** Recall previous commands (Up/Down arrow)?

**A:** Will be nice, but not if too much work.

**G14. Typing while the Pi is busy.** After Enter, can the next command be typed while waiting for the Pi's reply? Should the line clear immediately on Enter, or only after the Pi replies OK? On an error reply, should the failed line come back for editing?

**A:** NO! since we need updated engine state for tips.

### Grammar

**G15. Exact grammar.** I'll write out a formal grammar (EBNF) from CMD.md once G1–G8 are answered. Is anything in CMD.md wrong or missing beyond what's covered here?

**A:** Sounds good, let's see the grammar first.

**G16. Channel selection without a command.** Is `Chan 1 Thru 5` with no action valid (selecting channels, so the next command applies to the selection, as in EOS)? Or must every line be complete?

**A:** Ahhhhh this will be good to have, but forgot to code in the engine....

**G17. Combined actions.** Allowed on one line, e.g. `Chan 1 At 50 Color 255 0 0`?

**A:** Yes, if grammar is easy

**G18. Reversed ranges.** `Chan 5 Thru 1`: valid (same as 1 Thru 5), or an error?

**A:** Valid, as in EOS

**G19. Range covering unpatched channels.** `Chan 1 Thru 100 At 50` when only some are patched: apply to the patched ones silently, or warn? And if none are patched?

**A:** Ignore and warn

**G20. Property not on a fixture.** `Chan 3 Color ...` where chan 3's type has no Color: skip silently, warn, or fail the whole command?

**A:** Warn since this may be a command covering many channels who may have that.

**G21. Out-of-range values.** `At 150`, `Color 300 ...`: clamp, or syntax/semantic error?

**A:** Clamp with warning, better if fixed in place (update the command?)

**G22. Patch syntax recheck.** CMD.md has `Patch <type> <At/Color/Pos/Focus> <val> [Chan <total>]` to define a type, and `Patch Chan {..} <type> <offset>` to assign channels. Is `<offset>` in the second one the **DMX start address** of the first channel? Should `Chan <total>` be allowed on its own (`Patch 1 Chan 12`)?

**A:** First channel, should be allowed

### Preview / execution state machine

**G23. Error classes.** I'd distinguish:
- *incomplete*: show the tokens that may come next, e.g. `expects: At Color Pos Focus Thru ,`
- *syntax error at token k*
- *semantic warning*: chan not patched, cue missing, will overwrite, ...
- *complete*

Is that enough, and are those the right categories?

**A:** Sounds good, should also do like a color sequence in the GUI like ANSI so that printing color is easy?

**G24. What blocks Enter.** Syntax errors and incomplete lines block sending locally (the parser is the same code on both sides). Semantic warnings don't block, because the Pi decides. Agree?

**A:** Sounds good!

**G25. Tip wording and placement.** One short line, right-aligned in red (as now)? Should "expects: ..." hints appear in a different color from errors?

**A:** Yes, like EOS

**G26. Pi reply display.** Where does the Pi's OK/error for the last command show up, and for how long?

**A:** Same as Tips I think? It will get updated as the next command is being typed

---

## 3. UI

**U1. Screen layout.** Proposal: a top status bar, a tab content area, and a 2–3 line command area at the bottom. OK, or do you have a layout in mind? A sketch is welcome.

**A:** Sounds good

**U2. Tabs.** Proposal: Live (channel grid), Cues (list), Patch (types and channels), DMX (raw 512 slots). Add or remove any?

**A:** Good! Use names closer to EOS

**U3. Tab hotkeys.** F1–F4? Something else? Does the active tab need to be visible all the time (a tab strip)?

**A:** Exactly what I thought! Yes!

**U4. Live tab content.** Per channel: number, intensity %, color swatch, pos, focus? Highlight values that were changed manually since the last cue? Highlight values that are currently fading? Grid or table?

**A:** Do the EOS style, and highlight numbers fading, highlight channs selected.

**U5. Cues tab content.** Number, time, current/next markers. Anything else (e.g. channel count, a label)? Do cues need labels? (That needs text input, which the keyword-letter scheme makes hard.)

**A:** Not now.

**U6. Patch tab content.** Types (offsets per property, defaults, chan count) and channels (chan → type @ address)? One view, or two sub-views?

**A:** Same tab, two sub views.

**U7. DMX tab.** A 512-slot grid of raw values, maybe colored by which channel owns each slot?

**A:** Yes, and color by channel ownership.

**U8. Scrolling.** Large patches or cue lists won't fit on screen. Scroll with arrows, or with PgUp/PgDn (taken)? Or follow the selected channel / current cue automatically?

**A:** Arrows for fine scrolling, if control is easy, can do Ctrl+f and Ctrl+b for page scrolling.

**U9. Status bar contents.** Link status (connected/disconnected/syncing), current cue, next cue, fade progress, Pi uptime, DMX frame rate? Pick what you want.

**A:** Yup! Status bar should be good with those.

**U10. Disconnected state.** What the host shows when the Pi isn't connected: the last known state, greyed out? A big "disconnected" message? Is typing still allowed (with a local preview)?

**A:** Should show obviously but allow command input

**U11. Colors and font.** Keep the existing bitmap font and the 1280×720 logical resolution? Any color scheme preference?

**A:** Sounds good, make color like EOS

**U12. Command line display.** Show the expanded words (`Chan 1 Thru 5 At 50`) as now. Show the raw keys too? Show a cursor?

**A:** Don't show raw keys, but keep as a debug feature. No cursor or navigation in line buffer.

---

## 4. Communication (host ↔ Pi)

**C1. Physical link and baud.** A USB-serial adapter on the Pi UART? Which baud rate? 115200 moves about 11 KB/s; the Pi UART can go faster if the adapter supports it. Is the mini UART or the PL011 in use?

**A:** Yes, as how it is bootloaded, the bootloader runs uart on 1152000, so you don't need to init uart, and can just assume and use that baud on host, but first drain the leftover potentially caused by bootloading. Bootloader is the `pi` command, in `../cs140e/dmode/6-*`

**C2. Sharing the UART with the bootloader.** Is the Pi loaded over the same UART (CS140e-style)? Then the host app has to open the tty after the install finishes. Is there a reboot/reload flow that the host should handle?

**A:** It should shellout a bootloader command to load the pi, on a hot key, otherwise assume the Pi is ready and ping it

**C3. printk on the same UART.** Any raw debug print corrupts a framed protocol. Options: (a) every Pi print goes out wrapped in a LOG frame; (b) printing is disabled in protocol mode; (c) a separate debug UART.
Suggested: (a).

**A:** a

**C4. Host → Pi messages.** Proposal: `CMD(seq, token bytes)` for the command line, and `KEY(code)` or `CMD` for immediate keys (PgUp/PgDn). Anything else: ping, a full-state request, time sync?

**A:** Yes! ping, request, sync is fine I think.

**C5. Pi → host messages.** Proposal:
- `RESULT(seq, ok/err, text)`
- `FULL_STATE(version, serialized engine)`
- `LIVE(current cue, next cue, dmx[512] or per-channel values)`
- `LOG(text)`

Add or remove any?

**A:** Sounds good.

**C6. Framing.** Proposal: `magic(2) | type(1) | seq(1) | len(2) | payload | crc32(4)`, using the existing `crc32.h`. Is a text protocol preferable (easier to debug with a terminal)?

**A:** Sounds good!

**C7. When full state is sent.** On connect, and after every change to the patch or cues (tagged with an incremented `state_version`)? Or deltas, e.g. "cue 5 changed"? Full state grows with show size (cues × channels × properties × 12 bytes).

**A:** On interval, so that the host-side info is up to date. lib has dma.h, and prob launch one shot DMA for that, so that CPU can continue.

**C8. LIVE update rate.** About 10 Hz? Is DMX-level data enough (the host derives per-channel values through its copy of the patch), or should the Pi send per-channel property values?

**A:** Should be enough, will add per-channel property values only if needed later.

**C9. Reliability.** On a bad CRC: drop silently, and let the host re-request full state when `state_version` jumps or goes stale? Do commands need ack + retry, or is one try + RESULT enough?

**A:** Drop and warning, no retrans

**C10. Wire layout.** `device_t` is copied raw between ARM and x86-64. It works now (little-endian, fixed-width fields), but it's fragile. Switch to explicit field-by-field encoding (`write_u32` exists in `mem.h`)?

**A:** sounds good.

**C11. Version handshake.** Should both sides exchange a protocol/format version on connect, so a mismatched build gets refused?

**A:** not now, since they use same source.

---

## 5. Host-side / Pi-side specifics

### Host

**H1. Host program role.** Is the host purely a terminal (keyboard + display + preview)? Or will it ever run standalone with its own engine and output (offline programming)?

**A:** It will not run output, but offline programming should be good, since it does have the engine in it.

**H2. Serial port selection.** Pass the tty path as an argument (`./host.elf /dev/ttyUSB0`), auto-detect it, or use an env var?

**A:** Let the pi command decide, and this can be overrideable with ENV VAR.

**H3. Threads on the host.** Is a single loop OK (X events, non-blocking serial read, render at 60 Hz), or should serial I/O get its own thread?

**A:** Let's do single for now, will add if not catching up

**H4. Window scale.** Keep the fixed 2× (`HOST_FB_SCALE`), or make it configurable?

**A:** Make it configurable will be good, since demo may be on a smaller display.

**H5. Host-side logging.** Print Pi LOG frames to stdout? Also to a file?

**A:** Print to stdout for immediate feedback, and also log to a file for later analysis.

**H6. Host build dependencies.** Is X11/XShm the only target, or should it also build on macOS (XQuartz) or with SDL?

**A:** No, just X11/XShm for now.

### Pi

**P1. Pi local display/keyboard.** Will the Pi ever drive HDMI or use a USB keyboard itself? (`fb.c` and USB HID exist in `lib/`.) If yes, the Pi also needs the preview side and the GUI, and two input sources have to be arbitrated.

**A:** Not now, will need the GUI tho, have to hookup HDMI and USB HID input.

**P2. Pi main loop order and budget.** Proposal: each iteration does UART RX (parse/execute any complete frames), then `engine_tick`, then DMX re-render, then LIVE send when due. A full DMX frame lasts about 22.8 ms. What is the worst-case command execution time allowed (e.g. Record with many channels)?

**A:** Let's not worry about it for now, will add real-time features if running super behind, but now just looping over stuff seemed fine.

**P3. DMX buffer tearing.** It currently re-renders into the buffer while DMA reads it, and the enginetest comments accept the tearing. Keep that, or double-buffer and swap the DMA control block at the frame boundary?

**A:** This is fine. For now.

**P4. Memory limits on the Pi.** How much heap does the `kalloc` arena give? Is there a target maximum show size (channels × cues)? The answer decides whether cue data can be per-channel arrays or must stay sparse lists.

**A:** You can check, it is a bucket-based allocator. Feel free to use as much as you want, and we can change it to allocate more.

**P5. Boot behavior.** On power-up: DMX all zero? Load the saved show (E42) and go to the last cue? Or wait for the host?

**A:** All zero, wait for local command (future HDMI + HID) and host.

**P6. Host disconnect.** What the Pi does when the host disconnects: keep outputting the current state (presumably)? Should anything time out?

**A:** Don't care. Pi should be self-contained, and host side program is just there to help.

**P7. Fate of the test binaries.** Keep `enginetest.c` and `findchan.c` as maintained tools after the engine gains `cue_go`? Rewrite enginetest to drive the engine through command strings (a good end-to-end test)?

**A:** Keep now and add more if you need.

---

## 6. Process

**X1. Testing.** Host-side unit tests for the parser and engine (like `tests/serialization.c`): one test binary per area? Or a script that feeds command strings and checks the resulting state?

**A:** We should! script sounds like a better idea.

**X2. Order of work.** Proposal: grammar/parser (host-testable), then the engine data model and fades, then host UI tabs, then UART protocol, then persistence. Change it?

**A:** Sounds good!

**X3. Spec ownership.** Once answered, I fold the decisions into `CMD.md` (the grammar and key map) and `CLAUDE.md` (architecture), and this file stays as the raw record. OK?

**A:** Please do!

---

# Round 2 follow-ups (2026-11-23)

Added after reading round 1. Same format: answer under **A:**.

## 7. Blockers found while checking round-1 answers

**F1. The mini UART probably can't do DMA (affects E40, C7).** `lib/src/serial.c` drives the **mini UART** (AUX, divisor 27, about 1.15 Mbaud). As far as I know, the mini UART has no DREQ line on the BCM2835. Only the PL011 is in the DMA peripheral map. I'll re-check the datasheet before building on this. Its FIFO is only 8 bytes, so if the main loop polls once per 10 ms iteration (as now), TX tops out around 800 B/s. That's far too slow for full-state dumps. Options:
- (a) Interrupt-driven TX: a ring buffer, refilled by the AUX TX-empty interrupt. The CPU stays free and the full speed is usable.
- (b) No interrupts: the main loop stops sleeping 10 ms and spins, draining TX/RX continuously, and runs `engine_tick` / DMX re-render on a schedule.
- (c) Switch the protocol to the PL011 with DMA. That needs pin muxing, and the bootloader runs on the mini UART, so you'd need a second adapter or a handover.

Suggested: (b) now (simplest, no IRQ setup), (a) later if needed.

**A:** c actually, let's use a small init sequence for the pi side, to switch uart over.

**F2. `pi` never exits after loading (affects C2, H2).** After `send_code()`, `install.c` drops into an endless "shell to your pi" loop (select on the tty and stdin). If the host shells out to `pi`, it has to either kill it once it prints `A shell to your pi:`, or `pi` needs a flag to exit after loading. `pi` also picks the tty itself (the first CP210x, `--serial` overrides) and prints `using first available: /dev/ttyUSBx`. Options:
- (a) Add a `--no-shell` flag to `pi`, plus a mode that prints the chosen tty (e.g. `--print-tty`). The host uses both. This needs an edit in `../cs140e/dmode/labs/6-bootloader/linux/`.
- (b) Leave `pi` untouched. The host runs it with stdout piped, scrapes the tty from its output, and kills it once it sees the shell banner.

Which one? And if (a), may I edit the bootloader source in that repo?

**A:** can you give it /dev/null as stdin? like giving it no stdin will make it exit.

**F3. Picking the tty when not bootloading.** On startup without the boot hotkey: use `$PTC_TTY` if set, otherwise the first CP210x device, found the same way `pi` does it (sysfs scan; `ttyutil.c` has `usbtty_list()`, which I'd copy). Is `PTC_TTY` the right name?

**A:** no, override the whole command! like what to run to bootload!

**F4. Uncommitted work.** `host/xfb.c` (modified), `pos/enginetest.c`, `pos/findchan.c`, `CMD.md`, `CLAUDE.md` and this file are all uncommitted. They came along when I switched to `claude/engine-cmdline`. Should I commit them there as a first "baseline" commit? Or do you want to commit some of them on master yourself first?

**A:** Don't care about xfb, can reset, the other two were written by claude, so can be left alone or committed either ways, mds are yours.

## 8. Keys and grammar

Current key map, after G1/G2/G5:

| key | token | key | token |
|---|---|---|---|
| c | Chan | g | Goto Cue (one token) |
| t | Thru | d | Delete |
| a | At | m | Move |
| r | Record | p | Patch |
| q | Cue | i | Color |
| y | Time | l | Pos |
| f | Full | k | Focus |
| o | Out | s | Save |
| + | list "and" | . | decimal |
| 0–9 | digits | u | reserved |
| PgUp | Prev Cue (immediate) | PgDn | Next Cue (immediate) |
| Enter | send to Pi | Esc | clear line |
| Backspace | delete last token/digit/`.` | F1–F4 | tabs |

Free letters: b e h j n u v w x z.

**F5. Time = `y` or Shift-`T`.** X11 gives Shift state for free. `XLookupString` returns `T` vs `t`, and USB HID reports carry modifiers too, so capturing Shift is easy on both sides. Pick one, so there's exactly one key for Time:
- (a) `y` only.
- (b) `T` (Shift-t) only.

Suggested: (a). It keeps Shift free as a whole second layer for later.

**A:** b

**F6. Number separator (G6 "EOS style").** EOS mostly avoids multi-number arguments by using a keyword per parameter, but our grammar has tuples. Options:
- (a) **Space** separates numbers inside a tuple: `Color 100 0 50`, `Pos 90 45`, `Patch 1 Color 3 4 5`.
- (b) Reuse **At** as the tuple separator: `Color 100 At 0 At 50` (ugly).
- (c) Keyword per component, e.g. `Red 100 Green 0 Blue 50`. That needs 4–6 more keys.

Suggested: (a).

**A:** a

**F7. Move Cue syntax.** EOS uses `Move To`. Options:
- (a) `Move Cue 1 Cue 2` (repeat `q`).
- (b) `Move Cue 1 <space> 2` (space separator).
- (c) A `To` keyword on a free key.

Suggested: (a). It reads clearly and needs no new key.

**A:** b

**F8. Patch Chan syntax.** `Patch Chan 1 Thru 4 <type> <addr>` has two bare numbers in a row. Options:
- (a) Space separator: `Patch Chan 1 Thru 4 2 101`.
- (b) Keywords: `Patch Chan 1 Thru 4 <type> At <addr>` (At = "at address").

Suggested: (b). It's unambiguous and reads like EOS ("Address").

**A:** b

**F9. Auto-increment order for reversed ranges.** `Patch Chan 5 Thru 1 <type> At 101`: does chan 5 get 101 (the order written), or does chan 1 (ascending)? What about lists, `Patch Chan 3 + 1 ...`?

**A:** Yes! follow order of selection

**F10. Full / Out placement.** Is it `Chan 1 Full` (Full replaces `At <val>`, as in EOS)? Or `Chan 1 At Full`? Do Full/Out affect intensity only?
Suggested: `Chan 1 Full` / `Chan 1 Out`, intensity only.

**A:** 1 at full and 2 at out, EOS syntax

**F11. Type definition keywords.** These are the type commands as I understand them. Correct anything that's wrong:
- `Patch <type> At <off>` sets the dimmer offset.
- `Patch <type> Color <offR> <offG> <offB> [<offW>]` sets the color offsets (White optional, as a 4th).
- `Patch <type> Pos <offPan> <offTilt> ...` sets the pan/tilt offsets (degree ranges: see F14).
- `Patch <type> Focus <off>` sets the focus offset.
- `Patch <type> Chan <total>` sets the total channel count. It's mandatory before the type can be patched (E14).
- `Patch <type> <Default-key> <off> <value>` sets a fixed default value (E12).

Questions:
- Which key is **Default**? Free letters: b e h j n v w x z.
- Can several of these go on one line (`Patch 1 Chan 12 At 1 Color 3 4 5`)?

**A:** D?

**F12. Default value units.** Are `Default <off> <value>` values raw DMX 0–255? That seems right, since these channels have unknown meaning.

**A:** Yes, raw DMX 0–255.

**F13. Color with White.** On an RGBW fixture, does `Chan 1 Color 100 0 0` (three values) leave W unchanged, or set it to 0? On an RGB fixture, does a 4-value `Color 100 0 0 50` warn and drop W?

**A:** Zero, drop

**F14. Pos in degrees.** This needs a pan and tilt range per type.
- Syntax, e.g. `Patch 1 Pos 6 7 540 270` (offsets, then ranges), or a separate keyword?
- Centered (pan −270…+270, tilt −135…+135, as EOS shows it) or 0…range? Centered needs a minus key (`-`, which is otherwise unused now that G7 dropped "except").

Suggested: 0…range, no minus. Simpler to type.

**A:** Use range? R for range, no minus.

**F15. Color units (E18 "EOS style").** EOS shows RGB as **percent 0–100**. Use percent for Color too (stored 0–255)?

**A:** Sounds good

**F16. Selection semantics (G16).** EOS-style: any line starting with `Chan …` sets the selection, and it persists. A line starting with a property keyword (`At 50`, `Color …`, `Full`, `Time`?) applies to the current selection. Questions:
- Is the selection engine state on the **Pi** (it's what the GUI highlights, and the Pi evaluates)?
- Does a Record, Goto or Patch command clear the selection?
- Does Esc clear the selection, or only the line? (EOS: clearing an empty line again clears the selection.)

**A:** Pi is the ground truth, the local will catch up. as for 2,3 do the EOS way

**F17. Clamp "fixed in place" (G21).** If you type `At 150`, the host preview can rewrite the line buffer to `At 100` as you type, with a warning tip. Then the Pi never sees an out-of-range value. Do that, or leave the line as typed and have the Pi clamp and warn in its reply?

**A:** do rewrite at host side.

**F18. Confirm flow (E6, E29, E38: "EOS-style confirm").** Proposed mechanism:
- The Pi replies `NEED_CONFIRM(seq, "Overwrite cue 5?")`.
- The host keeps the line, shows the prompt in the tip area, and locks input to Enter (confirm) or Esc (cancel).
- On Enter, the host resends the same command with a confirm flag.

The Pi decides when a confirm is needed, since the host's state may be stale. OK?

**A:** Yes!

**F19. Input lock while waiting (G14 "NO").** After Enter, the host blocks typing until it receives the Pi's `RESULT` **and** the state update that follows it. So the Pi should send a state update immediately after every state-changing command, not only on the interval (C7). Questions:
- Is that OK?
- Timeout: unlock after e.g. 1 s with "no reply from Pi"?
- Clear the line on OK. On an error, keep the line for editing?

**A:** Yes! let's do 1s and warning, 2. do not, show the dimond icon as EOS, on OK, then clear only if typing again.

**F20. Offline mode (H1 + U10).** When the Pi isn't connected, typing is allowed (U10) and offline programming should work (H1). But Enter normally only goes to the Pi. Questions:
- When disconnected, does Enter execute on the **local** engine?
- If so, on connect, what happens to the offline show?
  - (a) Discard it and take the Pi's state.
  - (b) Push it to the Pi (a new "upload state" message).
  - (c) Ask the user.

**A:** 1. yes, 2. c

**F21. Save / Load syntax (E42).** `s` = Save. Questions:
- What's the Load key?
- Filenames are hard with letter tokens. Use numbered slots instead (`Save 3` writes `SHOW3.PTC` on the SD card)?
- Confirm before overwriting a slot?
- Should Save also work from the host to a local file?

**A:** `l` if not used? or `S` is l is used. yes! numbers good! yes! host should be able to save and copy to sd card manually if needed

**F22. `Cue <n> Time <t>` vs. selection.** `Cue 5 Time 3` (E32) is a line starting with `Cue`. Any other commands that start with a bare `Cue`, e.g. `Cue 5 Delete`? Or is everything else verb-first?

**A:** Actually, let's introduce update... that will be the EOS syntax... `u` if unused, `U` if used.

**F23. Time on channel commands (E22).** `Chan 1 At 50 Time 3` fades just that change. With combined actions (G17), `Chan 1 At 50 Color 100 0 0 Time 3`: does Time apply to every action on the line? (That's the suggestion.) Can Time appear in the middle of the line?

**A:** Yes! no!

**F24. Command history keys (G13).** Arrows are now scrolling (U8), so history needs other keys. Ctrl+P / Ctrl+N? Or skip history for now?

**A:** skip!

## 9. UI

**F25. Tab names (U2 "closer to EOS").** Proposal: F1 **Live**, F2 **Cue List**, F3 **Patch**, F4 **DMX Output**. OK?

**A:** Yes, that layout works.

**F26. Live tab color coding (U4 "EOS style").** My understanding of EOS conventions:
- channel number highlighted when **selected**;
- intensity **red** = manual value;
- **blue** = moved up by the last cue;
- **green** = moved down;
- **magenta** = tracked (not applicable in our absolute mode).

Use red/blue/green, plus white for unchanged? Should "moved" mean currently fading only (U4 says "highlight numbers fading"), or changed by the last cue even after the fade finishes?

**A:** sounds good! currently changing

**F27. In-string color codes (G23).** Proposal: `gui_draw_string` understands a small subset of ANSI SGR, `\x1b[<n>m`, with n = 0 (reset), 30–37 and 90–97 (16-color palette, tuned to EOS-like colors). Is that enough, or do you want arbitrary RGB?

**A:** sounds good!

**F28. Ctrl+F (page scroll) vs. `f` (Full).** Ctrl+F and Ctrl+B will be recognized as scroll keys and never inserted as tokens. OK?

**A:** OK

## 10. Engine internals (FYI, object if you disagree)

**F29. Sparse channel table (E3 "array, smart iteration").** The plan: `device_t *chan[1000]` (4 KB) plus a `patched_count`. Iteration and serialization walk the 1000 slots and skip NULLs, which is cheap enough. No linked list for devices. Types: `fixture_type_t types[33]`, indexed by type number. Cue values: each cue holds a sorted array of `(chan, prop, value)`, sized at Record time, so its size is exact for absolute mode. Cues: a sorted linked list (Move/Delete/insert are easy), linear search (fine for hundreds of cues). Objections?

**A:** sounds good
**F30. Wire format (C10).** Every serializer switches to explicit little-endian field-by-field encoding (`write_u32`/`read_u32`), with proper bounds checks that return errors. That replaces the current code, which adds `-1` into its offsets. `tests/serialization.c` gets updated to match. OK?

**A:** sounds good

**F31. Test script format (X1).** Proposal: `tests/*.ptc` text files, run by one host binary.

```
# comment
> c1t5a50        # keys, as typed (letters = tokens), Enter implied
= ok             # expect result: ok / err / confirm / warn
? dmx 1 127      # assert DMX slot value
? chan 3 at 50   # assert channel property
~ 3000           # advance engine clock by 3000 ms
```

Raw key letters in tests, or the expanded words (`Chan 1 Thru 5 At 50`)?

**A:**  sounds good! Raw key is ok!

---

# Round 3 follow-ups (2026-11-23)

Small leftovers from round 2. The full grammar draft is now in `CMD.md`; review that too.

**R1. Update semantics (F22).** EOS `Update Cue 5` writes the current live state into cue 5. In absolute mode that's the same as re-recording, just without the overwrite confirm. What does `Update Cue 5 Time 3` do?
- (a) Changes **only** the time; values stay as recorded.
- (b) Re-snapshots the values **and** sets the time.
- (c) `Update Cue 5` re-snapshots and keeps the old time. `Update Cue 5 Time 3` changes only the time. (Behavior depends on whether Time is present.)

Suggested: (c).

**A:** c

**R2. Boot command and tty (F2/F3).** The plan:
- Env var `PTC_BOOT_CMD` overrides the whole boot command. The default is `pi <repo>/main.bin`.
- The host runs it with stdin = `/dev/null` (so `pi` exits after loading) and scrapes the tty from its output (`using first available: /dev/ttyUSBx`).
- Without booting, the host runs `pi --list` and takes the first `Available CP210x device:` line.

Questions:
- Is that right?
- Which hotkey boots? Suggested: F12.

**A:** yes, f12 good

**R3. PL011 switch (F1 = c).** The plan: the Pi boots on the mini UART (bootloader), then a small init sequence:
1. flush the mini UART;
2. set the UART clock via the mailbox (the default 3 MHz can't reach 1152000 baud; 48 MHz can);
3. switch GPIO14/15 from ALT5 to ALT0;
4. bring up the PL011 at the **same 1152000 baud**;
5. send over DMA channel 1 (channel 0 is PCM).

So the same adapter and same baud work, and the host needs no change. Correct? Anything printed before the switch is drained and ignored by the host.

**A:** sounds good!

**R4. What clears the selection (F16, "EOS way").** I believe EOS keeps the selection after Record, Goto and plain channel commands. Only a new channel selection, or Clear on an empty line, deselects. So: Esc on a non-empty line clears the line; Esc on an empty line clears the selection (sent to the Pi). Patch commands don't touch the selection. Correct?

**A:** yes, correct

**R5. Several type attributes on one line (F11).** `Patch 1 Chan 12 At 1 Color 3 4 5 Pos 6 7 R 540 270 D 8 255`: allowed? (The grammar allows it.)

**A:** yes, allowed

**R6. Line after OK (F19).** After the Pi replies OK, the line stays, ending in a ◆ (the EOS-style "command executed" diamond). The next typed key starts a fresh line. If that key is an action (At, Color, ...), the new line applies to the selection (`At 50` → `Chan <sel> At 50`, as in EOS). Backspace on a ◆ line: clear it, or reopen it for editing? Suggested: clear.

**A:** clear

**R7. Confirms, full list.** Pi asks before:
- Record onto an existing cue;
- Move onto an existing cue;
- Patch Chan onto an already-patched channel;
- **Delete** (cue/chan/type, EOS double-Enter);
- Save onto an existing slot;
- Load (it replaces the show).

Add or remove any?

**A:** yes! this should work!

**R8. Save while connected (F21).** `Save 3` while connected: the Pi writes `SHOW3.PTC` to SD, and the host writes the same bytes to a local `shows/SHOW3.PTC`. Offline: the host writes only locally. `Load 3` while connected loads from the Pi's SD; offline, it loads locally. OK?

**A:** yes, that's correct

**R9. Pos range default.** If a type has Pos but no `R`, default to 540 × 270 degrees, or require R?

**A:** default to 540 × 270 degrees

---

# Implementation notes: step 4, host link (2026-11-24)

FYI, no answers needed. Where the build differs from the plan above, and why. `CMD.md` §7 has the protocol as built.

- **R3 / F1 (PL011 with DMA):** the switch works as planned (mailbox clock 48 MHz, ALT0, same 1152000 baud, same adapter).
  - TX uses DMA, on **channel 5** instead of 1: the firmware's free-channel mask is 0x7f35, so 1 and 3 belong to the GPU.
  - **RX uses the UART interrupt instead of DMA.** Measured: the PL011 raises its RX DMA request only near a full FIFO, so up to 14 trailing bytes of a message sat in the FIFO. Draining them by CPU raced the DMA and lost or reordered bytes. Interrupt RX (half-full + receive timeout) passed 8,991/8,991 bytes in order, with the main loop sleeping 5 ms per poll.
  - This added a minimal IRQ layer (`lib/src/irq.S`), and `start.S` now zeroes `.bss`, which it never did.
- **C7 (state on an interval):** every 5 s, plus right after each state-changing command. Chunks are 1 KB, sent through the TX DMA queue.
- **C4 (time sync):** not needed as a message. Running fades are serialized as elapsed/remaining ms (wire format 2), so the host mirror animates them on its own clock. PING/PONG carry uptime and DMX rate.
- **F20 (c):** the reconnect prompt is Enter = use the Pi's show, F8 = upload this computer's show (new UPLOAD message).
- **F12:** the default boot command is `pi --reboot <repo>/main.bin`, so the Pi is power-cycled first.
- **Pi DMX rate:** the status bar shows 34 Hz. The frame buffer is padded to `DMX_SLOTS + 400` bytes, so each frame is 7296 bits at 250 kbit/s. Trimming the padding would raise the rate toward 44 Hz, if that matters.

---

# Implementation notes: color wheels (2026-11-24)

Decided in chat (option 3 of three): wheel fixtures take Color like RGB fixtures, and the engine picks the nearest wheel color. Details are in `CMD.md` §4 (Color wheels).
- **No new property.** The wheel is a per-type table (DMX value + approximate RGB, up to 16 entries) behind the existing R/G/B/W values, so the cue format and the manual/fading masks did not change.
- **Wire format 3** adds the table to types. Format-2 files (shows saved before this) still load.
- **Small mover:** the manual's chart shows it runs in **11-channel mode**, not 8. Slots 9–11 are pan/tilt speed, auto/sound and reset. The bench addresses 1 and 12 match the manual's 11-channel table.
- **Small mover gobo:** slot 6 = 10 selected Gobo 1 (open is 0–7), so the new type line sets it to 0.
- **Big mover:** its wheel positions are evenly spaced below 50% (DMX 0–127); 50% and up is auto rotation. The entries use the middle of each 8-wide step (4, 12, … 116), in the order observed. The two repeated whites are left out, because open white at 4 covers them.


---

# Implementation notes: Copy (2026-11-24)

Asked for in chat: `C` = Copy, as `Copy Cue 1 Cue 3` and `Copy Chan 1 Chan 3`. Spec in `CMD.md` §2 and §4. Choices made without asking (say if any should change):
- **Copy Cue** copies the values and the cue time. It does not go to the new cue, and it asks before overwriting, like Move.
- **Copy Chan** copies live values only (what the source is at, or fading to), not the channel's values inside recorded cues. Record or Update afterwards to keep them. The result is manual and instant; `Time` is not accepted.
- The target may be a list (`Cc1c3t5`); the source is one channel. Only properties both fixtures have are copied, so copying a par onto a mover gives it the dimmer and color but leaves pan/tilt alone.
- Pan/tilt copy as degrees, not raw 0–255, because types can have different ranges.

---

# FX: first decisions (2026-12-06)

Asked in chat on the `FX.md` draft. The answers, as recorded in `FX.md` §10:
- **Units:** % and degrees, the command line's units.
- **Pure render first.** Side effects (memory between frames) may be useful; they are deferred, with a plan in `FX.md` §12 (fixed-rate `step()` on both sides).
- **Effect parameters are part of the cue.** Recorded with the instances; Goto fades them.
- **Overlap is allowed:** effects on the same property of a channel stack in start order.
- **Keeping a parameter:** a lone `.` keeps its current value (`e1 . 80`).
- Still open: blend modes (Q2), keys (Q7), chase order beyond selection order (Q8).
- **Follow-up, same day:** blend modes add / replace / scale per property (Q2), keys `e` Effect and `E` Load Effect (Q7), and selection order is the effect order (Q8). All FX questions are now answered.

---

# Control surface: first decisions (2026-12-06)

Asked in chat; the X-Touch in Mackie Control mode (bidirectional, touch-sensing motor faders, scribble strips addressable by SysEx), on the host first, the Pi later over the existing USB-MIDI driver (`../launchpad`).
- **Faders:** both channel banks and the selection, switched by Global View.
- **Master fader:** a manual crossfade to the next cue; Flip runs it backwards (to the previous cue). After completing, the motor returns it to 0 on release (chosen as the default, not objected to).
- **Transport:** Fast forward = Next, Rewind = Prev, Play = Bump, Stop = Blackout (toggle), Record = Update.
- **Jog wheel:** pan of the selection; tilt when Scrub is on.
- **Scribble strips:** used (channel, level, live color as backlight).
- **Knobs:** later; the wish is that they follow the fader assignment (to be discussed).
- Faders don't go through the command line (it would change the selection): live operations (`LO_*`) carry them, as a link frame (OP) and on the mirror.


---

# The final's show: rave layer, hit, cue stacking order (2026-12-07)

Asked in chat after the baseline (the pars following the background videos) looked "like traditional theater". The direction: fancier and flashier, a rave.
- **Movers: beams all the time** (chosen over "mostly drops and hits"). Every cue has them on, in the track's colors, moving with the beat; slower in intros and breakdowns.
- **Strobes and white hits: both programmed and manual** (chosen over either alone). Programmed: a drop version of a look (cue N.L.9) opens with a bar of white strobe. Manual: the hit.
- **The hit is Bump Cue 99** (`HIT_LINE`), on F11 and the X-Touch's F1. A show keeps whatever it wants as its hit in cue 99; bumping adds its effects on top until the next Goto, and each bump fires them again. Decided by Claude, not objected to.
- **A Goto restores the cue's stacking order.** Effects a cue keeps running used to keep their old place in the stack, so a layer recorded on top of a look (the rave layer's white strobe over the look's colors) ended up under the next track's look when it was already running from the previous track. Now effects fading out go underneath and the cue's effects follow in the order it recorded them, kept ones included. Phases and parameter fades are unchanged. Decided by Claude, as the fix for the case above.
- **Tempo, follow-up:** the DJ plays the whole set at about 128 BPM and isn't expected to change it. Every look and the rave layer now follow the show's tempo (their `bpm` parameter is 0) instead of each track's own, and `make show` saves the show at 128, so it is in time before anyone taps. Tap tempo (F9 / Click) and Shift+jog stay, to adjust on the fly. The practice page plays each video at 128 (its own tempo stretched); the cue sheet's times stay on each video's own clock.

---

# HDMI on the Pi: can main.bin afford the GUI? (2026-12-09)

Asked in chat: does the Pi render to HDMI (no: `render_put_pixel` was a stub, `lib/src/fb.c` unused), can it, and is there CPU for it. Measured with `pos/hdmitest.c` (`make -C pos hdmitest`), which embeds `shows/SHOW20.PTC` (73 cues, 20 effects), on the bench Pi, output read on the mini UART, the screen checked through an HDMI capture card. Numbers below are with the caches as `main.bin` has them (instruction cache and branch prediction on, data cache off), then with the data cache on (MMU, framebuffer sections uncached) for comparison.

**The engine alone.** Every cue for 2 simulated seconds of 5 ms ticks: 22% of the CPU over the whole show, 26% on the busiest cue (7.5.1), longest tick 6.4 ms (an effect frame). Data cache on: 3.6%, 4.5%, 2.0 ms.

**Full redraws do not fit.** `gui_render` into a RAM buffer takes 113 ms; copying the frame to the framebuffer 120 ms; comparing it with what is on screen (the row cache the host uses) 148 ms, more than copying, because both buffers are read uncached. A live loop (tick every 5 ms, a frame every 100 ms) managed 114 of 3000 ticks in 15 s, up to 257 ms late. Data cache on: 31 / 44 / 47 ms, ticks still up to 75 ms late. Rejected.

**Damage tracking fits, without the data cache.** `gui/src/gui_damage.c`: the two drawing primitives record ops, each 32x16 tile is hashed from the ops touching it, and only tiles whose hash changed are redrawn, clipped, from a per-tile op index; nothing is read back from the screen. Dirty tiles are drawn between ticks in slices of at most 1 ms. Decided by Claude after the full-redraw numbers; the user asked for it ("know which part of the UI needs to be updated").

| SHOW20, data cache off | Live tab, cues changing every 2 s | Cue List, Ctrl+F x3 / Ctrl+B x3 every 250 ms |
|---|---|---|
| recording a frame (GUI logic + hashing) | 3.4 ms (281 ops) | 5.6 ms (685 ops) |
| dirty tiles per frame (of 1800) | 34 | 28 |
| engine ticks in 15 s (3000 expected) | 3000, latest 3 ms, none over 5 ms | 3001, latest 5 ms, none over 5 ms |
| CPU busy (engine + GUI) | 26.6% | 29.3% |
| page fully on screen after the key | | 24 ms average, 211 ms at most |

- A whole-screen redraw (tab switch) is 1800 tiles, 34 ms of drawing (18 us a tile), spread over the slices; an unchanged frame draws nothing (3.3 ms to record).
- Recording is the only part that cannot be split, so it bounds how late a tick can be (about 5.6 ms on the busiest page). DMX output never stops (DMA); a late tick only delays the next values, and effects are computed every 30 ms anyway.
- Most of a scroll's tiles do not change: the cue list's Time and Values columns read the same from row to row.
- The 211 ms worst case is screen latency (a key just after a frame was recorded waits for the next one), not output delay; recording on a key instead of on the 100 ms timer would remove it.
- Data cache on, for comparison: 0.7 ms (Live) and 1.1 ms (Cue List) per frame, 4.9% / 5.3% busy, no late ticks. Not needed for HDMI; it would mean mapping every DMA and mailbox buffer uncached, so it stays off.
- **Overscan:** the firmware shrank the picture inside a black frame; `framebuffer_init()` now sets the overscan to 0 in its request (tag 0x4800a). The framebuffer is 1280x720 (the GUI's size); the HDMI mode the firmware picks (probably 1080p from the capture card's EDID) scales it.
- Correctness: `tests/guishot` compares the damage renderer with a full render after every line and key of the demo walkthrough, including frames left half drawn; all match, and a deliberately broken renderer fails.
- Next: `main.bin` opens the framebuffer and runs this (a read-only screen: Live, cue and next, BPM, link).
