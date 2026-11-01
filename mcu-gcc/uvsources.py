#!/usr/bin/env python3
"""Print the C sources of one Keil target, relative to the project directory.

Usage: uvsources.py path/to/ssmaster.uvprojx App

The armcc startup .s is skipped; startup.c and vectors.c replace it.
"""
import sys
import xml.etree.ElementTree as ET
from pathlib import Path

proj, target = Path(sys.argv[1]), sys.argv[2]
root = ET.parse(proj).getroot()
for t in root.iter("Target"):
    if t.findtext("TargetName") != target:
        continue
    for f in t.iter("File"):
        path = f.findtext("FilePath").replace("\\", "/")
        if path.startswith("./"):
            path = path[2:]
        if path.endswith(".c"):
            print(proj.parent / path)
    break
else:
    sys.exit(f"target {target} not found in {proj}")
