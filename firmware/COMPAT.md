# Compatibility: 50-game sample (emulator)

These results come from `emu/mednafen/batch.py sample50.txt`. Each game runs headless for 90 s, with Start pressed at 20, 35, 50, 65 and 80 s, once on our firmware and once on Mednafen's own CD block.

Our runs are 4.33 s behind stock throughout, because our disc authentication takes the real drive's 4.45 s and Mednafen's takes about 0.13 s. The batch shifts our presses and screenshots by 4.33 s to compensate. The full table is in `emu/mednafen/runs/sample50/summary.md`.

**Result (2026-10-31, clean run with the stop-to-STANDBY firmware): 48 pass, 2 live.**
- Every game that isn't `pass` is listed below with the reason.
- `emu/fwtest.py` passes, including the stop checks.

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

## Live: the same frames, then the gameplay plays out differently

In both games:
- Our run reached stock's last recognisable screen at the same aligned moment.
- It showed a frame with an identical CRC to stock's.
- Our picture kept changing after that.

After that point the fight or stage plays out differently. That is because the two CD blocks' timing differs by fractions of a second, which changes the game's random numbers and the AI. The CD command sequence stays the same.

| Game | Identical frame at | After that |
|---|---|---|
| Fighting Vipers (Japan) (Rev C) | 52 s (within the fight) | Player select, loading and the fight are within 0.7 s of stock; the rounds differ. |
| Kaitei Daisensou (Japan) | 59 s | The stage plays differently. |

## Terra Cresta 3D (Japan) (2M): passes with 1 s screenshots

Terra Cresta reaches the same stage 1, about 1.2 s after stock. With the default 3 s screenshots its moving 3D never landed on the same frame, so the list takes screenshots every second for this game (`every=1`). With those it passes on screenshot hashes alone, reaching stock screen 79 of 90. Why it runs 1.2 s behind:

- **Same commands:** both sides send the same play commands in the same order before the stage (`1080 09a1` … `1080 5350`). Each of ours goes out later, and the gap grows from 0.4 s to 1.2 s. The growth comes from seek and read time: ours follows the real drive (+2,000 sectors takes 619 ms), and Mednafen's seeks are shorter.
- **Same frames, later:** with screenshots every 0.1 s over 56–64 s, our frames match stock's at hash distances of 4–9, always 1.2 s later. For example, ours at 60.5 s matches stock at 59.3 s.
- **Not a firmware difference:** it is the real drive's timing, which the firmware keeps on purpose.

## What an emulator pass does not cover

**Cart RAM timing.** Mednafen's RAM cart ignores SCU A-bus (ASR) timing. In most of the SAROO patches in this sample, the game writes `0x23301ff0` to the A-bus timing register (ASR) and SAROO removes that write, because of the FPGA's SDRAM latency (DESIGN.md, layer 1). For these games, a pass here says nothing about hardware until the FPGA scheduler is done:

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
