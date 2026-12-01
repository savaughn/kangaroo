# Building the bitstreams

Toolchain: **Quartus Prime Lite 25.1std.0 Build 1129** (10/21/2025) on the
Linux PC (Ubuntu 22.04), installed in
`~/intelFPGA_lite/25.1std`. Setup is in `LINUX_SETUP.md`. The stock project
was last saved with Quartus 14.1.1 and opens and builds unchanged in 25.1.

From the Mac:

```bash
cd firmware/fpga && LINUX=user@linux-host.local build/remote_build.sh stock rtl
```

This copies `stock/` and `rtl/` to `~/saroo-fpga/` on the Linux PC,
compiles both, and copies the results into `out/<stock|rtl>/`. `out/` and
`build/*.summary.txt` are build output and are not kept in the repository:

- `SSMaster.rbf`: the SD-card update file
- `SSMaster.sof`, `ssmaster.jic`: for JTAG (`make_jic.tcl` builds the
  `.jic`)
- `SSMaster.fit.summary`, `SSMaster.sta.summary`, `SSMaster.sta.rpt`
- `build_version.txt`

On the Linux PC itself: `sh build/quartus_build.sh rtl`. Each compile
takes about 40 s. `quartus_sta -t ../build/paths.tcl`, run in a project
directory, lists the 30 worst setup paths.

## Results (2026-10-31)

| | stock (`SAROO/FPGA` source) | new (`rtl/`) | shipped v0.9 `.rbf` |
|---|---|---|---|
| Logic elements | 1 477 / 6 272 (24%) | 2 350 / 6 272 (37%) | |
| Registers | 825 | about 1 200 | |
| Worst setup slack, 100 MHz (slow 85 °C) | +0.508 ns | +0.393 ns | |
| Worst hold slack | +0.452 ns | +0.433 ns | |
| Setup slack, slow 0 °C / fast 0 °C | | +0.967 / +5.659 ns | |
| `.rbf` size | 121 897 | 130 575 | 122 527 |
| `.rbf` MD5 | `02138ece…` | `2647e09b…` | `1ff99c0e…` |

All three `.rbf` files are compressed and share the same header. The stock
rebuild is not bit-identical to the shipped file: different Quartus
version, different fit. On the console it behaves the same (test 0 in
`TESTPLAN.md`, passed 2026-10-31), and the new `.rbf` passed tests 1
and 2.

## Results (2026-11-30): late write sampling

`rtl/` with the write data sampled late (`WTRACK` in `cachebus.v`,
DESIGN.md section 3.4), against the build before it:

| | 2 November build (`ale_hold`, on the cart) | 30 November build |
|---|---|---|
| Logic elements | 2 405 / 6 272 (38%) | 2 464 / 6 272 (39%) |
| Registers | 1 330 | 1 376 |
| Worst setup slack, 100 MHz (slow 85 °C) | +0.200 ns | +0.149 ns |
| Worst hold slack (slow 85 °C) | +0.432 ns | +0.431 ns |
| Setup slack, slow 0 °C / fast 0 °C | +0.731 / +5.445 ns | +0.822 / +5.562 ns |
| Hold slack, fast 0 °C | +0.159 ns | +0.160 ns |
| `.rbf` size | 131 321 | 131 906 |
| `.rbf` MD5 | `a17526fb…` | `e02755ec…` |

- Timing is met in every corner. Setup slack is 0.05 ns lower.
- The 30 November build has **not been flashed**. `out/rtl/` holds it
  now; the 2 November outputs were copied to `out/rtl_before_wtrack/`
  first.
- In this fit the two paths into the `ST_WAIT` gate differ by 1.5 ns
  (`ale_ack` 5.665 ns, bus B's `nwait` 7.162 ns, slow 85 °C). A skew of
  that size is what corrupted SDRAM with the `8e4e34d` bitstream. The
  `ale_hold` mask added after that covers it, but the MCU-side SDRAM test
  (`BOOT_DIAG`) is still the first thing to run if this build goes on the
  cart.

Both builds give the same 4 critical warnings: 332168, no clock
uncertainty assignment. These come from the stock SDC, which doesn't call
`derive_clock_uncertainty`.

The SDC only constrains the internal clocks. SDRAM and A-bus pin timing
isn't constrained, the same as stock (DESIGN.md section 6).
