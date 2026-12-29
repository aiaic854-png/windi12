#!/usr/bin/env python3
"""Turns the output of nm into the table of function names that crash reports use."""
import sys
syms = sorted({(int(a, 16), n) for a, t, n in (l.split() for l in sys.stdin if len(l.split()) == 3) if t in 'tT' and not n.startswith('.')})
print('#include "types.h"\nstruct ksym { u64 addr; const char *name; };\nextern const struct ksym ksyms[];\nextern const u32 ksym_count;')
print('const struct ksym ksyms[] = {')
print(''.join(f'\t{{ {a:#x}, "{n}" }},\n' for a, n in syms) + '};')
print(f'const u32 ksym_count = {len(syms)};')
