# Kangaroo: patch-free firmware for the SAROO cartridge

*Carries your games to the Saturn without cutting them open.* Where SAROO
patches each game in memory to make it boot, Kangaroo makes the emulated CD
block behave like a real Saturn drive — true seek times, BUSY windows,
sector-rate streaming, 4.45 s authentication — so the games just run.

Replaces SAROO's two software parts and keeps its FPGA bitstream:

The SD card mounts at `/Volumes/saturnsd` on the Mac.

| File on the SD card | Built from | Size |
|---|---|---|
| `/SAROO/mcuapp.bin` | `mcu/` (STM32H750, arm-none-eabi-gcc) | 42 KB |
| `/SAROO/ssfirm.bin` | `saturn/` (SH-2, the sh-elf GCC 3.4.3 from `../toolchain`) | 484 KB (incl. CJK font) |

```bash
make -C mcu          # -> mcu/build/mcuapp.bin
make -C saturn       # -> saturn/ssfirm.bin
./install.sh         # copy to /Volumes/saturnsd, keeping SAROO's as *_saroo.bin
./install.sh --restore
```

`install.sh` ejects the card when it finishes, and so does `--restore`. With
`FPGA_RBF=/path/to/SSMaster.rbf` it also stages that bitstream as
`/SAROO/update/SSMaster.rbf`; nothing is staged without it. Flash it from the
Start page (Start > Update FPGA now), then power cycle.

## How a game boots

SAROO patches the BIOS's boot code and each game's memory (`game_patch.c`,
about 80 entries). This firmware does neither:

1. The menu (`ssfirm.bin`) asks the MCU for the image list and mounts the
   one you pick. The MCU reads the game's product ID from its IP header and
   picks the cartridge mode and timing from `saroocfg.txt`.
2. The MCU hides the cartridge's boot header (16 bytes at CS0) and puts its
   emulated CD block into its power-on state.
3. A 72-byte stub in work RAM sets the cartridge mode and issues SMPC
   SYSRES.
4. The stock BIOS finds no bootable cartridge and boots the "CD" the normal
   way: init, TOC, authentication (the MCU answers "Saturn disc"), IP.BIN,
   first-read file.
5. Once the BIOS reads past the IP area, the MCU puts the header back, so
   Reset returns to the menu.

**Translation pack check.** After `MC_MOUNT` the menu sends `MC_PACK` before it
blanks the screen, so the pack check (seconds for a large pack) runs under a
"Checking translation pack ..." line instead of a black screen. `MC_MOUNT`'s
reply has `MOUNT_PACK` (0x0800) when a pack file exists, and only then does the
menu show the line. `MC_PACK` is sent for every game, so the region arm still
runs. `MC_BOOT` loads the pack itself if `MC_PACK` did not run since the mount
(an older menu). With a saved choice of None, `MOUNT_PACK` is not set and no
pack is attempted. Not run on hardware.

