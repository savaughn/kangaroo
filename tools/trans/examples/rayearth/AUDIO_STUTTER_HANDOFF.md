# Rayearth SD-image audio stutter: handoff for Astra

**Astra's task:** Use the fixed-firmware hardware results below to locate
the pack-induced audio stall, implement a cue/timing path that keeps the
English subtitles visible, and validate the final pack on a physical
Saturn. Preserve the user's unrelated source and SD-card changes. Do not
infer a root cause from the read-only result alone.

## Objective and observed behavior

Make the English subtitle pack work over the Japanese *Magic Knight
Rayearth* opening Cinepak FMV on a physical Saturn **without audio
stutter**. The original full `.eng` pack renders its two-line subtitles
on hardware, but the opening audio repeats roughly half a second every
couple of seconds. The same SD image can play cleanly without an active
`.eng` file. This is the **SD-image path**; physical-disc translation boot
is not enabled.

The image is the standard JP 4M Redump revision, `GS-9018 V1.007`. The
pack matches IP/first-read CRCs, installs an entry stub and VBlank chain,
loads a Latin font and subtitle table into SAROO CS0 RAM, and arms cue 1
when `CINEPAK/GAME_00.CPK` starts at FAD 93847. The MCU copies the BLOB
to Saturn `0x02800000`. The cue word is read by the SH-2 through its
cache-through alias `0x22800000 + offset`. The VBlank runtime originally
incremented the shared cue frame word on every frame. The renderer uses
VDP2 NBG0 over the game's VDP1 FMV. See `RENDERING.md` for that pipeline.

## Fixed-firmware result to prioritize

The current controlled hardware series uses the **same 51,448-byte MCU
app**, SHA-256
`42a208d6e765f5d99abb7a25024d10a56e8caa20956fd8c9c514d0ab6b53c6aa`,
on the same SD card and Japanese cue/bin image, booted with A/Start:

| Active pack | VBlank tick | MCU CUES | SH-2 cue access | Overlay | Audio |
|---|---|---:|---|---:|---|
| none | none | no | none | no | **clean** |
| `rayearth-clean-cue-only.eng` | cleaned production tick | yes | reads ID/frame, increments shared frame every VBlank | no | **stutters** |
| `rayearth-readonly.eng` | diagnostic read-only tick | yes | reads ID/frame when active; never writes shared frame | no | **stutters** |
| `rayearth-noop-with-cues.eng` | assembly no-op tick | yes | none in tick | no | **clean** (user reported 2026-11-01) |

The last result shows that the **per-frame shared cue write is not
required** for the failure. It does **not** prove that the cache-through
read alone is responsible: the cue-only and read-only packs also install
the VBlank hook and enable the MCU's CUES scan and cue-start writes.
The user now reports that no-op-tick **with CUES** plays without stutter.
This implicates the cue-reading tick or its C path/timing; the wrapper and
MCU CUES activity alone are insufficient to reproduce the failure. The
firmware hash was not independently re-read after this hardware run.

The read-only diagnostic tick was compiled from the current `vblank.c`
with only its final function replaced by:

```c
void vblank_tick(void)
{
    if (cue_word_address) {
        volatile u32 *cue = (volatile u32 *)cue_word_address;
        if (cue[0]) (void)cue[1];
    }
}
```

The disassembly confirms the volatile cue loads and no cue store.
`rayearth-readonly.eng` passed `trans check` against the JP cue image.
It draws no captions because the diagnostic manifest sets
`overlay_test = false`.

## Earlier hardware series and the confound

An earlier series used a 49,276-byte MCU app (SHA-256 beginning
`5b894666cd3f9561`). No pack played cleanly. An overlay-disabled pack
with cues stuttered. A hook-only pack **without** cues/overlay still
stuttered (possibly worse). A pack that skipped `vblank_install()`
played cleanly, as did a wrapper whose tick was an SH-2 `rts; nop` stub.
This implicated work inside the original `vblank_tick()` on that build.
The original tick also performed diagnostic work every VBlank:
`vblank_count++`, a VDP2 BGON register read, and status/seen stores in
CS0. Those were removed from current `tools/trans/runtime/vblank.c`.
The cleaned full pack still reportedly stuttered, but the MCU app was
updated during this series, so do not compare that full-pack result
directly with the older controls.

