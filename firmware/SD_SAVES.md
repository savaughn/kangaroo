# Saving to the SD card through the BIOS backup library (route B; built with SAROO's boot)

Status: built the way "Update 2026-11-03" below describes, as the per-game "Saves: SD card" setting (`saturn/savemem.c`, `mcu/savemem.c`). Each such game gets two devices: system memory (device 0) and the emulated backup cart (device 1), unless `saroocfg.txt` names a cart mode for it (`cart = 4m` keeps its RAM cart). Tested in `fwtest` and Mednafen's BIOS; on a console, OutRun (Japan) with system memory only. The sections before the update record why it was first judged not buildable, through the BIOS's own boot. For copying console-memory saves to the SD card by hand,
for any game, this route is replaced by **Manage saves** on the Start page: it
opens the BIOS Memory Manager over the emulated backup card, loaded from
`/SAROO/BACKUP/CONSOLE/` (`firmware/README.md`, "Manage saves"; not run on a
console). The hook itself, which would save automatically, stays not built. The route was meant for games in `1m`, `4m` or `rom:` cart
mode, where the RAM or ROM cart holds the slot and the emulated backup cart
(`fpga/SAVES.md`, item 9) can't be used. The BIOS backup library can be pointed
at an SD-backed card image from the Saturn side, and that works (Mednafen,
below). What can't be done is putting the hook in place on a real boot: the BIOS
restarts itself when it boots the disc and rewrites the one word that matters,
and no code of ours runs after that and before the game. `rom:` has a second
problem: the ROM image replaces ssfirm. Nothing in `mcu/` or `saturn/menu.c`
changed. `saturn/bupsd.c` and its tests are kept as the proof of what works.

The earlier proposal for this file (a `<product-id>.bin` image per game, a
resident handler, `backup = sd`) is replaced by what was found. The save layout
is now the `.BUP` files of `fpga/SAVES.md`, which this route would have shared.

## Findings (2026-11-02)

Everything here was observed in Mednafen 1.32.1 with the real BIOS (US 1.01a
and `saturn_bios.bin`; the JP 1.01 image doesn't start the test cartridge in
Mednafen, so only its library was compared, below). Nothing ran on a console.
No BIOS bytes or listings are in the repo; this is a description.

### The BIOS library

- `0x06000358` holds the address of BUP_Init, which is in BIOS ROM. A game
  calls it with a library buffer (`0x4000` bytes), a work area and a 3-entry
  config array. The ROM routine has the BIOS decompress its library into the
  buffer and runs the library's init with the work area and the config.
- That init stores the work area's address at `0x06000354` and fills the first
  11 words of the work area with the library's entry points, in this order:
  Init, SelPart, Format, Stat, Write, Read, Delete, Dir, Verify, GetDate,
  SetDate. A game calls the others through that table. The table is the
  library's, in the game's buffer.
- Calls, as the test made them: `Stat(device, 0, &stat)` fills six words (total
  size, total blocks, block size, free size, free blocks, saves).
  `Write(device, &dir, data, mode)`: mode 0 overwrites a save of that name,
  mode 1 returns 6 for it. `Read(device, name, buf)`, `Verify(device, name,
  buf)` (7 on a mismatch), `Delete(device, name)`, `Dir(device, name or "",
  max, table)` (returns how many), `Format(device)`. Device 0 is the console's
  own memory (32 KB, `0x40`-byte blocks), device 1 the cartridge. `Stat` on an
  unformatted card answers 2; with no cartridge found, 1.
- Init finds the cartridge by reading the ID byte at `0x24FFFFFF`. An ID with
  `0xE0` bits `0x20` is a backup cart, the low three bits give the size (`0x21`:
  512 KB, `0x200`-byte blocks). The FPGA answers `0x5A` or `0x5C` there in `1m`
  and `4m` mode, so in those modes the library finds no cartridge. Reading the
  card, it uses a single base constant (`0x24000000`, set when a device is
  selected) and the byte stride of the real cart (data on the odd byte).
- The three libraries compared (JP 1.01, US 1.01a, `saturn_bios.bin`, taken
  from work RAM after a boot) have the same code, and each holds the ID address
  and the card base once, at the same places.

### The redirect works