**Translation pack choice (Z).** Z on a game row, in any view, opens a panel
with the image path, the product ID and version, and a list: **Automatic**
(today's search), **None**, and each pack that matches the game's disc: the
`.eng` next to the image and the files in `/SAROO/TRANS/`. Up and Down move,
A saves the highlighted choice and closes, B closes without saving. A `*` marks
the saved choice. At most 16 packs are listed; when more match, the panel says
"first 16 packs only". Z does nothing on the CD, last-game, boot-log and
category rows. The panel needs the new MCU (`MC_TPICK_LIST`, `MC_TPICK_SET`): an
older one answers -1 and the menu says it needs newer firmware. The choice is
in `/SAROO/trans.txt`, described in [TRANSLATION.md](TRANSLATION.md). Not run
on hardware.

**Booting through the cartridge (opt-in, `cart_boot = 1`).** The steps above
leave the Saturn's own CD drive powered and ticking for the whole game: the
BIOS's init after SYSRES turns it on again, and nothing turns it off. With
`cart_boot` the menu still mounts the game and resets, but the MCU keeps the
cartridge header visible (`MC_BOOT` with `BOOT_CART`), so the stock BIOS does
its full init and runs `ssfirm` again, as at power-on. The very first thing
`_main` does is `MC_HELLO`: the reply has `HELLO_GAME` (0x0002) if a game is
pending, with the game's cart mode in bits 12-13. The MCU reports it once (and
only within 30 s of `MC_BOOT`), so a later Reset shows the menu. The menu then
sends SMPC CDOFF, hands the CD-block registers to the FPGA, sets the game's
cart mode, waits for the emulated drive, authenticates, reads the IP and calls
the BIOS's `loadcd_boot` as for a foreign disc (above), but without the
area patch (the MCU already rewrites the IP it serves) and without turning
the real drive on. If that fails the menu starts normally and shows why.
The BIOS is handed a RAM cartridge in the 4 MB mode for the reset, as at
power-on, whatever the game's mode. Games with `cart = rom:...` (a ROM
cartridge replaces `ssfirm` at CS0) always use the SYSRES path above.
On hardware (2026-11-01), OutRun (Japan) boots this way and plays with CD
audio; the drive spins only for the BIOS's disc check after the reset, then
stays silent, and Reset returns to the menu. Other games are untested.

**Region-free.** The menu reads the console's area code from the SMPC and
passes it to the MCU (`MC_AREA`). If the disc's IP doesn't list that area,
the MCU rewrites the first area letter (IP+0x40) and the first area-symbol
entry (IP+0xe00) in the sectors it serves, so the stock BIOS accepts the
disc. Games that check the region themselves, or don't run at the
console's 50 or 60 Hz, aren't changed (Virtua Cop 2 (Japan) stays black on
a European console in Mednafen, by either path).

**Discs in the Saturn's own drive** (`saturn/cdboot.c`). At power-on (the
MCU's first `MC_HELLO` reply has `HELLO_COLD`), the menu checks the drive
first and boots a disc straight away; hold any button to get the menu
instead. After Reset the menu comes up, and "Boot the CD in the drive"
does the same thing. Holding exactly L and R when the menu starts boots the last game played (the first in
Recent) and skips the drive check; with Recent empty it comes up as usual. With
`autostart = last` (see `saroocfg.txt`) that happens by itself at power-on.

- A pressed Saturn disc for the console's area, or an audio CD, goes
  through the stock BIOS after SYSRES, as before.
- A foreign disc or a CD-R is booted from the menu without a reset. The
  menu reads the IP (FAD 150, 16 sectors), rewrites the area as above, puts
  the sectors back into the CD block (Put Sector Data) and calls the BIOS's
  own `loadcd_boot` through its vector at 0x06000288. The BIOS then reads
  the IP back, checks it and boots the disc normally. This is jhl's loader
  from Pseudo Saturn (CyberWarriorX). It needs no BIOS code addresses, only
  the "IP read" flag at 0x060003a0 (0x06000380 on BIOS 1.00; from SAROO).
  `MC_BOOT` gets `BOOT_LOADER`, so the MCU leaves the cart header visible
  and Reset returns to the menu.
- CD-Rs fail the CD block's authentication. If the plain authentication
  doesn't return 4, the menu runs the JHL auth hack (as SAROO's "run disc
  game" does), which makes the CD block report a data disc that the BIOS
  accepts.

SAROO instead runs its own copy of the BIOS's IP loader, which skips the
checks (`game_load.c`, "emulate 1A3C") and calls into BIOS code at fixed
addresses. `saturn/test/` builds `cdboot.c` into a test cartridge that
Mednafen runs as an Action Replay ROM against its own CD block (see
`emu/mednafen/README.md`). Japanese discs boot to their title screens on
US (BIOS 1.00a) and European consoles that way. The menu's handling
around the loader (auto-boot, button hold, the SYSRES split) has not been
run on hardware yet.

