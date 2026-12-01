# FPGA Phase 1: an SDRAM scheduler that needs no ASR patches

This replaces `memhub.v`, `tsdram.v`, `cacheblk.v` and `cachebus.v` from
`SAROO/FPGA` (V12). The top level `SSMaster.v` changes in three places
only. Everything is under `firmware/fpga/`:

| Path | What |
|---|---|
| `rtl/` | Quartus project with the new RTL (a copy of `SAROO/FPGA`; the four files above replaced, `SSMaster.v` patched) |
| `stock/` | Untouched copy of `SAROO/FPGA`, for the baseline build |
| `sim/` | SDRAM model, testbench, `run.sh` |
| `build/` | Linux build script and the Mac-side driver |
| `LINUX_SETUP.md` | SSH and Quartus Prime Lite on the Linux machine |
| `BUILD.md` | How to build, toolchain version, fit and timing results |
| `out/` | Built bitstreams and reports (`stock/`, `rtl/`) |
| `TESTPLAN.md` | Flashing and hardware tests |

## 1. What goes wrong today

Games that use the RAM cart write `0x23301ff0` to the SCU's ASR0. For
CS0 that means 3 wait states, external wait **off** (A0EWT=0) and a
precharge cycle after reads (A0RPC=1). SAROO's menu sets `0x38803880`
(8 waits, external wait on) and patches the game's write out. With
external wait off, the SCU ignores `SS_WAIT` and takes the data when CS
rises, about 4 A-bus clocks (140 ns) after CS falls.

The stock path from CS falling to data on the bus:

1. Three CS synchronisers. `ss_rd_start` arrives 20–30 ns after CS.
2. `cachebus` registers a request (1 clock). `memhub` latches it (1 clock).
   `tsdram` leaves IDLE (1 clock).
3. ACT, then READ with auto precharge. Every access opens and closes a row.
4. The burst always starts at word 0 of the 8-byte line. The wanted word
   arrives 0–3 clocks later, then needs one more clock to get into `rdata`.
5. `memhub` runs one command to completion. A Saturn request waits behind
   whatever STM32 command is in progress (ACT, burst and precharge are
   9–10 clocks), and behind a refresh (`tRFC` plus the wait states, about
   10 clocks) that fires on a fixed counter.

In simulation (section 5) the stock design misses the 3-wait deadline on
about a third of Saturn reads with nothing else going on. That rises to
about half when the STM32 is busy. Even at 8 waits (SAROO's own ASR0
value with external wait off), a few reads still miss: the worst stock
read takes 302 ns.

The stock cache has a second, unrelated bug. It shows up as stale data,
not late data:

- A write from one bus updates the other bus's cached line when the
  write is *posted*, not when it reaches SDRAM.
- Suppose the other bus is filling that line at that moment, from a READ
  that went to SDRAM before the write. The fill then overwrites the
  updated word with the old SDRAM value.
- From then on, every cache hit on that word returns the old value, until
  the line is evicted.

The testbench reproduces this on stock with a 547 ns window, where timing
can't be the cause. The trace in section 5 shows the sequence. Two more
stock cache faults:

- A fill word that arrives in the same clock as a cross-update is
  dropped, but still marked valid.
- A hit is taken on the line address alone, without the word's valid
  bit.

All three fit issue #341 (CRC errors after hours of file loads). They
are the first thing to check against the #341 test ROM.

## 2. The A-bus timing model

These numbers set the deadline. Each one is an assumption until it is
measured on the console (TESTPLAN.md, test 3). The games in section 5.1
run, which they wouldn't if these were far off, but that isn't a
measurement:

| Quantity | Value | Source |
|---|---|---|
| A-bus clock | 28.636 MHz (34.92 ns); 26.846 MHz in 352 mode | SAROO tech notes ("28 MHz, about 36 ns") |
| CS low on a read | NW+1 clocks, data taken at the CS rise | SCU manual wait-count tables; our assumption for the sampling point |
| RD before CS | 1 clock | SAROO tech notes ("RD: one cycle before CS") |
| CS high between cycles | ≥1 clock (2 with A0RPC=1) | SCU manual, precharge insertion bits |
| FPGA clock-to-pad + data buffer + SCU setup | 12 ns | estimate |

