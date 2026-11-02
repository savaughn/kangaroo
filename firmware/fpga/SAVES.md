# SD-card saves on the SAROO card (plan, for review)

Status: steps 1-3 written. Step 2 (FPGA window) is simulated and built, timing
met in Quartus, not run on hardware (`rtl/SSMaster.v`; `sim/tb_bk.v`). Step 3
(MCU load, dirty tracking, flush, `backup = cart`, menu bit) is in
`mcu/backup.c` and passes `emu/fwtest.py`, including a power cut at every
sector write of a flush; it has not run on a console, and CS1 timing on the
real A-bus is unmeasured. The Mednafen spike (step 1) and the chain-format
check are in "Verified contract" and "Chain format" at the end; the MCU side
is under "Implementation status (step 3)".
Captures the design discussed on 2026-10-31.

## Framing

"Patch-free" is about not rewriting games to make them *run* — it is not a
reason to refuse saves. A real Saturn offers backup storage through the stock
BIOS, so providing it is faithful to hardware, not a violation of the
principle. The goal is not to resurrect SAROO's BIOS hook; it is to give the
stock BIOS a backup device to talk to, backed by the SD card, so users can
keep and move their saves as a file on the SAROO SD.

## Two ways to do it

### A. Emulate a Sega backup-RAM cartridge (recommended)

The FPGA already sits on the A-bus and serves cartridge ROM/RAM out of SDRAM
(exactly what the Phase-1 `memhub`/`tsdram` rework in `DESIGN.md` is about). A
backup cart is just one more device in that same address space: present the
right cartridge ID so the BIOS's backup-device detection finds it, decode a
backup-SRAM window, and back it with an SDRAM region the MCU owns. The stock
BIOS backup library and the console's own Backup Manager drive it; games see a
standard external backup device.

- No patch, no resident code.
- Catches games that poke backup hardware directly, not just ones that call
  the BIOS library.

### B. BIOS backup-library hook (SAROO's way)

Re-point `0x06000358` at our `bup_init`, keep a resident handler alive during
play, relay `BUP_*` calls to the MCU as SD files. Works without any FPGA
change and can sit alongside any cart mode — but it reintroduces exactly the
resident-agent + BIOS-region fragility we removed, and it only intercepts
library calls. Keep it as a fallback if the FPGA route proves too expensive,
not the primary.

Investigated 2026-11-02 for `1m`/`4m`/`rom:` games ([../SD_SAVES.md](../SD_SAVES.md)):
the library can be pointed at an SD-backed card image, but the BIOS restarts
itself when it boots a disc and takes the hook out, so it can't be installed
without patching the game. Not built.

The rest of this plan assumes **A**.

## Design (Strategy A)

### FPGA (Phase 2, on the Phase-1 framework)

- Add a decoded backup-RAM window in the A-bus cartridge space, served from a
  reserved SDRAM region through the same scheduler Phase 1 is fixing. Backup
  reads have the same wait-state deadline as RAM-cart reads, so they should
  ride the same path, not a slow STM32 round-trip.
- Present the backup cartridge's size-encoded ID byte so the BIOS detects it.
  Confirm the exact ID, base address, and odd-byte stride against two
  references we already have: the stock FPGA's existing cart-ID logic in
  `rtl/` and Mednafen's backup-cart emulation in `../../emu/mednafen`. Do not
  invent the values.
- Expose the SDRAM backup region to the STM32 side so the MCU can read/write
  it (Phase 1 already has the STM32 filling CDC FIFOs over this bus; same
  door).

### MCU

- On mount, load the backup image from SD into the backup SDRAM region before
  handing off to the BIOS.
- Track dirty ranges as the game writes.
- Flush back to SD (see safety below). No per-game logic — it is one backing
  store, like a real backup cart that holds every game's saves.

### SD file format

- Superseded for the SD copy (todo item 9): saves live on the SD as `.BUP`
  files, and the MCU builds the cart image from them on mount. See "Verified
  contract", "SD side". The text below is the earlier whole-image idea.
- One image file = one emulated cart (e.g. `/SAROO/BACKUP/bram.img`), matching
  the memory image the Saturn sees, so existing Saturn save editors and
  SAROO's own dump format can read it. This is what "interact with saves on
  the SD" means in practice — users pull one file to archive or edit.
- The console's internal 32 KB backup still lives in console NVRAM and we do
  not touch it; this feature is specifically the big external cart (which is
  what most users are actually short on).

### Coexistence constraint (be honest about it)

- A game running in `cart = 1m`/`4m`/`rom:` mode occupies the cartridge slot;
  on real hardware you cannot have a RAM/ROM cart *and* a backup cart at once.
  So for those games, backup goes to internal memory only — same as hardware.
  The emulated backup cart is available for every other game.

### saroocfg.txt

- `backup = cart` (default) / `off`, and optionally a size
  (`512k`/`1m`/`2m`/`4m`) under `[global]`, per-game overridable.

## Power-loss safety

- Atomic flush: write a temp file, `fsync`, rename over `bram.img`.
- Flush on a short idle timer after a write burst settles, and unconditionally
  on the reset/menu-return path (we already intercept that moment to restore
  the boot header in `../mcu/main.c`).
