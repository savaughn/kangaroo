#!/usr/bin/env python3
"""Boot a SAROO mcuapp.bin in the emulator and print its console.

Usage: run.py MCUAPP.bin SD.img [--ms N] [--trace OUT.txt]
"""
import argparse
import time

from stm32h7 import Machine


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("app")
    ap.add_argument("sd")
    ap.add_argument("--ms", type=float, default=2000)
    ap.add_argument("--trace")
    a = ap.parse_args()

    m = Machine(a.app, a.sd)
    t0 = time.time()
    why = m.run(until_us=a.ms * 1000)
    print(m.console.decode("latin-1"))
    print(f"-- stopped: {why} at {m.us()/1000:.1f} ms virtual, "
          f"{time.time()-t0:.1f} s real, {len(m.trace)} peripheral accesses")
    if a.trace:
        with open(a.trace, "w") as f:
            for k, addr, size, v in m.trace:
                f.write(f"{k} {addr:08x} {size} {v:08x}\n")


if __name__ == "__main__":
    main()