System-memory saves use console memory by default. Choose **Start → System
settings → System-memory saves** to use SD-backed emulated system memory for
SD images and physical discs. Backup-cartridge selection is independent
(`backup = cart`); it does not redirect games that only save to system memory.

## What is different from SAROO's MCU firmware

- **Drive timing**, fitted to a real drive (`tests/cdtiming`, run2).
  Play, seek and pause read BUSY for 20 ms, then SEEK. Seeks take 96 ms
  for 300 sectors, 619 ms for 2,000, about 0.7 s for a full outward seek
  and 1 s inward. From the first report after the command, the position
  is the seek target. Data arrives at 150 sectors/s (2x) or 75 (1x), with
  the position reading the last sector + 1. At the end of a range the
  status is BUSY, PEND comes 14 ms later, then PAUSE. A full buffer stops
  the pickup, which resumes after a rotational wait. SAROO returns data
  at up to 11,000 sectors/s and seeks instantly.
- **Authentication** takes 4.45 s like the real drive: CSCT at 127 ms,
  EFLS at the end, position fields reading ffff meanwhile.
- **CD audio position and PEND.** Each I2S buffer slot records its FAD. The
  drive reports the sector that is playing, and raises PEND once the last
  one has played. SAROO reported the queued sector and raised PEND about
  0.43 s early, which is what broke music transitions (issues #338, #357).
- **No per-game workarounds** in the command layer: no Steam-Heart,
  Galaxy Fight or Sangokushi special cases, and no `play_delay`,
  `pend_delay` or `sector_delay` knobs.
- Get-then-delete removes every sector asked for, as the real block does.
  End-transfer counts words using the FPGA's own read counter.
- Large images seek in constant time (FatFS fast seek). Games are listed in
  alphabetical order.

## Game list

The menu reads `/SAROO/ISO` in SAROO's layouts: `<Game>/x.cue`, a loose
`x.iso` or `x.cue`, and `<Category>/<Game>/x.cue`. Entries are shown as
"Category / Game" in All and sorted A–Z. The Categories tab uses the folder
names under `/SAROO/ISO`; games without a category folder appear as Unfiled.
A folder with several images (one per disc, or patched copies) lists each
under its file name. `.cue` is preferred over `.iso` when a folder has both.

Folder names that end in a dot (`NiGHTS into Dreams...`) can't be opened:
FatFS drops trailing dots from paths. Rename those two folders.

## saroocfg.txt

Sections are `[global]` and `[<product ID>]` (SAROO's `[T-18506G V1.300]`
form matches too). Keys this firmware does not know, such as SAROO's
`M_xxxx` memory patches, are ignored.

```ini
[global]
timing = real        ; real (default) or fast
log = 1              ; MCU UART log level 0-3
cart_boot = 0        ; 1: boot games through the cartridge so the CD drive stays off
autostart = off      ; last: at power-on, boot the last game played (see below)
backup = off         ; cart: give games an emulated backup cartridge saved to the SD card

[T-3101G]
cart = 1m            ; none, 1m, 4m (default), rom:/SAROO/ROM/file.bin
timing = fast
cart_boot = 1        ; overrides the global setting (0 or 1)

[T-18506G]
backup = cart        ; per-game override of the global setting (cart or off)
```

`cart_boot` is read per game, falling back to `[global]`, and defaults to 0.
It is ignored for `cart = rom:...`.

`backup` is read the same way and defaults to `off`, so nothing changes for a
card without it: a game that doesn't ask for the card gets the 4 MB RAM
cartridge as before. With `backup = cart` and no `cart =` line the game gets
the backup cartridge instead (cart mode 00 plus `SS_CTRL` bit 14). An explicit
`cart = 1m`, `4m` or `rom:` wins, the game has no card, and the log says
"backup: off (cart mode set)"; `cart = none` and `backup = cart` go together.
It needs the FPGA bitstream with the backup window: on the stock one (register
`0x30` reads `0xffff`) the setting is ignored, the game keeps its cart, and the
log says "backup: off (old FPGA)".

There is no `backup = sd`. Games in `1m`, `4m` or `rom:` mode keep the console's
own memory, unless the global SD system-memory setting is on (except `rom:` games)
("Emulated system memory" below).

## Saves on the SD card

Written and tested in the emulator only, with a bitstream that has not run on a
console (`fpga/SAVES.md`). A game with `backup = cart` and a compatible cart mode finds a 512 KB backup cartridge, which the stock BIOS's Memory Manager and `BUP_*` library use as
they would a real one. The MCU builds it when the game is mounted from
`/SAROO/BACKUP/<product id>/`: one `NAME.BUP` per save (the 64-byte header
PC tools use, then the data), the folder named by the game's product ID with
anything FAT dislikes turned into `_`. A game sees only its own folder. A
save's file name is its 11-character name (`NAME~1.BUP` if two names would
share a file, or if a file of that name is there and was left alone); a `.BUP`
whose name differs, that duplicates a name, or that doesn't parse is left alone
and not loaded, and never overwritten (UART log: "backup: X left alone").