With NW=3, the data has to be in `rdata` 127.7 ns after CS falls (at
26.8 MHz, 137 ns).

When the Saturn's write data is valid on the cart side of the bus is not
in any of these sources. The only measurement is from someone else's
console (the hardware log in tpunix/SAROO pull request 387,
`FPGA/ABUS_EXP_NOTES.md`):

- A design that took the write data 40–50 ns after CS fell stored bit 13
  wrong a few times per 4 MB write test, at SAROO's own ASR0 as well as
  Sega's. With the data taken about 40 ns later it stored none wrong in
  163 runs.
- Its read path failed on that console when its simulated worst case was
  130 ns after CS, and passed at 110 ns. Ours is 105 ns.

Section 3.4 takes the write data late for that reason. None of this is
measured on our console (TESTPLAN.md, test 7).

## 3. Design

### 3.1 Bus A gets the SDRAM in the clock it asks

- `cachebus` (`POSTED=1` for bus A) gives `tsdram` a combinational request
  (`miss_now`) in the clock `ss_rd_start` is seen. `tsdram` chooses its
  next command from that request and registers it the same clock. There
  is no request manager in between any more.
- Whenever bus A has a request, nothing else is issued, not even to other
  banks.
- Reads are BL4 starting at the requested word. The burst is sequential,
  so it wraps inside the 8-byte line.
- The first word goes straight into `rdata` in the clock it is captured
  (fill bypass). Capture alignment is the stock one: the first word is
  sampled three clocks after the clock that registers READ. The board's
  SDRAM timing is tuned to that, and the SDC doesn't constrain it, so it
  must not change.

### 3.2 Rows stay open; commands are chosen from bank state

- `tsdram` keeps, per bank: open/row, and clocks since ACT, PRE and WRITE.
  Globally it keeps clocks since READ, ACT and REF. Each clock, for the
  requester it serves, it picks one step:
  - row hit: READ or WRITE;
  - another row open: PRE;
  - bank idle: ACT.

  Each step is issued only when tRCD, tRP, tRAS, tRC, tRRD, tWR, tRFC and
  the DQ turnaround allow it.
- No auto precharge. A Saturn row stays open, so sequential reads cost
  READ plus CAS latency only.
- The cost of open rows is a PRE when the next Saturn read is in another
  row of the same bank. The worst case is still inside the window
  (section 4), so rows stay open.

### 3.3 The STM32 and refresh go only where they can't hurt bus A

- `guard_ok` is true when RD and CS have both been high through the
  synchronisers. RD falls one A-bus clock before CS, so the next
  `ss_rd_start` is at least five clocks away.
- Each STM32 step (PRE, ACT, READ or WRITE) and each refresh step (PRE-all,
  REF) is issued only while `guard_ok` is true. So any step is at least
  five clocks old when a Saturn request arrives, and its timing has
  mostly run out by the time the request needs the bank. Section 4 has
  the worst cases.
- `memhub` also has a second guard window, the first `G_WIN` clocks after
  CS rises. It is off by default (`G_WIN=0`). It is only safe if the SCU
  always leaves 2 clocks between cycles, and section 5 shows misses when
  it leaves only 1.
- Refresh is owed every `reg_sdram[9:0]` clocks (781, as stock). Owed
  refreshes run under the guard: as a batch when the STM32 is idle, or
  ahead of the STM32 from 4 owed.
- At 7 owed (JEDEC allows 8 postponed), refresh runs without the guard
  and the forced-refresh counter goes up. In simulation the debt never
  went above 2.