With the two constants above changed in the game's copy of the library, and the
library's init run again, the stock library treats a card image anywhere in
memory as the cartridge. `bupsd.c` does that from a hook at `0x06000358`: let
the BIOS's init run, replace the two constants (only if each is found exactly
once), run the library's init again, and wrap Format, Write and Delete in the
table to count in the image's first byte. The wrappers and the hook sit in
ssfirm's image in cart SDRAM, which a game doesn't write in `1m`/`4m` mode
(the MCU changes 16 bytes of its header and nothing else; `rom:` loads the ROM
over it), so only the vector word itself is in game-writable memory.

`emu/bupsd_redirect.py` runs `firmware/saturn/test/bupsd_test.bin` (a cartridge
that plays a game, with the card in low work RAM) three times: a formatted empty
card (two saves written, one overwritten, one refused, listed, read, verified,
re-init), the same card again in a new process (saves read back, one deleted),
and an all-zero card (Stat answers unformatted, Format, then the first steps).
`bkmodel.py`, which is written from `fpga/SAVES.md` and not from the MCU code,
reads the saves back out of the image. 13 checks pass. This proves the library
redirect and the layout, nothing about the boot (next section) or the MCU.

### Where the handler can live

- Work RAM. The BIOS's own code and data fill `0x06000000`-`0x06000AFF`; what
  is zero after `0x0B00` is the IP, stack and general game area. Games use all
  of high and low work RAM and can overwrite any of it. Nothing there is sound.
- The MCU's drive buffers (`mcu/drive.c`) are in MCU RAM; disc data reaches the
  Saturn through the FPGA FIFO. They don't come near Saturn memory.
- Cart SDRAM, inside the ssfirm image: sound, for the code and its variables
  (above). `rom:` is out, since the ROM overwrites the image and the cart-boot
  path can't run there.
- The vector. In every case the word at `0x06000358` is in work RAM, so a game
  that clears or reloads the system area loses the hook; that is a small risk
  next to the next one.

### Why it can't be installed

`bupsd_boot.bin` does what `menu.c`'s `game_boot` does, in that order: sets the
card up, installs the hook, boots the disc with the BIOS's `loadcd_boot`. In
three games (Sega Ages OutRun, Batsugun, Sol Divide; the US BIOS, our CD-block
code) the vector held the hook until the BIOS started its disc boot, and was the
BIOS's own value (`0x0007D600`) again about half a second after: the
master's PC went to the BIOS reset entry, the BIOS re-ran its start-up (logo
loop), and the cartridge was not started again (a counter the cartridge keeps in
the card image stayed 1). Hook at 14 and 16 s, BIOS value at 18, 22 and 40 s. The
same holds when the BIOS boots the disc itself after SYSRES (no ssfirm runs
then at all). So nothing of ours runs between the BIOS's initialisation of the
vector and the game's first call.

Ways to get code to run there, none taken:

1. Patch the game: the MCU or `cdboot.c`'s IP buffer (which `area_patch` already
   edits for the region) gains a few instructions that install the hook before
   the IP continues. The IP's security code can't change, so the code goes in
   game-specific places. That is the patch-based route this firmware left
   (`DESIGN.md`) and it breaks per game.
2. A resident agent on the slave SH-2. Games start, stop and reuse the slave,
   and the BIOS restart stops it.
3. Something a restart doesn't clear (SCU DMA set up before the boot, say). Not
   tried: it depends on the BIOS and every game leaving that level alone, which
   isn't a foundation for saves.

A game that carries its own copy of the backup library, or installs one from
the disc, never calls the vector and would not be caught by any of this. No
game was found doing either; not searched for.

### Recommendation