When the Saturn writes the card the MCU notices, waits for 0.3 s without a
write (and for data sectors to stop streaming, since the SD card is also the
disc), and writes what changed: each new or changed save to `NAME.tmp`, then
`NAME.BUP` becomes `NAME.bak` and the `.tmp` becomes `NAME.BUP`. A save that
disappears from the card keeps its file as `NAME.bak`. `FLUSH.JNL` names the
save while its files are being swapped; a start-up or a mount that finds it
finishes or undoes that swap. The card is flushed at once on the menu return
(a Reset) and before the next game is mounted. **Saves written since the last
flush are lost if the console is powered off**: a game that saves and is then
switched off within about 0.3 s, or while a data stream defers the flush, can
lose that save; a Reset does not.

Safeguards: a folder that cannot be read at mount is read only for that session
(the game still has the card, nothing is written or removed); a card without
the format signature, or a save whose block chain doesn't make sense, is never
written or deleted over. The card holds at most 96 saves, and a save too large
for the free blocks is skipped. A raw card image export for emulators is not
written.

`autostart = last` boots the first game in Recent when the console is switched
on, in place of the drive check (a disc in the drive is not booted). The menu
says "Starting last game (hold a button for the menu)" for 2 seconds; holding
any button at power-on, or pressing one in that window, shows the menu instead.
Holding exactly L and R still boots the last game at once. A Reset never
autostarts: only the first `MC_HELLO` since power-on can carry `HELLO_AUTO`
(0x0008), so a game's own Reset shows the menu. With Recent empty the start-up
is the usual one. The last game can be an image or a `cart = rom:` entry; a
disc in the drive is never in Recent.

Boot-loop guard: when an autostart boot begins the MCU writes
`/SAROO/autostart.try`, and removes it at the first CD read at or past FAD 166
(the BIOS read past the IP, so it accepted the disc). If the next power-on finds
the file, the game never got that far: the MCU doesn't autostart, shows the menu,
removes the file and appends a line saying why to `fw_bootlog.txt` (a later
Reset rewrites that log). A game that crashes after FAD 166 is not detected;
hold a button at power-on. The card is read and written only when the setting
is on.

