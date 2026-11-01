# CD-block timing test

Runs the same CD-block command sequence against the Saturn's own CD drive
and against SAROO's emulation. Every command, response and register change
is logged with a timestamp. Both logs are saved to the SD card so they can be
compared on the Mac.

## What it measures

| Scenario | What |
|---|---|
| init | CD-block init to PAUSE |
| auth | Disc authentication result and time |
| toc | Track layout (used to choose seek targets) |
| latency | 256× Get Status: command to CMOK time |
| idle | 1 s of passive polling: how often the drive updates its status registers |
| seek1–4 | Seek to +2000 sectors, near the end, back to start, +300 sectors; status sequence and time to PAUSE |
| stream | Read 450 data sectors, draining each as it arrives: first-sector time, sectors/s, per-sector interval |
| buffull | Read 300 sectors without draining: when the buffer reports full |
| cdda | Play 300 sectors of the first audio track: time to PEND, FAD rate |

## Running it

1. **Disc image.** The SD card needs an image of the *same disc* you'll put
   in the drive. The test searches every category for the first image whose
   folder name contains `KEY` (any case, default `CDTEST`). If none matches,
   it uses the first image and marks the results as coming from a different
   disc. The analyzer also compares the two TOCs. A disc with audio tracks
   also covers the CDDA test.
2. **Build and copy the program**, setting `KEY` to part of the image's
   folder name:
   ```bash
   make -C tests/cdtiming KEY=OUTRUN
   ```
   Copy `tests/cdtiming/cdtiming.bin` to `/SAROO/BIN/` on the SD card.
3. Put the original disc in the Saturn's drive and close the lid.
4. Power on, open SAROO's 4th main-menu item, **Run binary file**
   (运行二进制文件), and pick `cdtiming.bin`.
5. Wait about a minute: real drive first, then SAROO. When it shows
   **Saved. Done - power off.**, switch off.
6. Put the SD card in the Mac and run:
   ```bash
   python3 tests/cdtiming/analyze.py /Volumes/<card name>
   ```
   For every event in one scenario from both logs:
   ```bash
   python3 tests/cdtiming/analyze.py /Volumes/<card name> --timeline seek2
   ```

The test writes `cdt_real.bin`, `cdt_saroo.bin` and `cdt_screen.txt` into
`/SAROO/` and changes nothing else on the card.

## Notes

- Timing uses the SH-2 free-running timer (~1.2 µs resolution), calibrated
  against SAROO's 1 MHz FPGA counter and VBlank.
- Command encodings follow SAROO's `Firm_Saturn/cdblock.c`. The display code
  and font come from SAROO's `conio.c` and `font_latin.h`.
- Log format: 1024-byte header (`Header` in `main.c`), then 16-byte
  big-endian `Event` records (`cdb.h`).
