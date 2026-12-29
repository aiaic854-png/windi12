#!/usr/bin/env python3
"""Packs a folder into the start-up archive of the live system.

usage: mkinitrd.py FOLDER OUT [SPEC]

The archive is a "newc" cpio in LZ4 compressed pieces (see unpack_initrd in fs/tmpfs.c).
SPEC holds lines "path mode uid gid" for files that need something other than what the
folder says; everything else belongs to root."""
import ctypes
import ctypes.util
import os
import stat
import struct
import sys

lib = ctypes.CDLL(ctypes.util.find_library('lz4') or 'liblz4.so.1')
PIECE = 1 << 20


def pack(raw):
    out = ctypes.create_string_buffer(lib.LZ4_compressBound(len(raw)))
    n = lib.LZ4_compress_HC(bytes(raw), out, len(raw), len(out), 9)
    data = out.raw[:n] if 0 < n < len(raw) else bytes(raw)
    return b'WNDC' + struct.pack('<II', len(data), len(raw)) + data + b'\0' * (-len(data) % 4)


def main(root, target, spec=None):
    special = {}
    if spec:
        for line in open(spec):
            line = line.split('#')[0].split()
            if line:
                special[line[0]] = (int(line[1], 8), int(line[2]), int(line[3]))
    paths = ['.']
    for d, dirs, files in os.walk(root):
        dirs.sort()
        paths += [os.path.relpath(os.path.join(d, n), root) for n in sorted(dirs + files)]
    paths = sorted(set(paths), key=lambda p: (p != '.', p))
    buf, total = bytearray(), 0
    with open(target, 'wb') as out:
        def feed(b):
            nonlocal buf, total
            buf += b
            total += len(b)
            while len(buf) >= PIECE:
                out.write(pack(buf[:PIECE]))
                buf = buf[PIECE:]

        def entry(name, ino, mode, uid, gid, nlink, mtime, data, rdev=0):
            n = name.encode() + b'\0'
            head = b'070701' + b''.join(b'%08X' % v for v in (ino, mode, uid, gid, nlink, mtime, len(data), 0, 0, os.major(rdev), os.minor(rdev), len(n), 0))
            feed(head + n + b'\0' * (-(110 + len(n)) % 4))
            feed(data)
            feed(b'\0' * (-len(data) % 4))

        seen, inos = {}, {}
        for p in paths:
            full = os.path.join(root, p)
            st = os.lstat(full)
            mode, uid, gid = st.st_mode, 0, 0
            if p in special:
                mode, uid, gid = stat.S_IFMT(mode) | special[p][0], special[p][1], special[p][2]
            ino = inos.setdefault((st.st_dev, st.st_ino), len(inos) + 1)
            data = b''
            if stat.S_ISLNK(mode):
                data = os.readlink(full).encode()
            elif stat.S_ISREG(mode) and ino not in seen:
                data = open(full, 'rb').read()
                seen[ino] = p
            entry(p, ino, mode, uid, gid, st.st_nlink if stat.S_ISREG(mode) else 1, int(st.st_mtime), data)
        entry('TRAILER!!!', 0, 0, 0, 0, 1, 0, b'')
        if buf:
            out.write(pack(buf))
    print(f'{len(paths)} files, {total >> 10} KB, packed {os.path.getsize(target) >> 10} KB')


main(*sys.argv[1:])