The cleaned current tick, in `tools/trans/runtime/vblank.c`, is:

```c
void vblank_tick(void)
{
    if (overlay_enable) overlay_late_tick();
    if (cue_word_address) {
        volatile u32 *cue = (volatile u32 *)cue_word_address;
        if (cue[0]) cue[1]++;
    }
}
```

Its full pack still renders captions at 20, 45, 75 and 105 seconds in
Mednafen. The emulator does not provide a hardware-equivalent audio
stutter test. The diagnostic `host.c` end-of-run counters were also
hard-coded to the standard entry layout, so some values in custom
diagnostic builds are meaningless; use screenshots, pack validation and
the MCU cue log instead.

## Prepared diagnostic (superseded by source investigation)

**User direction updated:** investigate first; diagnostic packs are permitted
when useful. The matched read-control below supersedes the ID-only test.

**Keep the MCU app SHA above fixed.** The no-op-with-CUES test is now
reported clean. Next test `/tmp/saroo-rayearth/rayearth-id-only.eng`:
CUES and the normal entry/VBlank wrapper remain enabled, overlay is off,
and the C tick reads only `cue[0]` once per VBlank. It never reads the
frame word or writes either cue word. Like the read-only control, it
still loads the volatile cue pointer and executes the compiler's C
prologue/epilogue; it does not isolate the cue bus read from all C work.

The pack passed `trans check` against the JP cue image. Disassembly
confirmed one cue-target load, no frame load and no cue stores. SHA-256:
`40abc1d3c9888e957a315ff7d6d83f988ce8ba26cfb56a857309d8d6757e76f1`.
Temporary source, object, ELF, binary and manifest are beside the pack;
production runtime source is unchanged by this diagnostic.

- If ID-only is clean, the additional frame read or its timing/cost is
  implicated; investigate local subtitle timing and replay-safe cue events.
- If ID-only stutters, isolate the C/pointer path from the cache-through
  target read before assuming that lower-frequency polling will fix it.

The pack is built locally but **not installed**: no SD volume was mounted
when preparing it. The previous no-op-with-CUES pack remains the last
known active SD pack. Hardware audio validation is still pending.

The MCU's `trans_patch_sector()` scans 42 first-sector FADs per data
sector and writes two cue words only at a matching CPK start; it has no
FILE replacements in this Rayearth pack. Inspect `firmware/mcu/trans.c`
and `firmware/mcu/disc.c`. The SH-2 hook is in
`tools/trans/runtime/entry.S`; the cue read/write and subtitle selection
are in `tools/trans/runtime/vblank.c`; pack layout/build is in
`tools/trans/trans` and `manifest.toml`.

If reads are implicated, one possible architecture is an MCU-owned cue
mailbox with a generation number and an SH-2-local frame counter. The
generation must change on **every** cue arm, including replay of the
same ID; merely comparing IDs misses restarts. MCU publication needs an
order that prevents the SH-2 from accepting a torn ID/generation pair.
This is a design candidate, not yet a verified fix. If a single
cache-through read itself stutters, polling a generation every VBlank may
also be too expensive and the event path must change.

## Artifacts and current SD state

The source checkout is currently on `main` at `980fa09` with uncommitted
changes, including `tools/trans/runtime/vblank.c` and
`firmware/PROGRESS.md`. Do not overwrite unrelated user edits. The tested
diagnostic packs and temporary sources are in `/tmp/saroo-rayearth/`:

| Pack | SHA-256 prefix | Purpose |
|---|---|---|
| `rayearth-clean-cue-only.eng` | `0ac57304fbd2` | current tick, cues, no overlay; stutters |
| `rayearth-readonly.eng` | `f02c46ac6804` | cue reads only, no overlay; stutters |
| `rayearth-clean-tick.eng` | `393354973d61` | current full subtitle pack; emulator renders |
| `rayearth-noop-tick.eng` | `4fce05fdba61` | no-op tick, **no CUES**, older MCU clean |
| `rayearth-noop-with-cues.eng` | `15d719a2ab7c` | no-op tick, CUES active, no overlay; reported clean |
| `rayearth-id-only.eng` | `40abc1d3c988` | next test: one cue-ID read per VBlank, no overlay |
| `rayearth-no-vblank.eng` | `b8500f404750` | skips VBlank install, older MCU clean |

The no-op-with-CUES pack was installed and the card ejected on 2026-11-01. The last known active
file is now
`/SAROO/ISO/RPG/Magic Knight Rayearth (Japan) (4M)/Magic Knight Rayearth (Japan) (4M).eng`,
the **no-op tick with CUES diagnostic**. The read-only pack was preserved
as `.eng.readonly`; backups under `.eng.clean-tick`, `.eng.cue-only`,
`.eng.noop-tick`, `.eng.no-vblank`, `.eng.off`, etc. remain beside it.
Recheck the card and MCU hash before any next run;
the user has intentionally updated the MCU app during this investigation.

Do not call the stutter fixed until a **full subtitle pack** both renders
English lines and plays clean audio on the physical Saturn with a fixed
firmware build. The existing script wording/timing is still draft.

## Source and binary investigation, 2026-11-01

No additional packs or firmware were built for this investigation.

### Established from existing artifacts

- The read-only tick at `0x02800614` has no loops, renderer calls or cue
  stores. It loads the volatile cue pointer twice, reads the cue ID once,
  and reads the frame only if the ID is nonzero. Its remaining work is a
  short C prologue/epilogue. Thus a large software workload inside this
  particular tick is not the explanation.
- The builder patches the cue pointer to `0x22800000 + offset`. These
  target loads bypass the SH-2 cache and reach cartridge RAM. The normal
  tick, wrapper, pointer variables, font, subtitle records and mutable
  renderer state are also linked into cartridge RAM at `0x02800000`.
  Moving only the frame counter to a C static does NOT move it into
  Saturn work RAM: the current linker script places `.bss` in CS0 too.
- The wrapper calls the tick **before** chaining to the original VBlank
  handler. A cartridge access stall therefore delays the game's handler.
- The no-op control is not byte-layout-identical to the read-only one:
  its assembly inserts `rts; nop` near the wrapper and shifts following
  symbols. It also avoids the distant C tick. Cache placement/code-fetch
  differences remain a confound, not just the two explicit cue loads.
- MCU cue writes happen on the matching file-start sector; the CUES
  search has 42 entries, and these packs have no FILE replacement work.
  The clean no-op-with-CUES result lowers the priority of that path.
- The FPGA CD FIFO is a separate on-chip FIFO, not the cue's SDRAM
  storage. In the checked-in RTL, however, `SS_WAIT` is driven directly
  by `ss_ram_wait`, and the STM32's sector-to-FIFO loop reads sector data
  from SDRAM. Shared bus timing remains relevant; this inspection alone
  does not demonstrate a FIFO underflow or a particular FPGA fault.

### Documented hazard considered (later trace weakens it)

Sega's *Saturn Technical Bulletins*, SCU latest specifications, item 08
(PDF page 26), prohibits CPU A/B-bus access while A-to-B/B-to-A DMA is
running because the system can hang in a wait state. Item 12 also
explains that CPU A/B-bus requests queue during such DMA.
Source: https://antime.kapsi.fi/sega/files/Sattechs.pdf

The pack introduces unconditional cartridge-bus reads from an interrupt
without coordinating with the game's transfer schedule. A DMA/bus wait
that delays the game's original VBlank work is therefore a concrete
candidate, stronger than an unspecified claim that two reads are simply
"too expensive". This is NOT yet a proven cause of Rayearth's periodic
audio repeat. The documented restriction is specifically about transfers
between A and B; ordinary work-RAM-to-sound-RAM DMA is not sufficient to
establish it.