**Manage saves.** The Start page's **Manage saves** row gets console-memory
saves (the ones a game wrote to the Saturn's internal memory, with no
`backup = cart`) onto the SD card and back, for any game, including those in
`1m`, `4m` or `rom:` cart mode that [SD_SAVES.md](SD_SAVES.md) could not reach.
The menu shows what to do, then `MC_MANAGER` (0x0112) makes the MCU build the
card, exactly as for a game, from the fixed folder `/SAROO/BACKUP/CONSOLE/`
with no game mounted, and the menu resets the console with no disc, cart mode
`00` plus `SS_CTRL` bit 14. The BIOS then stops at its CD player screen, from
which you open the Memory Manager (Up, A, as on a console), copy saves between
System Memory and Cartridge Memory, and press Reset to return to the menu. The
Reset flushes the card and turns it off, as after a game. The load, the 0.3 s
flush, the journal and the left-alone rules are the game's; the files keep the
BIOS names (`NAME.BUP`), and a save you remove or format away is kept as
`NAME.bak`. A game's folder is unaffected, and so is Recent, autostart (no marker,
no HELLO_AUTO), the boot log rules and translation packs: nothing of this is a
game boot. **Wait a moment after a copy before switching off**: a power-off
within about 0.3 s loses an unflushed save, as for a game.

The drive: the console's own CD block is not consulted, because the FPGA
answers the CD-block registers for the whole session (the same as for a game),
and the MCU's emulated block has no disc. A disc in the tray is therefore not
booted and the screen doesn't mention it. Not tested on a console, and not run
in an emulator through the menu: only the MCU command is tested (`emu/fwtest.py`)
and the BIOS's behaviour on an audio disc in Mednafen with a card loaded from
this folder's saves. Whether the BIOS stops at its CD player when the emulated
block reports no disc, and whether the SMPC leaves the real drive spinning, have
not been seen on a console.

**Start → System settings → Physical-disc translations** toggles automatic
translation packs for the disc in the drive. The default is **On**. **Off**
skips matching-pack lookup and loading; SD-image translations keep their own
pack choices. The preference survives power cycles as the empty
`/SAROO/discpack.off` marker. System-memory routing works independently,
including SD saves on untranslated physical discs.

The cart LEDs are switched from **Start → System settings**. Their state is kept in
`/SAROO/leds.txt` (`on` or `off`), not in `saroocfg.txt`, so a power cycle
keeps the choice. A missing file means on.

## Emulated system memory

Choose **Start → System settings → System-memory saves** and press A to toggle:

- **Console memory** (default): the Saturn's internal memory.
- **SD card (emulated)**: system-memory calls use a 64 KB image in a game slot
  of `/SAROO/SS_SAVE.BIN`. The same product ID shares its slot between an SD
  image and the original physical disc. No translation pack is required.

The global choice survives power cycles as `/SAROO/sdsave.on` (an empty file
means SD; absent means console). The game panel reports this setting; the old
per-game `/SAROO/SDSAVE/` flags are no longer used. Switching destinations does
not copy existing saves. Use **Manage saves** to copy console saves when needed.

The existing save hook was tested in `fwtest` and Mednafen's BIOS, and on a
console with OutRun (Japan). The global setting and physical-disc integration
need hardware validation, including Sega Rally save/reload testing.

Device 0 is loaded into SDRAM at `0x200000` and flushed after each change
(`MC_SV_FLUSH`, 0x0114). The game waits for the MCU reply. The format is stock
SAROO's, matched on the first eight product-ID bytes. `MC_SYSTEM_SAVE` (0x0116)
sets or queries the global choice; `MC_DISC_SAVE` (0x0117) prepares a disc's
slot after boot cleanup, using the product ID from its IP.

The setting preserves cartridge modes. For SD images, device 1 remains the
separate emulated backup cart, controlled by `backup = cart` and FPGA support.
Physical-disc save routing changes device 0 only. RAM-cart games can
use SD system memory while retaining their RAM cart. `rom:` games keep console
memory because their ROM replaces the resident firmware. BIOS 1.03 cannot use
the save hook; the settings menu refuses to enable SD saves there.

Date functions and non-0 devices go through the BIOS's backup library. After
`BUP_Init`, the hook replaces the device-0 table entries. Physical discs boot
through `hook_boot` with both the save job and any selected translation job.
If a physical disc's SD slot cannot be mounted, boot reports an error. For SD
images, a malformed `SS_SAVE.BIN` is left alone and the existing fallback to
console memory remains (UART log).

