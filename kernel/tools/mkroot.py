#!/usr/bin/env python3
"""Builds the file tree of the live system: mkroot.py WINDI_ROOT LIST OUT

Copies the listed programs out of a finished Windi system, together with every library they
need, and adds the few settings files that are different here."""
import os
import re
import shutil
import struct
import sys

src, listing, out = sys.argv[1:4]
LIBS = ['/usr/lib/x86_64-linux-gnu', '/usr/lib/x86_64-linux-gnu/systemd', '/usr/lib', '/usr/lib64']
done, missing = set(), []


def expand(p):
    m = re.search(r'\{([^{}]*)\}', p)
    return [q for part in m[1].split(',') for q in expand(p[:m.start()] + part + p[m.end():])] if m else [p]


def needed(path):
    """names of the shared libraries an ELF file asks for"""
    b = open(path, 'rb').read()
    if b[:5] != b'\x7fELF\x02':
        return []
    phoff, = struct.unpack_from('<Q', b, 32)
    n, = struct.unpack_from('<H', b, 56)
    loads, dyn, names = [], None, []
    for i in range(n):
        t, _, off, va, _, fs, ms, _ = struct.unpack_from('<IIQQQQQQ', b, phoff + i * 56)
        if t == 1:
            loads.append((va, off, fs))
        elif t == 2:
            dyn = off, fs
        elif t == 3:
            names.append(b[off:off + fs - 1].decode())
    if dyn:
        tags = [struct.unpack_from('<QQ', b, o) for o in range(dyn[0], dyn[0] + dyn[1], 16)]
        strtab = next(v for t, v in tags if t == 5)
        base = next(off + strtab - va for va, off, fs in loads if va <= strtab < va + fs)
        names += [b[base + v:b.index(b'\0', base + v)].decode() for t, v in tags if t == 1]
    return names


def resolve(p):
    """path inside the tree with links in the folders followed (/lib -> /usr/lib)"""
    parts, at = [x for x in p.split('/') if x], '/'
    for i, x in enumerate(parts):
        n = os.path.normpath(at + '/' + x)
        if i < len(parts) - 1 and os.path.islink(src + n):
            n = os.path.normpath(os.path.join(at, os.readlink(src + n)))
        at = n
    return at


def add(p):
    p = resolve(p)
    if p in done:
        return True
    s, d = src + p, out + p
    if not os.path.lexists(s):
        return False
    done.add(p)
    os.makedirs(os.path.dirname(d), exist_ok=True)
    if os.path.islink(s):
        t = os.readlink(s)
        os.symlink(t, d)
        add(os.path.join(os.path.dirname(p), t))
    elif os.path.isdir(s):
        os.makedirs(d, exist_ok=True)
        for n in sorted(os.listdir(s)):
            add(p + '/' + n)
    else:
        st = os.stat(s)
        twin = next((q for q in done if q != p and os.path.isfile(out + q) and not os.path.islink(src + q) and os.stat(src + q).st_ino == st.st_ino), None) if st.st_nlink > 1 else None
        if twin:
            os.link(out + twin, d)
        else:
            shutil.copy2(s, d)
        for lib in needed(s):
            if not (add(lib) if lib.startswith('/') else any(add(f'{f}/{lib}') for f in LIBS if os.path.lexists(f'{src}{f}/{lib}'))):
                missing.append(f'{p} needs {lib}')
    return True


for l in ('bin', 'sbin', 'lib', 'lib64'):
    os.makedirs(out, exist_ok=True)
    if os.path.islink(f'{src}/{l}'):
        os.symlink(os.readlink(f'{src}/{l}'), f'{out}/{l}')
for line in open(listing):
    line = line.split('#')[0].strip()
    for p in expand(line) if line else []:
        if not add(p):
            missing.append(p)
for f in ('dev', 'proc', 'sys', 'tmp', 'run', 'root', 'home', 'mnt', 'boot', 'var/log', 'var/tmp', 'usr/sbin', 'etc'):
    os.makedirs(f'{out}/{f}', exist_ok=True)
if not os.path.lexists(out + '/var/run'):
    os.symlink('/run', out + '/var/run')
for m in missing:
    print('not there:', m)
print(len(done), 'files')