The extracted JP first-read binary contains an SCU DMA setup routine at
`0x060adc84` and a caller at `0x060a1e04`; disassembly confirms writes to
source/destination/count registers. That establishes available DMA code,
not the actual FMV transfer endpoints or overlap with our interrupt.
An attempt to trace DMA endpoints using LLDB on the existing `ssrun`
executable failed at process launch (`no such process`). No runtime DMA
trace was obtained, and the emulator itself cannot validate FPGA timing.

### Fix direction and remaining proof

A robust implementation should put the interrupt wrapper, hot code and
mutable timing state in verified free Saturn work RAM, including any
literal pools/pointers the hot path needs. Keep VBlank work bounded;
avoid clearing 128 KiB of VRAM in the first active interrupt (the full
renderer currently does that). Receive/rearm cue events at a transfer-safe
point and keep subtitle time locally, with replay-safe event identity.
Render/update VDP2 only at a point compatible with the game's DMA usage.
A generation mailbox polled in CS0 every VBlank does not eliminate the
suspected bus access, and less frequent polling merely reduces exposure.

Do not pick a work-RAM address without proving the game leaves it free.
Do not change MCU firmware or the FPGA speculatively from this evidence.
The next analytical work is to establish the FMV transfer endpoints and
find a safe game-side movie/event hook. The final full subtitle pack
still needs a physical-Saturn clean-audio check; additional stripped-down
hardware diagnostics are not required by the current investigation plan.

## Follow-up: actual DMA trace and matched read control

The user clarified that the MCU update only adds system-boot logging.
The card currently contains the 51,596-byte app with SHA-256
`8d3331cec4f17ccd3c9f7040f7e196ec86400817557a368a16dc26da3bde0d38`.
Keep it fixed for subsequent tests; it was not modified here.

LLDB could launch the existing emulator outside the sandbox. Two runs
reached the opening movie using the existing read-only pack. The second
used normal timing and recorded every SCU DMA start over 30 emulated
seconds: **245 transfers, all CPU-bus to B-bus; zero A-to-B transfers**.
The movie cue armed at 17.171 s. Register arguments were verified against
the host function's disassembly. Evidence is in
`/tmp/saroo-rayearth/dma-counts.json`, `dma-count.log`, `dma_count.py`,
and `run-dma-count/`. This does not exclude hardware-only arbitration
faults or later movie behavior, but does not support the specific A-to-B
DMA restriction as the leading explanation. Do not present it as a root
cause. The existing emulator was not rebuilt.

The next hardware control is **rayearth-read-control.eng**, SHA-256
`bce776933bb50b85f3a6170a939ce5b8aabb878e4d3671fefe37eb5384a0a1f2`.
It is a copy of the known-stuttering `rayearth-readonly.eng` with precisely
four bytes changed (pack offsets 0x6a0, 0x6a1, 0x6a6, 0x6a7):

- Tick address `0x02800624`: `mov.l @r2,r1` becomes `mov #1,r1`.
- Tick address `0x0280062a`: `mov.l @(4,r2),r1` becomes `nop`.

All sizes, addresses, C prologue/epilogue, pointer-variable loads, wrapper,
CUES records, and MCU cue-start writes are identical. When the original
cue is active, both take the same branch path; the control skips only the
two target reads. Before cue activation it follows the active branch but
performs no target read. This avoids the earlier no-op pack's code-layout
confound. It does not draw subtitles and is not the proposed final fix.
`trans check` passed, and raw BLOB disassembly verified both replacements.

Installed as the active `.eng` on the mounted SD card on 2026-11-01.
The previous active pack was verified and preserved as
`.eng.noop-with-cues`; `.eng.readonly` remains available. Readback matched
the control SHA. The MCU app was verified unchanged.

- Control clean: uncached cue target accesses are required in this matched
  comparison; prioritize removing that access from the streaming interrupt
  and use game-side state/event hooks with local timing.
- Control stutters: the C tick/code-fetch/pointer-variable path remains
  implicated even without cue target reads. Relocation/cache/bus behavior
  deserves priority; a cue mailbox protocol alone is not the fix.

