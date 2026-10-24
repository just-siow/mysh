#!/usr/bin/env python3
"""Repeat terminal tests to exercise signal-delivery timing."""
import pathlib
import subprocess
import sys

root=pathlib.Path(__file__).resolve().parent.parent
count=int(sys.argv[1]) if len(sys.argv)>1 else 20
for iteration in range(count):
    p=subprocess.run([sys.executable,'tests/test_pty.py','./mysh'],cwd=root,
                     stdout=subprocess.PIPE,stderr=subprocess.STDOUT,text=True,timeout=60)
    if p.returncode:
        print(p.stdout);raise SystemExit(p.returncode)
    print(f'PTY pass {iteration+1}/{count}',flush=True)
