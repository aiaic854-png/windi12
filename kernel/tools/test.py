#!/usr/bin/env python3
"""Runs the tests in QEMU: test.py [-j MACHINES] [--kvm] [--list] [NAME...]

Before that: tools/build-system.sh. Each test is a computer of its own, with its own image of
the disk in build/test. A test is passed if the system ran it to the end, reported no fault,
switched itself off, and if e2fsck on this computer finds nothing wrong with the disk."""
import argparse
import concurrent.futures
import os
import re
import shutil
import subprocess
import sys
import time

here = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
T = here + '/build/test'
OVMF = '/usr/share/OVMF/OVMF_CODE_4M.fd'
DISK = {
    'sata': ['-machine', 'q35', '-device', 'ide-hd,drive=d,bus=ide.0'],
    'nvme': ['-machine', 'q35', '-device', 'nvme,drive=d,serial=1'],
    'virtio': ['-machine', 'q35', '-device', 'virtio-blk-pci,drive=d'],
    'ide': ['-machine', 'pc', '-device', 'ide-hd,drive=d,bus=ide.0,unit=0'],
    'usb': ['-machine', 'q35', '-device', 'qemu-xhci', '-device', 'usb-storage,drive=d'],
}
kvm = False


def iso(name, cmdline):
    out = f'{T}/{name}.iso'
    subprocess.run([sys.executable, here + '/tools/mkiso.py', here + '/build', here + '/build/initrd.img', 'console=ttyS0 panic=off ' + cmdline, out], check=True, stdout=subprocess.DEVNULL)
    return out


def uefi(name):
    shutil.copy('/usr/share/OVMF/OVMF_VARS_4M.fd', f'{T}/{name}.vars')
    return ['-drive', f'if=pflash,format=raw,readonly=on,file={OVMF}', '-drive', f'if=pflash,format=raw,file={T}/{name}.vars']


def machine(name, args, limit, smp=2, mem=1024, cpu=None):
    """one start; returns what came out of the serial line"""
    log = f'{T}/{name}.log'
    q = ['qemu-system-x86_64', '-m', str(mem), '-smp', str(smp), '-display', 'none', '-serial', 'file:' + log, '-no-reboot'] + \
        (['-accel', 'kvm', '-cpu', cpu or 'host'] if kvm else ['-cpu', cpu or 'max']) + args
    p = subprocess.Popen(q, stdin=subprocess.DEVNULL, stderr=subprocess.PIPE, text=True)
    end, text = time.time() + limit, ''
    while p.poll() is None and time.time() < end:
        time.sleep(.3)
        text = open(log, errors='replace').read() if os.path.exists(log) else ''
        if 'Switch the computer off' in text:             # the kernel has given up
            break
    ended = p.poll() is not None
    p.kill()
    err = p.communicate()[1]
    text = open(log, errors='replace').read().replace('\r', '') if os.path.exists(log) else ''
    if not ended:
        raise Exception('the kernel stopped' if 'Switch the computer off' in text else f'not finished after {limit} seconds')
    if 'RESULT 0\n' not in text:
        raise Exception((re.findall('RESULT.*', text) or ['no result'])[0] + (' ' + err.strip() if err else ''))
    faults = re.findall(r'.* on processor \d+ in .*|.*FAIL.*', text)
    if faults:
        raise Exception(faults[0])
    return text


def talk(name, args, lines, end, limit=60):
    """types like a person on the serial line: [(what to wait for, what to type)]; must end by itself"""
    q = ['qemu-system-x86_64', '-m', '1024', '-smp', '2', '-display', 'none', '-serial', 'stdio', '-no-reboot', '-machine', 'q35'] + \
        (['-accel', 'kvm', '-cpu', 'host'] if kvm else ['-cpu', 'max']) + args
    p = subprocess.Popen(q, stdin=subprocess.PIPE, stdout=subprocess.PIPE, stderr=subprocess.STDOUT)
    os.set_blocking(p.stdout.fileno(), False)
    text, seen, stop, lines = '', 0, time.time() + limit, list(lines)
    while p.poll() is None and time.time() < stop:
        text += (p.stdout.read() or b'').decode(errors='replace')
        if lines and lines[0][0] in text[seen:]:
            seen = len(text)
            p.stdin.write(lines.pop(0)[1].encode() + b'\n')
            p.stdin.flush()
        time.sleep(.05)
    ended = p.poll() is not None
    p.kill()
    text += (p.stdout.read() or b'').decode(errors='replace')
    open(f'{T}/{name}.log', 'w').write(text)
    if lines or not ended or end not in text:
        raise Exception(f'waited for {lines[0][0] if lines else end!r}, the last thing was {text[-200:]!r}')
    return text


