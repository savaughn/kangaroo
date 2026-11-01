# Compatibility: 50-game sample (emulator)

These results come from `emu/mednafen/batch.py sample50.txt`. Each game runs headless for 90 s, with Start pressed at 20, 35, 50, 65 and 80 s, once on our firmware and once on Mednafen's own CD block.

Our runs are 4.33 s behind stock throughout, because our disc authentication takes the real drive's 4.45 s and Mednafen's takes about 0.13 s. The batch shifts our presses and screenshots by 4.33 s to compensate. The full table is in `emu/mednafen/runs/sample50/summary.md`.

**Result (2026-10-31): all 50 pass.**
- Every game reaches a screen stock showed in the last third of its run, judged on screenshot hashes.
- `emu/fwtest.py` passes, including the stop checks.
- Four games needed a test-setup change, listed below with the reason.

## Fixed during the run

These games found differences that were fixed in `firmware/mcu`:

- **Virtua Cop 1/2, Fighters Megamix.**
  - Ours kept reporting the old position during a seek.
  - From the first report after a play or seek, it now reports the target, with the CD-ROM flag clear.
  - Backed by the real drive (`tests/cdtiming` run2, seek4) and by Mednafen's SeekStart.
- **Vampire Savior.** Fixed by the same change, together with the sector-rate status report (SCDQ), as Mednafen does it.
- **Cyberbots.** Its 8.5 KB cue sheet overflowed the cue buffer, which is now 28 KB.
- **Galaxy Fight.**
  - **The hang:** on Start, the game stops the disc with Seek to position 0 and waits for STANDBY. Ours paused instead, and the game hung on a black screen.
  - **The fix:** ours now reports BUSY with every position field `ff`, then STANDBY 34 ms later, as Mednafen does.
  - **Two smaller fixes, both Mednafen's behaviour:** a play from index 0 starts at index 1, and Init without the reset bit raises no HIRQ.
  - **Test setup:** the list moves Galaxy Fight's presses 0.5 s later (`press+0.5`) on both sides. Without that, the 20 s press lands 0.07 s before our run reaches the game's pad check, which stock has already reached because Mednafen's seeks are shorter. The intro is then skipped on one side and not the other.

## Games screenshotted every second (`every=1`)

The default screenshots come every 3 s. Three games run a little behind stock in moving scenes, so a 3 s sample never lands on the same frame on both sides. For these, the list takes a screenshot every second.

| Game | With 1 s screenshots | Why it runs behind |
|---|---|---|
| Terra Cresta 3D (Japan) (2M) | pass, stock screen 79/90 | 1.2 s behind in stage 1, from seek time (below) |
| Kaitei Daisensou (Japan) | pass, stock screen 74/90 | about one 3 s screenshot behind at the stage-1 briefing |
| Fighting Vipers (Japan) (Rev C) | pass, stock screen 61/90 | the fights play out differently from run to run (below) |

**Terra Cresta 3D.** It reaches the same stage 1, about 1.2 s after stock:
- **Same commands:** both sides send the same play commands in the same order before the stage (`1080 09a1` … `1080 5350`). Each of ours goes out later, and the gap grows from 0.4 s to 1.2 s. The growth comes from seek and read time: ours follows the real drive (+2,000 sectors takes 619 ms), and Mednafen's seeks are shorter.
- **Same frames, later:** with screenshots every 0.1 s over 56–64 s, our frames match stock's at hash distances of 4–9, always 1.2 s later. For example, ours at 60.5 s matches stock at 59.3 s.
- **Not a firmware difference:** it is the real drive's timing, which the firmware keeps on purpose.

**Fighting Vipers.**
- **On ours:** player select, loading and the start of the fight come within 0.7 s of stock, and an identical frame (same CRC) appears at 52 s. After that the CPU fight plays out differently.
- **Stock against itself:** two stock runs with the Start presses 50 ms apart diverge the same way. The 3 s judge calls that pair `behind` (stock screen 20/30), a worse verdict than ours got.
- **Conclusion:** the fight depends on input timing, so it can't serve as a progress marker at 3 s sampling.

## What an emulator pass does not cover

**Cart RAM timing.** Mednafen's RAM cart ignores SCU A-bus (ASR) timing. In most of the SAROO patches in this sample, the game writes `0x23301ff0` to the A-bus timing register (ASR) and SAROO removes that write, because of the FPGA's SDRAM latency (DESIGN.md, layer 1). For these games, a pass here says nothing about hardware. They need the new bitstream in `fpga/`, and only the six games in `fpga/TESTPLAN.md` have been run on it:

- Vampire Savior, Groove on Fight, Noel 3, Friends, D&D Collection, Astra Superstars
- Pocket Fighter, SF Zero 3, Metal Slug, KOF96/97, Samurai Spirits 3/4
- Real Bout, Real Bout Special, SRMP7, Waku Waku 7, Fighter's History, Final Fight Revenge
- X-Men vs SF, Marvel Super Heroes, MSH vs SF, Cyberbots, Pia Carrot 2
- Fighters Megamix, Fighting Vipers

**Other patch types:**
- **CD behaviour (tested here):**
  - Amagi Shien and Hissatsu Pachinko, both verified on hardware.
  - Terra Cresta 3D, Kaitei Daisensou.
  - Patch purpose unclear: Tamagotchi Park, Gotha, Manx TT, Vandal Hearts.
- **Game bugs, or hardware our cart lacks:**
  - Die Hard Trilogy writes to CS0.
  - Whizz and Z Gundam don't set up VDP1.
  - Habitat II and Dragon's Dream need a modem.
- **ROM cart:** Ultraman, run with `--cart none` on both sides.

`PATCH_MATRIX.md`, written by a separate session, covers every game SAROO patches.