- Journal the dirty region so a mid-flush power loss cannot corrupt the whole
  image.

## Testing

1. **Mednafen harness first** (`../../emu/mednafen`): Mednafen emulates the
   backup cart, so use it to lock down the exact ID/addressing/format, then add
   a Kangaroo-backup model and assert the BIOS Backup Manager sees the device,
   formats it, and round-trips a save across a reset.
2. **`fwtest.py`** unit coverage for the MCU load/flush/dirty-tracking and
   atomic-write path.
3. **Hardware** via `TESTPLAN.md`: BIOS Backup Manager detects the cart and
   reports size; a game writes a save, reset, save persists; pull `bram.img`
   off the SD and confirm a desktop Saturn save tool reads it.

## Verify before committing (cheap, do first)

- Exact backup-cart ID / base / odd-byte layout / format signature — from
  Mednafen + stock RTL.
- Whether Phase-1's SDRAM budget has room for a backup region and whether the
  scheduler handles a third client cleanly.
- Confirm the BIOS path actually hits the cart window with no resident code
  present (the thing that makes A patch-free) — provable in the Mednafen
  harness.

## Phasing

1. Spike in Mednafen: nail the device contract, prove patch-free detection.
   (No hardware.)
2. FPGA backup window + ID on the Phase-1 base; sim it.
3. MCU load/flush/dirty/atomic-write + `saroocfg.txt`.
4. Hardware bring-up and the TESTPLAN checks.

## Verified contract (spike, 2026-11-01)

Sources: Mednafen 1.32.1 `src/ss/cart/backup.cpp`, `cart.cpp`, `extram.cpp`;
stock BIOS images driven in the headless harness (`emu/mednafen/ssrun`,
`--backend stock`, `--cart backup`); `rtl/SSMaster.v`, `rtl/memhub.v`,
`rtl/tsdram.v`, `mcu/fw.h`; `SAROO/tools/savetool/` for the PC format. "Run"
means observed here; "read" means taken from source; "inferred" is neither.
Emulator only. Nothing here was run on a console, and Mednafen's bus timing is
not the real A-bus timing.

### Device contract (what the BIOS sees)

| Item | Value | Source |
|---|---|---|
| Chip select | CS1, `0x04000000`-`0x04FFFFFF` | `backup.cpp` `CS01_SetRW8W16(0x04000000,0x04FFFFFF)`, read |
| ID byte | `0x21` at `0x04FFFFFF` (the word at `0x04FFFFFE` reads `0x0021`; Mednafen returns the high byte as 0, data words return `0xFFxx`) | `backup.cpp`, read; BIOS read it in every run |
| Size | 512 KiB of data (`0x80000` bytes) | `backup.cpp`, read |
| Stride | one data byte per 16-bit bus word, on the odd byte (D7-D0): card byte `k` is at address `0x04000000 + 2k + 1`; index is `(A>>1) & 0x7FFFF`, so the window repeats every 1 MiB | `backup.cpp`, read |
| Reads | 16-bit; value is `0xFF00 \| byte` | read |
| Writes | only a write with `A` odd stores, and it stores D7-D0; a write to an even address is dropped | read. The BIOS format and copy did only byte writes at odd addresses (run) |
| Pre-format | Mednafen starts with `BackUpRam Format` repeated across the first `0x200` bytes, rest zero | `backup.cpp`, read |
| Other cart IDs on CS1 | RAM carts return `0x5A` (1 MB) or `0x5C` (4 MB) in `0x04F00000`-`0x04FFFFFF` | `extram.cpp`, read |

The BIOS reads each byte as a pair of 16-bit reads in Mednafen's trace
(`0x04FFFFFC` then `0x04FFFFFE`). Only the odd byte is used by the code seen
(below), so what `0x04FFFFFC` returns is not known to matter; it is ordinary
card data (byte `0x7FFFE`) in Mednafen.

### What the stock BIOS does (run, plus disassembly of RAM)

BIOS versions driven: JP V1.01 (`sega_101.bin`), NTSC-US V1.01a
(`mpr-17933.bin`, on-screen "NTSC-4-V1.01a"), and `saturn_bios.bin`
(unidentified; same trace as JP). The three show the same accesses; the library
sits at `0x06080000` on JP and `0x060F0000` on US. Disassembly was of the JP
library as dumped from work RAM after boot, with the toolchain's
`sh-elf-objdump`; the library is not stored as plain code in the ROM (it is
relocated; the `BackUpRam Format` string and a `0x04FFFFFF` literal are not in
the ROM text), so a static disassembly of the ROM alone does not show it.
No BIOS bytes or listings are in the repo.