def by_hand(name):
    path, d = disk(name, 600)
    talk(name + '-1', ['-cdrom', iso(name, 'quiet')] + d + DISK['sata'][2:],
         [(':/# ', 'windi-install'), ('(Enter = stop):', 'sda'), ('to go on:', 'sda'), ('user name', 'eva'), ('Password for', 'geheim1'), ('Once more', 'geheim1'),
          ('type: reboot', 'reboot')], 'restarting')
    text = talk(name + '-2', d + DISK['sata'][2:], [('login:', 'eva'), ('assword:', 'wrong'), ('login:', 'eva'), ('assword:', 'geheim1'), (':~$ ', 'id; echo secret > note; cat /etc/shadow; poweroff'),
                                  (':~$ ', 'su -c poweroff'), ('assword:', 'geheim1')], 'switching off')
    if 'Login incorrect' not in text or 'uid=1000(eva)' not in text or text.count('ermission denied') != 1 or 'not permitted' not in text:
        raise Exception('sign-in or rights are wrong')
    fsck(root_of(path))
    return 'installed, signed in, restarted and switched off by typing'


def disk(name, size):
    path = f'{T}/{name}.img'
    if os.path.exists(path):
        os.remove(path)
    with open(path, 'wb') as f:
        f.truncate(size << 20)
    return path, ['-drive', f'file={path},format=raw,if=none,id=d,cache=unsafe']


def fsck(path):
    r = subprocess.run(['e2fsck', '-fn', path], capture_output=True, text=True)
    if r.returncode:
        raise Exception('e2fsck: ' + r.stdout[-300:])


def root_of(img):
    """takes the partition with the system out of an installed disk"""
    sys.path.insert(0, here + '/tools')
    from powercut import root_partition
    at, n = root_partition(img)
    out = img + '.root'
    subprocess.run(['dd', f'if={img}', f'of={out}', 'bs=1M', 'conv=sparse', 'status=none', 'iflag=skip_bytes,count_bytes', f'skip={at}', f'count={n}'], check=True)
    os.truncate(out, n)
    return out


def counted(text):
    return f"{len(re.findall('^ok ', text, re.M))} checks"


# ---- the tests --------------------------------------------------------------------------

def start(name, how, smp):
    i = iso(name, 'run=/tests/run.sh')
    args = ['-cdrom', i] if 'cd' in how else ['-drive', f'file={i},format=raw,if=none,id=s', '-device', 'qemu-xhci', '-device', 'usb-storage,drive=s']
    return counted(machine(name, ['-machine', 'q35'] + (uefi(name) if 'uefi' in how else []) + args, 90, smp))


def computer(name, args, **more):
    return counted(machine(name, ['-cdrom', iso(name, 'run=/tests/run.sh')] + args, 120, **more))


def big_sectors(name):
    path, d = disk(name, 600)
    args = ['-machine', 'q35', '-device', 'nvme,drive=d,serial=1,logical_block_size=4096,physical_block_size=4096']
    text = machine(name, ['-cdrom', iso(name, 'run=/tests/run.sh testdisk')] + d + args, 150)
    fsck(path)
    return counted(text)


def programs(name):
    return counted(machine(name, ['-machine', 'q35', '-cdrom', iso(name, 'run=/tests/programs.sh')], 90))


def on_disk(name, kind, extra, smp):
    path, d = disk(name, 600)
    text = machine(name, ['-cdrom', iso(name, 'run=/tests/run.sh testdisk ' + extra)] + d + DISK[kind], 150, smp)
    fsck(path)
    return counted(text)


def hard(name, kind, smp, mem):
    path, d = disk(name, 700)
    text = machine(name, ['-cdrom', iso(name, 'run=/tests/hard.sh secs=10')] + d + DISK[kind], 240, smp, mem)
    fsck(path)
    return counted(text)


def damage(name, seed):
    _, d = disk(name, 64)
    text = machine(name, ['-cdrom', iso(name, f'run=/tests/damage.sh rounds=20 seed={seed}')] + d + DISK['sata'], 200, 1)
    return '; '.join(re.findall('^ok +(.*)', text, re.M))


