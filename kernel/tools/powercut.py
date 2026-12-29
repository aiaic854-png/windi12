#!/usr/bin/env python3
"""What is left after a power cut? powercut.py DISK.img [seconds] [number of cuts] [qemu options]

DISK.img has Windi installed with then=/tests/power.sh, a script that writes, renames and
deletes files without a pause. The system runs in QEMU, which records every write and every
flush. Afterwards the disk is put together again as it would be after a power cut at many
different moments: everything up to the last flush is there, and of what was written after it
only a random part, because a disk may keep it back or change the order. For each of these

 - the journal is applied, and then the file system must be without any fault (e2fsck -fn)
 - each file that the script reported as safe must be complete (check sum)
 - safe files must not disappear again as time goes on
 - some of these disks are started with Windi, which has to repair and check them itself

CONTROL=1 pretends that flushing did nothing. Then there has to be damage, otherwise this
test would be worthless.
"""
import os, random, re, shutil, struct, subprocess, sys, tempfile, time

MAGIC = 0x6a736677736872
FLUSH, FUA, DISCARD, MARK = 1, 2, 4, 8


def entries(path):
    f = open(path, 'rb')
    magic, version, n, ss = struct.unpack('<QQQI', f.read(28))
    assert magic == MAGIC, 'not a log of writes'
    at = ss
    for _ in range(n):
        f.seek(at)
        sector, count, flags, dlen = struct.unpack('<QQQQ', f.read(32))
        at += ss
        yield sector * ss, count * ss, flags, at
        if not flags & DISCARD:
            at += count * ss + dlen


def root_partition(img):
    with open(img, 'rb') as f:
        f.seek(512 + 72)
        lba, = struct.unpack('<Q', f.read(8))
        f.seek(lba * 512 + 2 * 128 + 32)
        first, last = struct.unpack('<QQ', f.read(16))
        return first * 512, (last - first + 1) * 512


def check(img, seen):
    dev = img
    r = subprocess.run(['e2fsck', '-p', dev], capture_output=True, text=True)
    if r.returncode > 1:
        return f'the journal could not be applied: {r.stdout[-300:]}{r.stderr[-300:]}', 0
    r = subprocess.run(['e2fsck', '-fn', dev], capture_output=True, text=True)
    if r.returncode:
        return f'the file system has faults:\n{r.stdout[-1500:]}', 0
    with tempfile.TemporaryDirectory(dir=os.path.dirname(img)) as d:
        subprocess.run(['debugfs', '-R', f'rdump /var/power {d}', dev], capture_output=True)
        p = d + '/power'
        names = set(os.listdir(p)) if os.path.isdir(p) else set()
        done = sorted(int(m[1]) for m in (re.match(r'f(\d+)\.done$', x) for x in names) if m)
        for k in done:
            if f'f{k}' not in names or f'f{k}.sum' not in names:
                # "rm" was at work: the three go one after the other, the last one is .done
                if k > done[-1] - 12:
                    return f'file {k} was safe but is missing', 0
                continue
            want = open(f'{p}/f{k}.sum').read().split()
            have = subprocess.run(['md5sum', f'{p}/f{k}'], capture_output=True, text=True).stdout.split()
            if not want or want[0] != have[0]:
                return f'file {k} was safe but has the wrong contents', 0
    newest = done[-1] if done else 0
    if newest < seen:
        return f'file {seen} was there at an earlier cut, now the newest one is {newest}', newest
    return None, newest