Limits: a flush rewrites the game's 64 KB slot in place and is not atomic, so a
power cut during one can damage that game's slot only. Stock SAROO's 8 MB
`SS_MEMS.BIN` cart is not used, so saves on that cart aren't visible.

## Menu

The 320×240 screen keeps the title 16 pixels below the top edge and the
single row of controller hints 17 pixels above the bottom edge. Nine games
fit between the collection tabs and the footer. The hint labels are short:
**page**, **play/open**, **fast**, **favorite**, **menu**, and **back**. They
change with the current screen, so the category picker shows **open** and the
boot log shows **page** and **back**.

| Button | Action |
|---|---|
| A | boot with the configured timing |
| Start | open the Start page (build information, FPGA, MCU app and ssfirm updates, system settings, drive diagnostics, Manage saves); press Start again, or B, to close it |
| C | boot with fast loading (no seek or sector timing) |
| X | add or remove the selected game from Favorites |
| Z | open the selected game's panel: choose a translation pack and view the global save destination ("Emulated system memory" below) |
| L / R | switch All, Favorites, Recent, Categories |
| Left / Right | page within the current list |
| Up / Down | move through the list |
| B | return from a category or the boot log |

Favorites and the last 16 launched games persist in
`/SAROO/menu_collections.dat`, keyed by image path so adding a game does not
move existing favorites. Categories follow the SD card's category folders;
there is no automatic genre classification. The menu uses 16×16 controller
icons from ElvGames' *Controller Buttons 16x16 Pixelart* pack. Its missing C
button and Saturn L/R labels were drawn to match the supplied sprites.
Credit: ElvGames.

