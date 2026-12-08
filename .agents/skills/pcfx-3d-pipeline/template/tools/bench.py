#!/usr/bin/env python3
"""bench.py RAM.csv: fields per picture from pcfx-headless --ram-csv.

The CSV's two monitored words are g_fields (serviced by the field IRQ) and
g_rendered_frames (pictures completed), in that order. Counting starts at the
10th picture, so BIOS boot and start-up do not enter the rate."""
import csv
import sys

rows = [tuple(map(int, r)) for r in list(csv.reader(open(sys.argv[1])))[1:]]
start = [r for r in rows if r[2] >= 10]
if not start or rows[-1][2] <= start[0][2]:
    sys.exit("no pictures counted: did the program boot? (use --frames 2400 or more)")
f0, l = start[0], rows[-1]
fields, pics = l[1] - f0[1], l[2] - f0[2]
print(f"{pics} pictures in {fields} fields: {fields / pics:.2f} fields a picture, "
      f"{60.0 * pics / fields:.1f} pictures a second")
