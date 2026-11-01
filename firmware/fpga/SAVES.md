# SD-card saves on the SAROO card (plan, for review)

Status: proposal, nothing implemented. Captures the design discussed on
2026-10-31 so it can be reviewed later.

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
