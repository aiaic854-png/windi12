#!/usr/bin/env python3
"""Copies the Overview page of Task Manager without the gauge for the graphics chip.

usage: overview-page.py IN.page OUT.page
"""
import re, sys
text = open(sys.argv[1]).read()
blocks = re.split(r"(?m)^(?=\[)", text)
name = lambda b: b.split("\n", 1)[0]
gpu = next((re.match(r"\[(Face-\d+)\]", name(b)).group(1) for b in blocks if "gpu/all/usage" in b), None)
if not gpu: sys.exit("error: the Overview page of Task Manager has changed: no gauge for the graphics chip")
place = next(name(b) for b in blocks if re.search(rf"(?m)^face={gpu}$", b))
column, n = re.match(r"(.*)\[section-(\d+)\]$", place).groups()
gone = [place, f"{column}[section-{int(n) - 1}]"]        # the gauge and the empty strip in front of it
blocks = [b for b in blocks if not name(b).startswith(f"[{gpu}]") and name(b) not in gone]
open(sys.argv[2], "w").write("".join(blocks))