def install(name, kind, firmware, size):
    path, d = disk(name, size)
    machine(name, ['-cdrom', iso(name, 'run=/tests/install.sh then=/tests/run.sh')] + d + DISK[kind], 120)
    fw = uefi(name) if firmware == 'uefi' else []
    first = machine(name + '-1', fw + d + DISK[kind], 90)
    machine(name + '-2', fw + d + DISK[kind], 90)
    fsck(root_of(path))
    return 'installed, started twice from the disk, ' + counted(first)


def power(name, kind, size):
    path, d = disk(name, size)
    machine(name, ['-cdrom', iso(name, 'run=/tests/install.sh then=/tests/power.sh')] + d + DISK[kind], 120)
    r = subprocess.run([sys.executable, here + '/tools/powercut.py', path, '12', '40'] + DISK[kind][2:], capture_output=True, text=True)
    if r.returncode:
        raise Exception(r.stdout[-1500:] + r.stderr[-500:])
    return r.stdout.strip().split('\n')[-1]


tests = {
    'cd-bios': lambda n: start(n, 'cd bios', 4), 'cd-uefi': lambda n: start(n, 'cd uefi', 2),
    'stick-bios': lambda n: start(n, 'stick bios', 1), 'stick-uefi': lambda n: start(n, 'stick uefi', 2),
    'programs': programs,
    'old-processor': lambda n: computer(n, ['-machine', 'pc'], cpu='qemu64', smp=1, mem=256),
    'large': lambda n: computer(n, ['-machine', 'q35'], smp=8, mem=6144),
    'sectors-4k': big_sectors,
    'sata': lambda n: on_disk(n, 'sata', '', 2), 'nvme-1k': lambda n: on_disk(n, 'nvme', 'testbs=1024', 2),
    'virtio-ext2': lambda n: on_disk(n, 'virtio', 'testfs=ext2', 4), 'ide': lambda n: on_disk(n, 'ide', '', 1), 'ide-safe': lambda n: on_disk(n, 'ide', 'safe', 2),
    'usb': lambda n: on_disk(n, 'usb', '', 2),
    'hard-4cpu': lambda n: hard(n, 'sata', 4, 512), 'hard-2cpu': lambda n: hard(n, 'nvme', 2, 1024),
    'damage': lambda n: damage(n, os.environ.get('SEED', '7')),
    'install-bios': lambda n: install(n, 'sata', 'bios', 1500), 'install-uefi': lambda n: install(n, 'nvme', 'uefi', 480),
    'by-hand': by_hand,
    'power-sata': lambda n: power(n, 'sata', 900), 'power-nvme-1k': lambda n: power(n, 'nvme', 450),
}


def main():
    global kvm
    a = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    a.add_argument('names', nargs='*', metavar='NAME')
    a.add_argument('-j', type=int, default=max(1, (os.cpu_count() or 2) // 2), help='machines at the same time')
    a.add_argument('--kvm', action='store_true', help='run on the real processor instead of an emulated one')
    a.add_argument('--list', action='store_true')
    o = a.parse_args()
    kvm = o.kvm
    if o.list:
        return print('\n'.join(tests))
    wrong = [n for n in o.names if n not in tests]
    if wrong:
        sys.exit(f'there is no test {wrong[0]}; the names are: {", ".join(tests)}')
    os.makedirs(T, exist_ok=True)
    failed = []

    def one(name):
        t = time.time()
        try:
            r, ok = tests[name](name), True
            for f in os.listdir(T):                       # what was fine need not be kept
                if f.startswith(name + '.') and not f.endswith('.log'):
                    shutil.rmtree(f'{T}/{f}') if os.path.isdir(f'{T}/{f}') else os.remove(f'{T}/{f}')
        except Exception as e:
            r, ok = str(e), False
            failed.append(name)
        print(f'{"ok  " if ok else "FAIL"} {name:14} {time.time() - t:5.0f} s  {r}', flush=True)
    todo = o.names or list(tests)
    if kvm and not o.names:
        # without DMA each two bytes are a trip out of the virtual processor: minutes instead of seconds
        todo.remove('ide-safe')
        print('left out: ide-safe, which is only quick enough on an emulated processor')
    with concurrent.futures.ThreadPoolExecutor(o.j) as pool:
        list(pool.map(one, todo))
    if failed:
        sys.exit(f'{len(failed)} of {len(todo)} failed: {", ".join(failed)}; see build/test/NAME.log')
    print('everything passed')


main()