- `ext_refresh` (the SCU's FC1 refresh slot) is no longer used. The owed
  count covers it, and the stock counter, which reloads on each refresh,
  ran about 1% slower than the 7.81 µs average.

### 3.4 Saturn writes are posted, and their data is taken late

- `ss_wr_start` fires 30–40 ns after CS falls. Bus A takes the address
  and the byte strobes in that clock.
- The data is sampled again in each of the next 4 clocks (`WTRACK` in
  `cachebus.v`) while CS is low. The word written is the one on the bus
  80–90 ns after CS falls. If CS rises first, it is the last sample
  before the rise.
- The first version of this design took the data in the `ss_wr_start`
  clock, 40–50 ns after CS falls. Section 2 has the report that this is
  too early for at least one console.
- Stock latched `SS_DATA` when `memhub` reached IDLE. That is later than
  40–50 ns, but it could also be after the Saturn had ended the cycle.
- The clock after the last sample, the write goes into a 2-entry buffer
  and into bus A's own cache line. That is 90–100 ns after CS falls, or
  within 20 ns of CS rising in a shorter cycle.
- A Saturn read waits for the buffer to drain, so it sees its own writes.
  The next access can't start sooner than one A-bus clock after CS rises,
  so the write is in the buffer before anything can overtake it. Bus A has
  priority, so the buffer is empty again before the next write arrives.
- Writes to the SAROO and CD-block registers are still latched in the
  `ss_wr_start` clock, as stock does.

### 3.5 Cache coherence (`cacheblk.v`)

- The other bus's write is applied when `tsdram` issues the WRITE
  (`wr_done`). A WRITE waits until every earlier read burst has left DQ
  (READ to WRITE ≥ 7 clocks), so no fill can overwrite it with older data.
- Bytes written while their word is unfilled are marked `keep`, and the
  fill leaves them alone. Fill and update logic are per byte, so neither
  drops the other.
- A hit needs the word's valid bit. A read of a line that is still
  filling waits for the word instead of taking what is there.
- `line_ok`: the stock reset tag `0x555555` was a real address
  (0x2aaaaa8) that hit garbage.
- A new miss waits until the previous fill has finished. Without this, the
  STM32, which comes back within a few clocks, could get the tail of the
  old burst in its new line.

### 3.6 Meeting 100 MHz

The first build missed setup by 4.7 ns. The fixes, none of which change
the Saturn's latency:

- **Bus B is one clock behind.** Bus B's next step is worked out from this
  clock's bank state into registers (`bq_*`) and issued in the next
  clock. It is issued only if no command went out in between, so the bank
  state is unchanged and the timing counters have only moved forward.
  Bus B's address is also registered once more before the decode. Bus B
  has no deadline, so this costs it 2 clocks per step.
- **Bus A's address decode is registered one clock ahead.** The Saturn
  address is stable for several clocks before `ss_rd_start`, so the
  registered bank/row/column is ready in the clock the request appears.
  It can be stale only when the write buffer's head changes, which
  `cachebus` flags (`req_new`). Bus A then waits one clock.
- **`st_reg_sdram` is a false path** (`SSMaster.sdc`). It selects the
  address map, is written once at start-up, and later writes (SPI-flash
  bit-banging through the same register) write the same value back.

Result: +0.393 ns setup and +0.433 ns hold in the slow 85 °C corner
(stock: +0.508 / +0.452). See `BUILD.md`.

### 3.7 Diagnostics

STM32 FPGA register `0x2e` (previously unused, reads `0xffff` on stock):

- high byte: the number of Saturn reads not ready within 10 clocks of
  `ss_rd_start`, plus reads and writes that came while bus A was still
  busy;
- low byte: refreshes that ran without the guard.

Both saturate at 255 and clear on FPGA reset. On hardware they show
directly whether the timing assumptions in section 2 hold. Any non-zero
high byte in an ASR-patched game is a fault. The version register stays
at `0x1206`, so existing firmware sees no difference.

The two debug LEDs are active low. LED1 follows `SS_CTRL` bit 8
(`SAROO_LED`) and LED0 follows bit 9 (`SAROO_LED0`); a set bit turns its LED
off. The menu's cart LED switch sets both bits together (`SAROO_LEDS`).

## 4. Worst case, in clocks

From R0 (the clock `ss_rd_start` is seen), with tRCD = tRP = 2,
tRAS = 5, tRC = 7 and CL = 2 (capture 3 clocks after READ):

| Case | READ issued | `rdata` | ns after CS fall (sync 20–30 ns) |
|---|---|---|---|
| Hit in bus A's cache | – | R0+1 | ≤ 40 |
| Row hit | R0 | R0+3 | ≤ 60 |
| Bank idle | R0+2 | R0+5 | ≤ 80 |
| Row conflict | R0+4 | R0+7 | ≤ 100 |
| Row conflict behind an STM32 burst | R0+5 | R0+8 | ≤ 110 |

The deadline is about R0+9.7 at 28.6 MHz. The simulation's worst Saturn
read was 105 ns after CS against 127.7 ns, so 22.6 ns of slack.

## 5. Verification

`sim/run.sh [stock|new] <seed> <ops> [-D...]` uses Icarus Verilog
(`brew install icarus-verilog`). The testbench is `sim/tb_hub.v`:

- **Saturn side.** It drives the A-bus at pin level through the same
  synchronisers as `SSMaster.v`, with the A-bus clock asynchronous to
  mclk.
  - 70% reads, 40% of them sequential, with no idle time in 70% of gaps.
  - Back-to-back reads keep RD low.
  - Byte and word writes.
- **STM32 side.** It runs continuous random reads and writes into other
  rows of the same banks.
- **Phases:**
  1. Saturn alone.
  2. Saturn against the STM32.
  3. Both buses writing lines the other is reading.
  4. STM32 alone (refresh batching).
- **Write data.** The bus holds the complement of the new word, so every
  bit has to change, until `WDATA_DELAY_NS` after CS falls (default: one
  A-bus clock). `WR_TIGHT` drops the precharge clock after a write, and
  `NWW_` gives writes their own wait count.
- **Checks.** Every Saturn read is checked at the deadline and again at
  the CS rise. Every STM32 read is checked against a reference memory.
- **SDRAM model.** `sim/sdram_model.v` checks every command: bank state,
  tRCD, tRP, tRAS, tRC, tRRD, tWR and tRFC, DQ contention, and refresh
  debt (no more than 8 owed). It returns data with CL=2 and wrapping
  bursts.

Results from `sim/regress.sh` on the final, timing-closed RTL (logs in `sim/logs/regress_*.log`). No
run had an SDRAM protocol error.

| Run | Saturn reads | Missed or wrong | Worst CS→data / deadline | STM32 read errors |
|---|---|---|---|---|
| stock, NW=3 | 14 692 | 7 838 (53%) | 127.6 / 127.7 ns | 16 |
| stock, NW=8 | 9 821 | 12 | 296.5 / 302.3 ns | 0 |
| stock, NW=15 | 9 856 | 2 (stale cache, phase 3) | 318.5 / 546.7 ns | 1 |
| **new, NW=3, seeds 21–23** | 14 678–14 815 | **0** | 105.0 / 127.7 ns | 0 |
| **new, NW=3, 1-clock CS gap, seeds 11–12** | 14 752, 14 620 | **0** | 105.0 / 127.7 ns | 0 |
| **new, NW=3, 26.8 MHz** | 14 632 | **0** | 102.5 / 137.0 ns | 0 |
| **new, NW=8** | 9 747 | **0** | 105.0 / 302.3 ns | 0 |
| **new, NW=15** | 9 762 | **0** | 105.0 / 546.7 ns | 0 |
| **new, NW=3, write data valid 79.9 ns after CS** (seed 61; seed 62 at 26.8 MHz) | 14 613, 14 673 | **0** | 105.0 / 127.7 ns, 102.5 / 137.0 ns | 0 |
| **new, the same, no precharge clock after a write, 1-clock CS gap** (seed 63; seed 26 at 26.8 MHz) | 14 730, 14 716 | **0** | 105.0 / 127.7 ns, 102.8 / 137.0 ns | 0 |
| **new, write cycles of 70 ns** (CS low 2 clocks, data valid at 45 ns) | 14 692 | **0** | 105.1 / 127.7 ns | 0 |

The write-data runs are what the late sampling in section 3.4 is for.
With the data taken in the `ss_wr_start` clock, the design passed with
the data valid 34.9 ns after CS and stored wrong words from 40 ns (5
failures in 6 000 operations at 40 ns, 323 at 45 ns, seed 21). The backup
cart testbench (`tb_bk.v`) has the same delay on CS0 and CS1 writes and
passes at 79.9 ns (seeds 1 and 7).

Where it stops working (these define what hardware must confirm):

| Variation | Result |
|---|---|
| Write data valid 90 ns after CS | 439 of 9 769 reads wrong, and 376 STM32 reads: the last sample is 80–90 ns after CS |
| RD falls with CS instead of one clock before | 105 of 9 824 reads miss: the guard depends on the RD lead |
| `G_WIN=2` with a 1-clock CS gap | Passes seed 52, but only 2.7 ns of slack, and seed 11 had 3 misses. This is why `G_WIN` defaults to 0 |
| NW=2 (92.8 ns window) | 3 328 of 9 810 miss (the row conflicts). No game in the patch list uses NW<3 |

Cost to the STM32: in the testbench's back-to-back Saturn traffic, an
STM32 access can wait up to about 3.5 µs (about 340 clocks), against 34 on
stock. It waits only while the Saturn is reading the cart without a
break. With the A-bus quiet it waits at most 14 clocks.

Traced stock stale read (seed 1, NW=15, word 0x0f0066):

```
8992565 B write posts cross-update word 3 = 7417 (A line filling, valid 0000)
8992565 SDRAM READ for bus A          <- issued before the B write
8992615 A fill word 3 = 13bc          <- old SDRAM data overwrites 7417
8992665 SDRAM WRITE for bus B
8994995 SAT read 0f0066 -> 13bc       <- stale, and stays stale
```

### 5.1 On hardware (2026-10-31)

Japanese Saturn, Kangaroo firmware (no patch table). Both bitstreams were
flashed from SD; the procedure and the full results are in
`TESTPLAN.md`.

- The rebuilt stock bitstream behaves like the shipped one (test 0), so
  Quartus 25.1 and our build are sound.
- The new bitstream shows no regressions in the menu, OutRun (JP),
  Amagi Shien or 10 minutes of play (test 1).
- Six games that SAROO patches for ASR all run unpatched on the new
  bitstream. On stock, with the same card, firmware and config, five of
  them fail: four stop at their own "RAM cartridge not inserted
  correctly" screen and X-Men vs. Street Fighter corrupts its graphics
  and crashes at the menu. Fighters Megamix runs on both (test 2).

These runs were on the bitstream that took write data in the
`ss_wr_start` clock. The late sampling of section 3.4 is simulated and
built (BUILD.md, 2026-11-30), and has not been flashed.

This is consistent with the timing model in section 2, including the
one-clock RD lead the guard relies on, but it doesn't measure it. The
`0x2e` counter does (test 3); the MCU now logs it, and it hasn't been read
on hardware yet. The #341
coherence fixes are not tested on hardware yet (test 5).

## 6. Open items

- The A-bus numbers in section 2 are from tpunix's notes and the SCU
  manual text. The figures are images we haven't read. The six games in
  section 5.1 now pass, but only the `0x2e` counter, or a logic
  analyser, measures the margin.
- The late write sampling (section 3.4) builds and meets timing (+0.149 ns
  setup, BUILD.md), and has not run on the cart. When it does: the
  MCU-side SDRAM test first, then TESTPLAN.md test 7.
- Register writes are latched 40–50 ns after CS falls, as on stock. If
  test 7 shows wrong stored words on the old bitstream, they are exposed
  to the same late data line.
- SDRAM pin timing isn't constrained in `SSMaster.sdc`, stock or new.
  Keeping the stock capture alignment keeps the board behaviour, but a
  different fit could move it. If a build shows SDRAM errors that the
  stock `.rbf` doesn't, add `set_input_delay`/`set_output_delay` for the
  SDRAM pins, or lock the fit to stock's IO placement.
- `ext_refresh` is unused, and the SCU refresh slot is not taken as a
  hint.
- Flashing needs SAROO's own mcuapp for one boot, because only it has
  `fpga_update`. Porting that into the Kangaroo mcuapp (`firmware/mcu`)
  would remove the swap. The Start page's Update FPGA row calls
  `MC_FPGA_UPDATE` in the Kangaroo MCU; check that the call links and flashes
  before relying on it in place of the swap.
