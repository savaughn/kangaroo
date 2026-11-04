# Time played per game

Draft. Nothing here is implemented or tested. Code references were read on
branch `startup-last-game` on 2026-11-03, including uncommitted changes.

## Goal

The menu shows the total time played for each game, such as `Played 12h 34m`.
Totals live on the SD card, so they survive power-off and can be read on a PC.

## Constraints from the code

**Only the MCU can keep time during play.** None of our code runs on the Saturn
once a game starts. The MCU keeps running, and `now_us()` reads TIM2 at 1 MHz. That
counter wraps every 71.6 minutes, so the total has to be built from short deltas.
`main_task` already loops every 10 ms and can add them.

**Power-off is an ordinary way to stop playing.** The MCU gets no warning, so the
total can't wait for an end-of-game event. `MC_HELLO` only marks the end of a
session when the player presses Reset.

**The SD card is shared with the disc.** A write during a data read can delay
sectors. `bk_poll()` already holds its flushes while `drive_streaming()` is true.

**`mcuapp.bin` has little room.** It is 64,116 of 65,536 bytes, which leaves 1,420.
Saves take priority over this feature. My guess, not a measurement, is 600 to 900
bytes for the MCU code below, so measure after the first build. Drop the feature
if it takes room that saves need.

## Session rules

| Event | Action |
|---|---|
| `boot()` with a mounted image | Arm a session for `image_path` |
| First read at FAD 166 or later (`header_restore_hint()`) | Start the clock |
| Every 10 ms in `main_task` while running | Add the `now_us()` delta |
| Every 60 s while running, and not `drive_streaming()` | Write a checkpoint |
| `MC_HELLO` that doesn't return `HELLO_GAME` | Stop and merge into the totals |
| Cold `MC_HELLO` that finds a checkpoint | Merge it, because the last session ended at power-off |

The FAD 166 check is the one autostart already uses to tell that a game got past
its IP. A disc that fails before then records no time. The hint runs in the drive
thread, so it only sets a flag, as `auto_clear` does. `main_task` does the card
writes.

Real-disc boots and ROM cartridges are out of scope for the first version. A real
disc has no image path to use as a key, and a ROM cartridge never reads a disc
through this path. Manage saves mounts no disc, so it should never start the clock.
Confirm that in `fwtest`.

## Files on the card

`/SAROO/playtime.txt` holds the totals, one game per line:

```
45240 7 /SAROO/ISO/Metal Slug/Metal Slug.cue
```

The fields are seconds, plays and path. A session under 60 s adds its seconds but
not a play. The key is the same image path that `menu_collections.dat` stores.
Moving or renaming an image loses the link, but the line can be fixed by hand in a
text editor. The product ID would survive a rename, but finding it means reading
every game's IP during the scan.

Lines for games not in the current scan stay in the file, so taking a game off the
card and putting it back keeps its total.

`/SAROO/playtime.cur` holds the session in progress, as a fixed-size record with
the seconds and the path. Each checkpoint overwrites it in place. The file size
doesn't change, so each one writes the data sector and the directory entry and
leaves the FAT alone.

**Merge:** copy `playtime.txt` to `playtime.tmp` line by line, changing or adding
one line. Then replace the original, then delete `playtime.cur`. FatFS can't rename
over an existing file, so a cold hello also has to handle a `.tmp` left with no
original. `backup.c` already deals with stale `.tmp` files and can serve as the
model.

**Power cuts:**
- During a checkpoint: at worst that session's record is lost, and `playtime.txt`
  is not touched. A torn record must be rejected, so it needs a checksum or a
  length check.
- Between replacing the totals and deleting `playtime.cur`: that session counts
  twice. It takes a cut in a window of a few sector writes, and I'd accept it
  rather than add code.

**Loss and wear:** an unannounced power-off loses under 60 s, or more if a long
read has been holding back the checkpoint. 1,000 hours of play at 60 checkpoints
an hour and 2 sectors each comes to 120,000 sector writes, spread by the card's
wear levelling. The interval can go up if hardware shows stutter.

## Getting totals to the menu

After `MC_LIST`, the MCU reads `playtime.txt`, matches each line with
`game_by_path()`, and fills a table of `u32` seconds, one per game index. That is
2,048 bytes at `LIST_MAX` 512. `0x0a5000` is the proposed address, because no
define in `fw.h` or `main.h` uses it. The size of `SAVINFO_ADDR` at `0x0a4000`
still has to be checked. Saturn's copy is `0x220a5000`.

The match costs one path comparison per game for each line. Time it with the
107-game card, since the scan runs at every menu start.

## Where it shows

Open question. Options, cheapest first:

1. **A line in the Z modal (item 5).** It is already a per-game panel, and adds no
   clutter to the list. The player has to press Z to see it. This is my
   recommendation for the first version.
2. **The highlighted game's time on a line by the footer.** It is visible while
   browsing, but `draw_footer()` already holds the button hints, so it needs a
   layout check.
3. **A right-aligned column in Recent.** Row text is already truncated to fit, and
   this takes more width from it.

A "Most played" sort is out of scope for now. The table would support it later.

## Known inaccuracy

The total is time from first read to Reset or power-off, not time at the pad. A
console left on overnight at a title screen counts every hour. The MCU can't see
the controller, and disc activity doesn't separate the cases: attract modes read
the disc, and an RPG menu may not. The first version doesn't try to detect idle
time, and a wrong total can be fixed by editing the file.

A game that returns to the BIOS without a reset also keeps counting until the next
`MC_HELLO`, or until power-off.

## Test

`emu/fwtest.py`:
- Session rules: a failed boot records nothing, Reset merges, a checkpoint with no
  Reset merges at the next cold hello, and Manage saves records nothing.
- Power cuts at every sector write of a checkpoint and of a merge, as the backup
  tests do. Totals must stay readable, and may be off only by the one session.
- A 2-hour session across the TIM2 wrap, if the harness can advance the timer.

Hardware:
- Time a real session against a stopwatch.
- Play a game with FMV and one with CD audio, and listen and watch for stutter at
  the checkpoints. `drive_streaming()` covers `D_READ`, `D_DRAIN` and `D_ENDING`.
  Whether CD audio playback counts has not been traced, so a checkpoint could land
  during audio.
- Check the menu display. No menu screen has run in an emulator.