1. Detection, at boot and again when a game calls the library. Code in BIOS-made
   work RAM reads the byte at `0x24FFFFFF` (the cache-through alias of
   `0x04FFFFFF`). `id & 0xE0 == 0x20` selects the backup-cart path. A second
   read takes `id & 7` as a size code: 0 and 1 give `0x400` units of `0x200`
   bytes, 2 gives `0x800` x `0x200`, 3 gives `0x1000` x `0x200`, 4 gives
   `0x1000` x `0x400`; above 4 is an error. Read as block count by block size,
   those are 512 KB, 512 KB, 1 MB, 2 MB, 4 MB (inferred; only code 1, ID `0x21`,
   was run, and it gave 512-byte blocks). `id & 0xE0 == 0` takes a different
   path that checks bytes at `0x24000001` and `0x24000003` for `0x1F`, `0x5B` or
   `0xA4` (not explored).
2. Format check. The library takes the device base and block size from its
   state block (pointer at `0x06000354`) and scans the first block, odd bytes
   only, for the 16 bytes `BackUpRam Format` starting at any offset. Found:
   formatted. Not found: unformatted.
3. Unformatted device: the BIOS shows "Cartridge RAM backup not prepared ...
   initialize it in the Memory Manager" at boot (screenshot, run) and the
   Manager lists "Memory available: 0". It does not format on its own.
4. Format (Memory Manager, Cartridge Memory, Clear, Yes), run: 32 copies of
   the 16-byte signature are written first, `0x200` bytes at odd addresses
   `0x04000001`..`0x040007FF`, then every other byte of the card is written
   zero. 524,288 byte writes in all (the whole 512 KiB). No other nonzero data.
   Reads afterwards: about 1.06 M, a scan of the card.
5. Boot over a preformatted card: no message, no writes. About 10 k reads.

Patch-free detection: proven in the emulator. Stock BIOS, stock (Mednafen) CD
block, no cart firmware, no resident code of ours. Every access to the window
came from BIOS-installed code (PC `0x0600122E`, `0x06080xxx` or `0x060F0xxx`).
Detection, the unformatted message, format, copy-in and a second boot that
lists the save all ran without any patch.

Round trip (run): a 1-item internal save was copied to the cart in the Memory
Manager (512 byte writes, one block). A fresh boot (new internal memory,
card image reloaded, which stands in for reset and power cycle) listed it under
Cartridge Memory with "Memory available: 8071" (explained under "Chain format"); the card was not
written during that boot. Not driven: a game writing its own save (four JP games were run
with a formatted card and scripted button presses and never touched the card
beyond the boot scan), so the games' own `BUP_Write` path is exercised only
through the Manager's copy, which uses the same library.

### On-card layout (run for the first two blocks; chain format read from savetool)

- Block size `0x200` for ID `0x21` (run). Block 0: the signature, 32 copies in
  `0x200` bytes. Block 1: zero (the BIOS writes zero; savetool treats blocks 0
  and 1 as reserved). Saves start at block 2. No allocation bitmap is written:
  everything outside block 0 stays zero until a save arrives (555 nonzero bytes
  after one copy: 512 signature, 43 save).
- First block of a save (run, block 2 at `0x400`): u32 `0x80000000`; bytes 4-14
  the name, `SPIKETEST01`, NUL padded in byte 15 position (name field 12 bytes,
  11 characters); byte `0x0F` language; `0x10` comment (10 bytes); `0x1A` date
  u32; `0x1E` data size u32; `0x22` u16 block list terminated by `0x0000`; data
  follows the terminator (at `0x24` for a one-block save). Multi-byte values
  are big endian. The values written were ones I put in the internal save and
  the BIOS copied them unchanged, so this confirms the BIOS reads and writes this
  layout, not that every field means what savetool says.
- Continuation blocks, free-block rule and the multi-block chain: checked
  later, see "Chain format" below. (First read from `ss_bup.c`, which assumes
  the 32 KB internal card with 64-byte blocks.)
- Date: the BIOS library's own format; not decoded here.

### `.BUP` (PC tool) format

Source: `SAROO/tools/savetool/bup_format.h` and `ss_bup.c` (read; the licence
is unchecked, so this is a description, not copied code). Credit in that header:
Cafe-Alpha. Not checked against any PC save tool here, and no web reference
was consulted.

- 64-byte header then the save data (`datasize` bytes). Header, big endian:
  `0x00` `Vmem`; `0x04` u32 save id; `0x08` 4 bytes usage counters; `0x0C` 4
  unused; `0x10` name (12); `0x1C` comment (11); `0x27` language; `0x28` date
  u32; `0x2C` data size u32; `0x30` u16 block size; `0x32` u16 pad; `0x34` date
  u32 again; `0x38` 8 unused.
- savetool's own export fills magic, name, comment, language, date and data
  size, and leaves save id, counters and block size zero. A tool that reads
  `.BUP` evidently tolerates that; unverified here. Required fields for our
  writer: not established.
- The header holds one directory record, so one `.BUP` is one save. A `.BUP`
  cannot carry several saves.
- savetool also has a `.SRO` ("SSAVERAW") export, its own wrapper with a CRC;
  not relevant here.

### SD side: who owns a save

The save header has a name, comment, language, date and size, and no product
ID. The card is one shared pool: any game sees every save, as on a real
cartridge. So the MCU cannot tell from the card which game a save belongs to.
`todo.md` says both "one `.BUP` per save" and "one `.BUP` file per game"; the
format allows only the first. Options, not decided:

