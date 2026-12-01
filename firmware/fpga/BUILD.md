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

Both builds give the same 4 critical warnings: 332168, no clock
uncertainty assignment. These come from the stock SDC, which doesn't call
`derive_clock_uncertainty`.

The SDC only constrains the internal clocks. SDRAM and A-bus pin timing
isn't constrained, the same as stock (DESIGN.md section 6).