The user reported that this matched read-control **also stutters**. Target
cue reads are therefore unnecessary for the failure. The C tick/code-fetch
or pointer-variable path is still implicated.

## Full movie-loop pack, pending hardware audio result

`movie-runtime/build.py` now builds a full subtitle pack without an added
VBlank handler or MCU CUES polling. It patches four verified call-target
literals in the JP `GS-9018 V1.007` first read: movie name lookup, start,
status check, and destroy. `GAME_00.CPK` selects cue 1, and the game's own
`CPK_VblIn` counter at `0x060bc9f8` supplies frame time. Other movie IDs
still call the original routines. The pack calls the original routine at
each hooked point and draws from the game's main movie loop.

The first implementation drew immediately after `CPK_CompleteDisp`; that
stalled the movie in the frame-ready wait. Moving the draw to the status
check after that wait fixed the emulator stall. The current pack at
`/tmp/saroo-rayearth/movie-runtime/rayearth-movie.eng` has SHA-256
`ea7121e3eff03496e1eb654f4b859777735f0994168f4a7fe60f83644520de82`.
It passed `trans check`, applied all four checked patches in Mednafen,
displayed English lines over advancing video at 20, 45, 75 and 105 s,
and reached the title screen by 120 s. The final build draws at most once
per game VBlank frame. Its 120-second repeat with realistic timing also
showed captions over advancing video at all four sampled points and reached
the title screen. The emulator does not prove clean audio on Saturn hardware.

On the next SD mount, the active pack had changed back to the older
`rayearth-clean-tick.eng` (SHA prefix `393354973d61`), and `mcuapp.bin`
had changed to a 52,240-byte build (SHA prefix `5458797837a4`). The
installation assertion stopped before writing anything. The user then
approved installing the movie-loop pack with this newer firmware. The active
`.eng` was installed and read back at SHA prefix `ea7121e3eff0`; the previous
active pack was preserved beside it as `.eng.before-movie-loop`. The MCU app
was rechecked unchanged at SHA prefix `5458797837a4`.

**Physical Saturn result:** The user tested the installed movie-loop pack
and reported that it is working, in response to the explicit request to
verify both rendered subtitles and audio without stutter. This confirms the
objective for this JP SD-image revision on the 52,240-byte MCU build. The
subtitle script wording and timings remain draft editorial content.

## Replay subtitle color correction

Hardware testing found that title-screen replays changed white subtitles
to black with gray shadows. Restoring the original RGB888 palette words
on every draw was insufficient: the next hardware result was black text
with a red shadow. The 180-second emulator replay reproduced this with
`movie-palette-fix/rayearth-movie.eng`; RAMCTL was `0000` during replay,
instead of the first opening's `2000`. The renderer was writing two-word
RGB888 colors into a one-word RGB555 palette.

The renderer now reads RAMCTL and writes entries 1 and 2 using the active
color format, preserving the game's global mode. The regression test at
`tests/translation/test_overlay.py` fails against the previous code and
passes with mode-aware writes, including repeated playback and palette
replacement while the same line remains visible. The rebuilt pack is
`/tmp/saroo-rayearth/movie-palette-mode-fix/rayearth-movie.eng`, SHA-256
`58d6ed2b5a2a54451f87571c2b99dde87b237ce1c823ad3e3963cb36fa3e67b8`.
It passes `trans check`. A 290-second emulator run with realistic timing
shows white text and black shadows on the first, second, and third opening
playbacks (screenshots at 25, 175, and 285 seconds in
`/tmp/saroo-rayearth/replay-palette-after/`). The second-playback screenshot
matches the scene that reproduced the old failure.

The corrected pack was installed on the SD card and read back with the SHA-256
above. The previous pack was preserved as
`.eng.before-palette-mode-fix-a456e9bb7229`; MCU firmware was unchanged,
and the card was safely ejected. On 2026-11-01, the user confirmed the
replay subtitle color bug is fixed on the physical Saturn.