- A. Folder per game, one `.BUP` per save: `/SAROO/BACKUP/<product-id>/NAME.BUP`.
  The MCU attributes a save to the mounted game when it first appears or changes
  at flush. Mount loads that folder (plus, optionally, a shared folder).
- B. One flat folder of `.BUP` files plus a small index mapping name to game.
- C. One file per game in a container of our own (several `.BUP` records
  back to back). Not readable by PC tools without a splitter; only fits the
  wording "one file per game".
- D. One `.BUP` per game, holding only that game's single save. Fails for
  games that keep several saves, and for a second save slot.

Isolation (only this game's saves on the mounted card) changes what a game can
see: a game that reads another game's save (cross-title data) would not find
it. Whole-pool mount avoids that, at the cost of the 512 KB being shared.

### What the RTL must decide and show

Stock behaviour (read): `ss_ram_cs = ~SS_CS0`, so `memhub` serves only CS0. CS1
is not routed to SDRAM. It is answered by the constant mux `ss_cs1_data_out`:
for any `SS_ADDR[23:16] == 0xFF` with `SS_CTRL[13:12]` of `10` or `11` it returns
`0xFF5A` (1 MB RAM cart) or `0xFF5C` (4 MB); otherwise `0xFFFF`. CS1 writes are
ignored and CS1 reads generate no wait (`SS_WAIT` comes from `memhub` only).
So the stock FPGA has an ID for RAM carts at CS1 and no backup RAM at all.
`ss_rd_start` and `ss_wr_start` already fire on any chip select, so the start
strobes need no change. `SS_CTRL[13:12]` already uses all four values (`00` boot
ROM, `01` data cart, `10`/`11` RAM carts; MCU defines `CART_ROM 0x1000`,
`CART_1M 0x2000`, `CART_4M 0x3000`). `ss_reg_ctrl` bits 14, 11-10 and 7-0 are
unused in the RTL.

Decisions:

1. Mode select. A new `SS_CTRL` bit (14 is free) or a fifth encoding, so the
   backup window and the `0x21` ID are on for every game not in `1m`/`4m`/`rom:`
   mode. Backup and RAM/ROM modes are exclusive: both answer CS1 `0x04FFxxxx`
   with different IDs, so a game in `1m`/`4m` mode loses the card, as on
   hardware.
2. Serve CS1 from SDRAM. `ss_ram_cs` becomes `~SS_CS0 | (~SS_CS1 & backup_en)`;
   the read mux (`ss_ram_data_out` versus `ss_cs1_data_out`) and `SS_WAIT` must
   follow. The SDRAM address is a new mapping for CS1 (a base plus `A[20:1]`
   for 512 KB), since `SS_ADDR` has only 24 bits and the chip selects are what
   tell CS0 and CS1 apart.
3. Byte lanes. Store card byte `k` at SDRAM byte `base + 2k + 1`. By `ss_ram_din`
   and the CS0 convention that is the same lane the Saturn drives (D7-D0 goes to
   the high byte of the SDRAM word, as for any odd CS0 address), inferred, not
   simulated. Writes: honour only the strobe for D7-D0 and ignore the other, as
   Mednafen does. Reads: return `0xFF` in the high byte and the stored byte low
   (the BIOS uses only the low byte).
4. ID. Return `0x21` at the `0x04FFFFFE`/`0x04FFFFFF` word, ahead of the window
   read, for a 512 KB card. Mirror the window as Mednafen does (index
   `(A>>1) & 0x7FFFF`) unless there is a reason not to; the BIOS does not read
   the mirror. Other sizes (`0x22`-`0x24`) follow from the BIOS table above but
   were not run: ship `0x21` first.
5. Initial content. The SDRAM region is not formatted by the FPGA. If the MCU
   loads nothing, the BIOS shows the "not prepared" screen, which is the
   correct behaviour for a blank card. The MCU can instead write the 32
   signature copies (or a loaded image) before the BIOS starts.

What the BIOS must see: at `0x04FFFFFF` (read as byte or the `0x04FFFFFE` word)
the value `0x21`; at `0x04000001 + 2k` the card byte `k`, stable across
repeated reads; writes of a byte to an odd address take effect before the next
read of it; reads within the A-bus wait budget of CS0 (the same Phase 1 deadline;
CS1 timing on hardware is unmeasured).

### SDRAM and the MCU path

- Size: the schematic (`SAROO/HW/SDRAM.SchDoc`) names Samsung K4S511632B (512
  Mbit, x16, 64 MB) and `tsdram.v`'s default is a 512 Mb part with the 64 MB
  map. Not measured on a board.
- Saturn path (read): `ss_ram_addr = {0, ST_CTRL[12] & SS_SCLK, SS_ADDR[23:0]}`,
  so the CS0 window is SDRAM bytes `0`-`0xFFFFFF` (page 0). RAM cart modes
  use `0x400000`-`0x7FFFFF` (`0x02400000`), `TRANS_ADDR` packs from `0x800000`
  (`0x02800000`-`0x02FFFFFF`).
- MCU path (read): FMC at `0x61000000` (`SDRAM_BASE`) is a 16 MB window,
  `st_ram_addr = {ST_CTRL[11:10], fsmc_addr[23:0]}`, so `ST_CTRL[11:10]` picks one
  of four 16 MB pages. Nothing in `firmware/mcu` sets those bits, so the MCU only
  ever sees page 0 today.
- Used in page 0 by the firmware (`fw.h`): `0x000000` ssfirm.bin, `0x080000`
  game list, `0x0A0000`-`0x0C0000` message, info, pick list, command log, paths.
  Free: `0x0C1000`-`0x3FFFFF` (rom mode uses `0x000000`-`0x3FFFFF`; backup is
  exclusive with it), and pages 1-3 (48 MB) that the Saturn cannot reach
  except through the odd `ST_CTRL[12]` bit.
- A 512 KB card is 1 MiB of SDRAM at the stride above, so it fits in
  `0x100000`-`0x1FFFFF` of page 0 with no page switch. A 4 MB card would be 8 MB
  and needs another page (RTL maps CS1 to page 1, and the MCU sets
  `ST_CTRL[11:10]` to reach it, with care for other MCU SDRAM users). No
  shortage of SDRAM either way.
- The MCU reaches bytes with the same `0x61000000` window; it must step by 2 to
  walk a card. Bus A and the MCU already share `memhub`, whose write-through
  cache invalidation covers the MCU writing under a running Saturn.

### MCU cost of walking the on-card format (estimate, nothing written)

`mcuapp.bin` is 59,420 of 65,536 bytes: 6,116 free. Rough Thumb-2 estimates:
a block scan and chain walk that exports one save to a `.BUP` buffer, 500-700
bytes; the reverse (allocate blocks, write chain, set header) 700-1,000; `.BUP`
header build and parse 250-350; the mount-time load and flush-time diff
(which saves are new or changed, which belong to the game) 600-1,000 on top of
FatFs calls already linked. Total about 2.0-3.0 KB, roughly 35-50 percent of
the headroom. RAM for a free-block bitmap: 128 bytes for 1024 blocks. This is
a guess from the shape of `ss_bup.c` (about 260 lines), not a measurement; the
real number needs the code, and the multi-block case is untested on the BIOS.

### Open items

- A game's own save over a formatted card was not driven; confirm on a game or
  with a multi-block Manager copy.
- Size codes above 1 and the `id&0xE0==0` path are untested here. (Multi-block
  chains and the free-block rule are now checked: "Chain format".)
- `.BUP` field requirements of real PC tools, and the BIOS date format.
- CS1 read/write timing and wait states on the real A-bus; Mednafen has none.
- Which per-game save layout on SD: decided, option A (step 3 below).
- Where the backup region sits in SDRAM: `0x100000`, page 0, no page switch.
- Harness note: `ssrun` with the default `--backend saroo` crashed on startup
  (`cdb.c` reads `MEM_STAT`, which `emu/mednafen/saroo/hostify.py` did not map).
  Fixed in step 3; the spike itself used `--backend stock`.
- The temporary trace patch to Mednafen (access log with PC, image dump,
  blank-card and preload switches) was local and is not committed.

## Implementation status (step 2, simulated only)

What was built (`rtl/SSMaster.v`):

- Enable: `SS_CTRL` bit 14 (0x4000), written by the Saturn like the other
  bits (the MCU can only read `SS_CTRL`, FSMC `0x14`). The window is on only
  when bit 14 is set and `SS_CTRL[13:12]` is `00`; with a RAM/ROM cart
  selected, or bit 14 clear, CS1 behaves exactly as before (`0xFF5A`/`0xFF5C`
  ID at `0x04FFxxxx`, else `0xFFFF`, no wait, writes ignored). Reset value
  `0x0300`, so off. Note the current menu writes `SS_CTRL` whole and
  defaults to the 4 MB cart (`0x3000`), so step 3 must make the menu choose
  mode `00` plus bit 14 for games that get the backup cart.
- CS1 goes through `memhub` as bus A like CS0 (`ss_ram_cs = ~SS_CS0 | bk_sel`),
  SDRAM byte address `0x100000 | SS_ADDR[19:0]` of page 0 (card byte `k` at
  `0x100000 + 2k + 1`, mirror every 1 MiB for free). `SS_WAIT` follows.
- ID: the word at `SS_ADDR[23:1] == 0x7FFFFF` reads `0x0021` (Mednafen's
  value, high byte 0). Everything else reads `0xFF00 | byte`. The last card
  byte is hidden behind the ID at `0x04FFFFFF` but readable at `0x040FFFFF`.
- Write: stored only when `SS_WR0` is low (the SDRAM high byte, which holds
  D7-D0 by the existing byte swap); the other lane is masked, so a write with
  only `SS_WR1` is dropped.
- Collisions: nothing in `mcu/` loads or uses SDRAM `0x100000-0x1FFFFF`
  (fw.h users: `0x000000` ssfirm, `0x080000`-`0x0C1000`, `0x800000` TRANS; the
  menu's SDRAM scratch is `0x200000`). A Saturn CS0 access to
  `0x02100000-0x021FFFFF` aliases the card; the menu and games don't use it
  in non-rom modes, rom mode is exclusive with the backup cart.

MCU register interface (FSMC `FPGA_BASE + offset`, 16-bit):

| Offset | Read | Write |
|---|---|---|
| `0x30` | bit 0 = sticky "backup written": set by any stored Saturn write to the window; bits 15:1 are 0 | write with bit 0 = 1 clears it; a store in the same clock wins; bit 0 = 0 does nothing |
| `0x32` | 16-bit counter of stored Saturn backup writes, free running, wraps, reset only by FPGA reset | ignored |

Use: clear `0x30`, later a set bit means "check the card". The card has
settled when `0x32` is unchanged across a quiet interval (a few ms is ample;
a write is in SDRAM within a few hundred ns). Find what changed by comparing
with a shadow copy in SDRAM. MCU writes do not set the bit. Reads of other
offsets are unchanged. I chose the sticky bit plus counter; no per-block
bitmap. On the stock bitstream these offsets read `0xFFFF` (check
`MEM_STAT != 0xFFFF` first).

Simulation (`sim/run_bk.sh`, `sim/tb_bk.v`, run from `sim/regress.sh`): full
`SSMaster` top (hoisted for Icarus by `hoist.py --wires`), pin-level A-bus and
FSMC, SDRAM model. About 9,500 checks per run: ID, window mapping, first,
last and mirror bytes, high byte `0xFF`, lane check by back door, even-strobe
writes dropped, dirty bit and counter, MCU and Saturn on the same byte,
random CS1/CS0/STM32 mix, whole-SDRAM compare, enable-clear behaviour.
Breaking the mapping (`000001` to `000010`) gives 290 failures; moving the
write mask off the `WR0` lane gives 4. Results: seeds 1-20 pass; seed 7 with
`-DNOMCU` passes. `regress.sh` runs seeds 1, 2, 3, 7, 10, 11, 15 and 7 with
`-DNOMCU`.

Late CS1 reads (found and fixed): under random STM32 traffic, seeds 7, 10,
11, 15 had 2-3 CS1 reads each with WAIT still low at the deadline (seed 15
also one SDRAM "row above model storage" error). Cause: the CS1 address map
was selected by `SS_CS1` itself, a second sample of an asynchronous pin next
to `sscs_s0`. `tsdram` decodes `a_addr` into `a_bank/a_row/a_col` one clock
before it is used, and relies on the Saturn address being stable several
clocks before `ss_rd_start`. For CS0 that is true. For CS1 the mapping only
switched after CS fell, and when CS1 fell on the same clock edge the two
samples took different edges, the first command went out with the CS0 row
(a wrong ACT, then PRE and ACT again), costing 4-5 clocks. Bank bits are the
same in both maps; the row bits differ. The bench was right: its CS1 timing
is the same as CS0's (address and RD one A-bus clock before CS), and
the failures were exactly the reads whose CS1 edge coincided with a clock
edge, which random phase in hardware does produce.

Fix (`rtl/SSMaster.v`): the map select `bk_map` comes from `sscs_s0`
(CS1 is the only CS that can be low with CS0 and CS2 high), so `ss_ram_addr`
settles one clock after `sscs_s0`, deterministically. `bk_hold`, a register
high in the clock `ss_rd_start` is, goes to `memhub` (`a_hold`, ORed into
`tsdram`'s `a_new`) and holds bus A's first command for that one clock while
the registered decode catches up. WAIT is unaffected (`cachebus` still
drops it on the read); CS1 reads issue one clock later than CS0 reads. CS0
is unchanged apart from the extra OR. First attempt, with the hold as a
combinational `bk_sel & ss_rd_start`, fixed the sim but took the pin into
`a_ack` and missed setup by 0.326 ns; the registered hold is the version in
the tree.

Quartus (25.1): slow 85C setup +0.131 ns on `clk[0]`, slow 0C +0.657, hold
+0.432/+0.382, LEs 2,403 (was 2,324 before the window). The earlier -0.132
ns miss (`a_bank[1]` to `m_ba[0]`) did not recur; it was placement noise
around a thin margin, not closed by a change to that path. The margin is
small and varies with the fitter seed, so treat any further logic added to
`SSMaster.v` as likely to need a re-check. `out/rtl` holds this build; it
was not installed.

- Unmeasured: A-bus CS1 timing, and which of `SS_WR0`/`SS_WR1` the SCU
  asserts for a byte write to an odd address (repo has no evidence; chosen to
  match the existing CS0 lane wiring). A word write to an even address with
  both strobes would store D7-D0, which Mednafen drops; the BIOS doesn't do it.

## Chain format (Mednafen, BIOS-driven, 2026-11-02)

How: `ssrun --backend stock --cart backup` on a one-track audio disc, so the
BIOS stops at the CD player and the Memory Manager (Up, A) can be driven with
`--press`. The internal memory (`.bkr`, 32 KB, 64-byte blocks) and the cartridge
(`.bcr`, gzip of the 512 KB card) were seeded before the run from
`emu/bkmodel.py`, a separate Python model of the layout, and read back after
it. Saves hold synthetic bytes only; no BIOS bytes are kept. All of it is the
emulator's BIOS and card, not a console.

Run results:

- Internal memory seeded with a 3000-byte and a 700-byte save (53 and 13
  blocks of 64 bytes, block lists spilling over many continuation blocks): the
  Memory Manager listed both, with their names and comments. "Copy Item to
  Cartridge" of the 3000-byte one wrote a 6-block chain on the cart:
  `0x80000000`, name, language, comment, date, size, then at `0x22` the
  entries `0003 0004 0005 0006 0007`, `0000`, and the data from `0x2e`; blocks
  3-7 start with four zero bytes and carry the stream from byte 4. The data
  came out identical. So the layout in `backup.c` is the BIOS's own, for one
  chain written by the BIOS (6 blocks, 512-byte blocks) and many read by it
  (53 blocks, 64-byte blocks, list across blocks). That chain is kept as
  `emu/bios_copy_chain.bin` (blocks 0-7) and `fwtest.py` flushes it to a
  `.BUP` and rebuilds the same bytes from that `.BUP`.
- A card built by `bkmodel.py` (and byte for byte by the MCU in `fwtest.py`)
  with saves of 1, 6 and 277 blocks, the last with a 276-entry block list that
  spills out of the first block (239 fit): the BIOS listed all three.
- Remove Item on the cart zeroed only the first word of the save's first
  block. The rest of the chain stays as stale bytes. A walker must therefore
  trust only a first block that starts with `0x80000000`, and a block is free
  if no valid save lists it.

The rules, as used by `backup.c`:

- Stream: u16 numbers of every block of the save but the first, a u16 zero,
  then the data. Blocks in chain order: the first from `0x22` (478 bytes),
  the others from 4 (508 bytes). A save of `d` data bytes needs the smallest
  `n` with `478 + (n-1)*508 >= 2n + d` (the BIOS wrote 6 for 3000, which
  `bkmodel.py` also gives).
- Free blocks are the ones no valid save refers to; blocks 0 and 1 are
  reserved. The BIOS writes no allocation table.
- "Memory available" is not a block count. For `F` free blocks it is
  `floor((capacity(F) - 2F) / 64)`, i.e. the largest save that would still fit,
  list overhead and the first block's 34-byte header included, in 64-byte
  units: `(506F - 30) / 64` for the 512-byte cart, `(58F - 30) / 64` for the
  internal memory. Four observations fit it exactly: 8071 (F = 1021, one block
  used), 8032 (F = 1016, 6 used), 5834 (F = 738, 284 used) on the cart, and 401
  (F = 444) on the internal memory. So the 8071 after the one-block save was
  correct and shows no misreading.
- The Size column of the Manager is in 64-byte units too: 3 for 100 bytes, 12
  for 700, 48 for 3000, 2188 for 140000. That is `ceil((d + X) / 64)` with `X`
  between 29 and 32 (four points); the `.BUP` block size field (`0x30`) is
  left 0 (savetool does too), so what a PC tool makes of it is unverified.

Not checked: a save the BIOS itself spreads over a chain that is not ascending
(the walker reads any order), what a game's own `BUP_Write` allocates (the
Manager's copy uses the same library), a block-size code other than `0x21`,
and the stale-chain case where a removed save's blocks are reused by a new one
(only the walker's rules above cover it).

## Implementation status (step 3: MCU and menu, emulator only)

Files: `mcu/backup.c` (new), `mcu/main.c` (config, mount, menu return, poll),
`mcu/fw.h`, `mcu/drive.c` (`drive_streaming`), `mcu/fwupdate.c` (CRC shared),
`saturn/menu.c` and `saturn/main.h` (the bit). `emu/fwtest.py` tests it.

- **Switch.** `backup = cart | off` in `saroocfg.txt`, `[global]` or per game
  (read like `cart_boot`), default off. With `cart` and no `cart =` line the
  game gets mode `00` plus `SS_CTRL` bit 14; an explicit `1m`/`4m`/`rom:` wins
  and there is no card; `cart = none` keeps it. Nothing in the code showed that
  games benefit from the card by default, and the menu's default 4 MB cart is
  what hardware runs have used.
- **Menu.** `MC_MOUNT` answers `MOUNT_BACKUP` (`0x0400`) and the cart-boot
  `MC_HELLO` answers `HELLO_BACKUP` (`0x0010`); the menu turns either into
  `CS0_BACKUP` (`0x4000`) in its `SS_CTRL` write. An old menu ignores them (no
  bit, so the card is off and nothing is lost); an old MCU never sets them.
  The MCU cannot write `SS_CTRL` (FSMC `0x14` is read only).
- **Old bitstream.** The version register reads `0x1206` on the stock and the
  new RTL, so it cannot tell them apart. Register `0x30` can: stock gives
  `0xffff`, the new RTL a value with bits 15:1 zero. `bk_supported()` tests
  that; if it fails the setting is ignored, the game keeps its cart, UART says
  "backup: off (old FPGA)", and register `0x30` is never written.
- **Mount** (`bk_mount`): formats the card in SDRAM `0x100000` (1 MiB: zero,
  then 32 signatures), loads `/SAROO/BACKUP/<product id>/*.BUP` (id with
  anything but letters, digits, `-`, `_` turned to `_`), claims blocks first fit
  in directory order, clears `0x30`. A `.BUP` loads only if its name field is the
  file's name, is not a duplicate, has `Vmem` and the right size, and fits; else
  it is left alone and logged. A directory or file that errors makes the folder
  read only for the session: the game still has the card, nothing is written
  or deleted. A missing folder is just empty (created at the first flush).
  There is no shadow copy in SDRAM: change is found by a CRC-32 of each save's
  `.BUP` bytes, computed from the card, against one taken at mount or at the
  last flush (96 saves at most, 20 bytes each in RAM). That reads only the
  blocks of saves, and the range reserved for a shadow stays free.
- **Detect and flush.** `bk_poll` runs every 10 ms from the main loop: when
  `0x30` is set and `0x32` has not changed for 0.3 s it flushes, unless data
  sectors are streaming (`drive_streaming()`: the drive reading a data track),
  in which case it waits; CDDA playback does not defer, and neither does a drive parked on a
  full buffer (`BFUL`), which reads nothing. `bk_off` flushes at the
  menu return (`MC_HELLO`) and before the next mount, then the card is off.
  One mutex keeps the two threads out of each other; the file system lock is
  taken per FatFs call or per chunk, so the drive thread's sector reads go on
  between the writes of a flush. `0x30` is cleared before the card is read, so a
  store during the flush sets it again.
- **Flush.** The card is walked for first blocks, each chain is checked
  (blocks in range and unclaimed, size fits the chain). A valid save with a
  new or different CRC is written to `NAME.tmp`; `FLUSH.JNL` gets the name and
  a newline; `NAME.BUP` is renamed `NAME.bak` (an old `.bak` unlinked first,
  `f_rename` does not overwrite); `NAME.tmp` becomes `NAME.BUP`; the journal
  goes. A save whose first block carries a name but whose chain is bad is left
  as it is. A saved name no longer on the card has its file renamed to `.bak`.
  With no signature in block 0 nothing is flushed. Names: the 11-character
  save name, sanitised as above, is the file stem. If that stem is already
  another save's (compared without case: `A B` and `A_B`, `Abc` and `ABC`) or
  a file in the folder that mount left alone, a new save takes `~1` to `~9`
  after it (`A_B~1.BUP`, 17 characters at most). Mount reverses it: a file
  loads if its stem is the sanitised header name with or without one `~digit`;
  the real name is in the header, and two files with the same header name load
  only once. The suffix stays with the save while it is on the card, so no
  file is rewritten for it. A file left alone is never overwritten or moved.
  A name longer than 17 characters is left alone at once.
- **Journal.** At mount, a `FLUSH.JNL` ending in a newline names a save: if its
  `.tmp` exists (it was complete, the journal is written after it; a removal
  unlinks any `.tmp` before its journal) the swap is finished (`BUP` to `bak`, `tmp` to `BUP`); with no `.tmp` and no `.BUP`
  the `.bak` goes back. A journal without the newline is ignored. A stray
  partial `.tmp` is left in the folder, not loaded, and rewritten by the next
  flush of that save. The dirty region is one save, i.e. one file.
- **Limits.** Saves written since the last flush are lost if the console is
  powered off. The write is chunked but a disc read can still wait one SD
  write. The `.bak` of a save is the last version before the latest flush,
  not a history. There is no raw card image export (`todo.md` item 9, optional
  second export), left out for the size of `mcuapp.bin`.
- **Tests** (`emu/fwtest.py`, section "backup cart"): fake FPGA registers as
  in the table above (sticky bit, write-1-clears, counter, MCU stores don't
  count, `0xffff` when `bk_present` is false); build/parse against
  `bkmodel.py` for 0, 1 and 3 saves (277 blocks with a spilled list); the BIOS's
  own chain both ways; flush of a change, a new save, a removal, a format; quiet
  time; deferral while streaming; `backup = off`, global and per-game; old
  bitstream; read only after a failed load; recovery from hand-made states; a
  power cut at every sector write of three flushes (change, new, remove), each
  remount checked for the old or new save whole. A sector write is the unit:
  a cut inside a sector, and the SD card's own write-back, are not modelled.
- **Harness.** `emu/mednafen/saroo/hostify.py` now maps `MEM_STAT`, so the
  default `ssrun` backend starts. `backup.c` is not hosted in it: that needs
  FatFs on the host and Mednafen's backup cart to feed the FPGA flag, so the
  end-to-end check is by file: the MCU's card layout loads in Mednafen's BIOS
  (above), and the BIOS's chain flushes in `fwtest.py`.
- **Size.** `mcuapp.bin` is 64,036 of 65,536 bytes (was 59,420; the limit is in
  `mcu-gcc/app.ld`), 1,500 free. `backup.c` is about 3.6 KB of that; the 63,000
  aim for item 8's headroom was missed by 572. RAM: about 3 KB of DTCM.