The Start page shows the menu, FPGA and MCU versions. **Update FPGA** (its row
says whether a file is staged in `/SAROO/update`) asks for a second A press,
then shows a "Don't turn off the console" modal while the MCU flashes the
bitstream. On success it asks for a power cycle; on failure it says no update
was written. **Update MCU app** and **Update ssfirm** do the same for
`/SAROO/update/mcuapp.bin` and `ssfirm.bin`, which replace the files the
bootloader and the MCU load from the card on every boot. The MCU checks the
staged file first and refuses a wrong size or header (the row says so), copies
and reads it back, keeps the old file as `mcuapp.bak` or `ssfirm.bak`, then
swaps the names; see [FIRMWARE_UPDATE.md](FIRMWARE_UPDATE.md) for the one
power-loss window and how to recover from it on a PC. Power cycle afterwards. **System settings** contains the saved system-memory
destination, physical-disc translation toggle and cart LED switch. **Drive diagnostics** (A) is the
first step toward ripping a disc ([RIP_TO_SD.md](RIP_TO_SD.md)): it times the mailbox
and a burst of 16-bit accesses to the cart SDRAM, reads the disc's TOC from the
real drive without resetting the console, shows the summary and has the MCU
append the full text (timings, each track's control/ADR and FAD) to
`/SAROO/fw_bootlog.txt`. It takes a few seconds, writes nothing else to the
card, and leaves the drive off as **Boot the CD in the drive** does. The next
boot's log, written when the menu starts after a game, replaces the file. It is
untested on hardware.

**Manage saves** (A, then A again on its screen; B cancels) opens the BIOS's
own Memory Manager over the SD-backed backup card for any game's saves, with no
patch and nothing resident: see "Manage saves" under "Saves on the SD card". It
needs the new bitstream and MCU app. On the stock bitstream the row says "needs
the new FPGA" and does nothing; on an old MCU, "needs newer firmware".

After the games, All lists **Boot the CD in the drive** (the FPGA hands the
bus back to the real CD block, then the console resets), then **Run last game:
<name>** while Recent is not empty (it boots the first game in Recent, as
holding L and R does; A and C both work, and X does nothing on it),
then **Last boot log**. The log lists the CD-block commands since the last boot (CR1–CR4,
then the response, and the HIRQ bits raised), with repeated status polls
folded into one line. The first 500 entries are kept and the rest is a
ring of the newest 1,800. A command that never finished shows as "...".
Lines starting `event ff..` come from the MCU: put results, buffer-full
stops, and a state snapshot once a second. In the snapshot, `event ff30 L F`
gives the new bitstream's A-bus counters from FPGA register `0x2e`: late reads
and forced refreshes (`ffff` on stock; see `fpga/TESTPLAN.md`, test 3). The same log is written to
`/SAROO/fw_bootlog.txt` when the menu starts. If a game doesn't boot, press Reset and photograph
this screen.

## Tested

In the emulator (`../emu`, `fwtest.py`), 83 checks pass:

- Menu: list (sorted), mount with per-game settings, boot handover, header
  hide and restore.
- The BIOS's command sequence: init, TOC, authentication, the 16-sector IP
  read (105 ms; a real 2x drive takes about 112).
- ISO9660 directories and file reads, across a multi-file cue.
- CD audio: SEEK first, then the reported FAD advances at 75/s and stays
  within 2 sectors of the one playing. PEND arrives 3,000 ms into a
  3,000 ms track.
- Seek timing, repeat play, buffer full and resume, put transfers, no FIFO
  overflow.
- Get data raises only DRDY; EHST comes at End Data Transfer; End Data
  Transfer with nothing active answers ffff. Pause reads BUSY, then PAUSE.
  Authentication timing (CSCT, EFLS, status 4). Stop (seek to 0): BUSY
  with position ff, then STANDBY; a pause from there seeks to 150.
- OutRun's pattern: puts of 20/20/20/10/64/29 sectors into partitions 3-8
  while the drive streams into partition 0, then partition 8 read back.

**Headless Saturn (`../emu/mednafen`):** 50 Japanese games, most of them
ones SAROO patches, run 90 s against Mednafen's own CD block. All 50 get as
far as stock. See `COMPAT.md`, which also lists the games whose patches are
about cart RAM timing, which the emulator can't test.

**On a Saturn (JP, 2026-10-31):** the menu lists and boots games, and
OutRun (JP) boots through the stock BIOS from the emulated CD block, with
no patches, and plays normally with CD audio. The first hardware run found
a bug the emulator test had missed: get-then-delete kept a sector the game
had read only partly, so OutRun's data came out shifted.
Amagi Shien (Japan) and Hissatsu Pachinko Collection (Japan), which SAROO
patches because they hang at the SEGA logo, boot unpatched. Like a real
drive, the status now reads BUSY for 20 ms after a pause instead of going
straight to PAUSE. The later drive
changes above (seek position, auth timing, end of range, report rate, stop) have
not been on hardware yet.

## Not covered (yet)

- Most ASR-patch games on hardware. The new bitstream (`fpga/`) runs the six
  tried so far; the rest of `PATCH_MATRIX.md` is untested, and stock SAROO
  bitstreams still fail these games.
- MPEG card commands (answered as "no card"), CD+G subcode (empty packs),
  modem games, and cheat or debugger hooks.
- Running the MCU app and ssfirm updates on hardware. They are written and
  tested in the emulator only ([FIRMWARE_UPDATE.md](FIRMWARE_UPDATE.md)).
  Nothing updates the MCU's flash or bootloader.
- Ripping a disc to the SD card. The plan, with open questions, is in
  [RIP_TO_SD.md](RIP_TO_SD.md); only the measuring step (Start page, Drive
  diagnostics) is written, and nothing in it is tested on
  hardware. The rest is on hold.
- Saves on the SD card: global system-memory routing is described above.
  The existing hook and backup cart have console evidence for OutRun (Japan)
  and Dragon Force (USA); the new global setting and physical-disc save path
  require console testing. Manage saves also needs console testing.
- `mcuapp.bin` is 64,116 of 65,536 bytes: 1,420 are left (see the rip
  note above).