def main():
    img, secs, cuts = os.path.abspath(sys.argv[1]), int((sys.argv[2:] or ['20'])[0]), int((sys.argv[3:] or ['40'])[0])
    work = os.path.splitext(img)[0] + '.cuts'
    os.makedirs(work, exist_ok=True)
    disk, log, now, trial = (f'{work}/{n}' for n in ('disk.img', 'log', 'now.img', 'trial.img'))
    shutil.copyfile(img, disk)
    part = root_partition(img)                   # only this part of the disk is looked at
    subprocess.run(['dd', f'if={img}', f'of={now}', 'bs=1M', 'conv=sparse', 'status=none', 'iflag=skip_bytes,count_bytes', f'skip={part[0]}', f'count={part[1]}'], check=True)
    os.truncate(now, part[1])
    open(log, 'wb').truncate(16 << 30)
    q = ['qemu-system-x86_64', '-m', '1024', '-smp', '2', '-cpu', 'max', '-display', 'none', '-serial', f'file:{work}/serial', '-no-reboot',
         '-machine', 'q35', '-blockdev', f'driver=file,filename={disk},node-name=f', '-blockdev', f'driver=file,filename={log},node-name=l',
         '-blockdev', 'driver=blklogwrites,file=f,log=l,log-sector-size=512,log-super-update-interval=16,node-name=d'] + (sys.argv[4:] or ['-device', 'ide-hd,drive=d,bus=ide.0'])
    p = subprocess.Popen(q)
    try:
        p.wait(secs)
    except subprocess.TimeoutExpired:
        p.kill()                                  # the power cut
        p.wait()
    text = open(f'{work}/serial', errors='replace').read()
    print(f"{text.count('SAFE ')} files were reported as safe; {'; '.join(re.findall('CHECKED.*', text))}")
    es = list(entries(log))
    flushes = [i for i, e in enumerate(es) if e[2] & FLUSH]
    print(f'{len(es)} writes and flushes, {len(flushes)} flushes')
    rnd = random.Random(int(os.environ.get('SEED', '1')))
    # half of them just before a flush, when the most is still under way
    points = sorted(set(rnd.sample(range(1, len(es)), min(cuts // 2, len(es) - 1)) + rnd.sample(flushes[1:], min(cuts - cuts // 2, len(flushes) - 1))))
    L, N = open(log, 'rb'), open(now, 'r+b')

    def apply(f, e):
        where, n, flags, at = e
        if n and not flags & (DISCARD | MARK) and part[0] <= where < part[0] + part[1]:
            L.seek(at)
            f.seek(where - part[0])
            f.write(L.read(n))
    own, started = set(points[-1:] + points[len(points) // 2:][:2]), []

    def start_windi(c, trial):
        d = f'{work}/own-{c}'
        subprocess.run(['cp', '--sparse=always', img, d + '.img'], check=True)
        subprocess.run(['dd', f'if={trial}', f'of={d}.img', 'bs=1M', 'conv=notrunc', 'oflag=seek_bytes', f'seek={part[0]}', 'status=none'], check=True)
        started.append((c, d, subprocess.Popen(q[:q.index('-serial')] + ['-serial', f'file:{d}.serial', '-no-reboot', '-machine', 'q35', '-drive', f'file={d}.img,format=raw,if=none,id=d,cache=unsafe'] + (sys.argv[4:] or ['-device', 'ide-hd,drive=d,bus=ide.0']))))
    durable = seen = bad = 0
    for c in points:
        last = max([i for i in flushes if i < c], default=-1) + 1 if not os.environ.get('CONTROL') else max(0, c - 100, durable)
        while durable < last:
            apply(N, es[durable])
            durable += 1
        N.flush()
        subprocess.run(['cp', '--sparse=always', now, trial], check=True)
        with open(trial, 'r+b') as T:
            rest = list(range(last, c))
            how = rnd.choice(('none', '30 %', '70 %', 'all', 'all but one', 'all but the first ones'))
            chance = {'none': 0, '30 %': .3, '70 %': .7}.get(how, 1)
            late = set(rnd.sample(rest, min(1, len(rest))) if how == 'all but one' else rest[:rnd.randint(1, len(rest))] if 'first' in how and rest else [])
            for i in rest:
                if (rnd.random() < chance and i not in late) or es[i][2] & FUA:
                    apply(T, es[i])
        if c in own:
            start_windi(c, trial)
        why, newest = check(trial, seen)
        seen = max(seen, newest)
        if why:
            bad += 1
            shutil.copyfile(trial, f'{work}/bad-{c}.img')
            print(f'cut after write {c} ({len(rest)} not flushed, of these kept: {how}): {why}')
            if bad > 3:
                break
    for c, d, p in started:
        for _ in range(60):
            text = open(d + '.serial', errors='replace').read() if os.path.exists(d + '.serial') else ''
            if 'SAFE 1\n' in text.replace('\r', ''):
                break
            time.sleep(1)
        p.kill()
        p.wait()
        r = re.search(r'CHECKED (\d+) files, (\d+) damaged', text)
        ok = 'SAFE 1' in text and (r is None or r[2] == '0')
        bad += not ok
        print(f'Windi started after cut {c}: {"fine" if ok else "NOT FINE, see " + d + ".serial"}; {"; ".join(re.findall("brought up.*|were deleted while.*|CHECKED.*", text))}')
        if ok:
            os.remove(d + '.img')
    print(f'{len(points)} power cuts tried, {bad} with damage, newest safe file {seen}')
    return bad > 0


if __name__ == "__main__":
    sys.exit(main())