Leave `1m`, `4m` and `rom:` games on the console's own memory, as on real
hardware (a RAM or ROM cart and a backup cart can't be present together either).
Everything else gets saves from item 9. If route B is wanted anyway, patch (1)
is the one with a chance, and it is a decision about the firmware's principle,
not an engineering detail.

If the hook could be installed, the MCU side is small: `backup = sd` (only with
an explicit `1m`/`4m` cart, booted through the cartridge), the same mount and
flush, with the Saturn's counter byte at `BK_ADDR` standing in for the FPGA's
written flag, and a reply bit for the menu. It was built once: +164 bytes on
`mcuapp.bin` (63,572 to 63,736 of 65,536). It was not tested and was removed.

## Update 2026-11-03: the hook can be installed, with SAROO's boot

The "why it can't be installed" section above holds for a boot through the BIOS's
`loadcd_boot`. SAROO's own boot avoids that restart, and needs no per-game patch.
Built as `saturn/savemem.c`; `saturn/test/bupboot.c` is its test cartridge in
Mednafen, with our CD-block code. It follows `SAROO/Firm_Saturn/game_load.c` (`bios_cd_cmd`, `read_1st`) and
leaves out `patch_game`.

How it works: read the IP, then instead of `loadcd_boot`, copy the IP header
fields, start the read of file 2 and enter the BIOS at `0x18d2`, past its checks.
Before that it changes the IP's security code in RAM: the literal at `0x06002270`
points to `read_1st`, and `0x0600220c` becomes a nop. `read_1st` runs the BIOS's
first-read step, then sets `0x06000358` to `bup_init`. So our code runs after the
BIOS's initialisation and before the game. The security code is the same on every
disc, so these addresses don't depend on the game.

Results, console memory filled to 16 free blocks:

| Run | Result |
|---|---|
| Dragon Force USA, BIOS boot (US BIOS) | The game's "not enough free backup RAM" screen |
| Dragon Force USA, this boot (US BIOS) | No warning; New Game, country select, story scenes |
| Dragon Force USA, this boot (JP 1.01 BIOS) | Reaches the intro at 70 s, no warning seen |
| OutRun, Amagi Shien, Batsugun, Sol Divide, Battle Garegga, Virtua Cop (JP BIOS) | All reach intro or title by 70 s, and all use the emulated memory |
| Batsugun, second boot with the first run's memory image loaded | Not reformatted, its save kept. 3 bytes differ, not explained |

Later reruns of `saturn/savemem.c` gave the same: Dragon Force reached its Bestow Awards screen without writing a save, and OutRun, Amagi Shien, Batsugun and Battle Garegga wrote theirs. The test cartridge keeps its image at `0x22810000`, because `0x22200000` is ROM in Mednafen's Action Replay cartridge.

Not shown: Dragon Force writing a save (the run stopped in the story scenes),
a console (only OutRun, Japan, with system memory, as in the status line), BIOS 1.00 (SAROO uses `0x18d2` for every version,
unchecked), and ssfirm in cart SDRAM. The MCU side now exists
(`mcu/savemem.c`: `SS_SAVE.BIN` loading and `MC_SV_FLUSH`) and is tested in
`fwtest`, not on hardware. SAROO's A-bus timing after the BIOS's clock change
(`0x060006b8`) and its VDP1 clear are in `saturn/savemem.c`; the test cartridge
(`bupboot.c`) still skips both. A BIOS whose word at `0x06000288` isn't `0x18a8`
(1.03) is refused, not booted this way. This boot skips the BIOS's disc checks,
including the area check.

## What would need testing on hardware, if it is ever built

- The hook installs, a game calls BUP_Init, and the Memory Manager-style
  listing shows the SD saves; the game saves, resets and keeps the save.
- The save appears as `/SAROO/BACKUP/<product id>/NAME.BUP` and a PC tool reads it.
- A game with `backup = sd` and no explicit cart, or `rom:`, is left alone and
  says so in the log.
- CS0 speed: the library reads the card from cart SDRAM instead of the cart's
  SRAM; unmeasured.

## Tests in this repo

```
make -C firmware/saturn/test bupsd_test.bin bupsd_boot.bin
emu/mednafen/build.sh                       # ssrun, with --dump and --load
emu/.venv/bin/python emu/bupsd_redirect.py  # the library redirect
# the vector over time, on a real disc (the card goes in the SAROO RAM window):
emu/mednafen/ssrun --backend saroo --cue "Game.cue" --region na --cart ar4mp \
  --cart-rom firmware/saturn/test/bupsd_boot.bin --seconds 16 --out /tmp/b \
  --dump 0x06000358:4:/tmp/vec     # 14, 16: the hook; 18, 22, 40: the BIOS's
```

The AR4MP cartridge keeps its RAM between runs in the `--out` folder, so a test
cartridge that is rebuilt needs a fresh folder.
