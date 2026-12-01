#!/usr/bin/env python3
# SPDX-FileCopyrightText: 2026 CNRS
# SPDX-FileContributor: Julien Bayle, PRISM <https://www.prism.cnrs.fr/>
"""What ossia-prism does across Max's threads, checked in a running Max with
the package installed, Overdrive on, no click.

usage: python3 tests/Max/check_threads.py client|remote|osc [--max <Max.app>] [--cycles N]

client  Opens threads_device.maxpat (threads_dev, announced over mDNS, 7431
        and 7432), then threads_client.maxpat, which connects to it by name;
        the device closes after 2.5 s, the client between 2.3 and 2.7 s. 50
        cycles by default. The mDNS listener disconnects the clients of a
        device that goes, while Max frees the client.
remote  Opens threads_stream.maxpat (threads_stream, 1000 values a second for
        60 s), then threads_remote.maxpat (a remote of it, @deferset 1) 100
        times by default; each closes after 150 to 250 ms. A set output is
        deferred to the main thread while the remote is freed.
osc     Opens threads_osc_device.maxpat (threads_osc on 7433 and 7434, n at
        1 kHz) and threads_osc_client.maxpat (an ossia.client by URL and a
        remote of n), samples Max for 5 s, and looks for outlet calls on the
        threads of the client's sockets.

client and remote pass when Max is still running and wrote no crash report
meanwhile; osc passes when no outlet is called from a socket thread. Max is
never quit, and the patches close themselves. Prints RESULT: PASS or FAIL.
"""
import argparse
import glob
import os
import re
import subprocess
import sys
import tempfile
import time

HERE = os.path.dirname(os.path.abspath(__file__))
REPORTS = os.path.expanduser('~/Library/Logs/DiagnosticReports')


def max_running():
    return subprocess.run(['pgrep', '-x', 'Max'], capture_output=True).returncode == 0


def reports():
    return set(glob.glob(os.path.join(REPORTS, 'Max*.ips')))


def open_patch(app, name):
    subprocess.run(['open', '-a', app, os.path.join(HERE, name)], check=True)


def socket_thread_outlets(sample_text):
    """The blocks of the threads of the client's sockets that call an outlet."""
    found = []
    header = re.compile(r'^(\s*)\d+\s+Thread_\d+(.*)$')
    block, name, indent = [], None, None
    def flush():
        if name and re.search(r'ossia (osc|oscq ws)', name) and any('outlet_' in l for l in block):
            found.append(name.strip())
    for line in sample_text.splitlines():
        m = header.match(line)
        if m:
            flush()
            block, name, indent = [], m.group(2), len(m.group(1))
        elif name is not None:
            block.append(line)
    flush()
    return found


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument('case', choices=('client', 'remote', 'osc'))
    ap.add_argument('--max', default='Max')
    ap.add_argument('--cycles', type=int)
    a = ap.parse_args()
    if not max_running():
        print('Max is not running: open it first, with Overdrive on (Options > Overdrive)')
        sys.exit(2)
    before = reports()
    ok = True
    if a.case == 'client':
        n = a.cycles or 50
        for i in range(n):
            open_patch(a.max, 'threads_device.maxpat')
            time.sleep(0.2)
            open_patch(a.max, 'threads_client.maxpat')
            time.sleep(3.3)
            if not max_running():
                print(f'Max is gone at cycle {i + 1}')
                break
        print(f'{n} cycles of a device and a client by name closed together')
    elif a.case == 'remote':
        n = a.cycles or 100
        open_patch(a.max, 'threads_stream.maxpat')
        time.sleep(1)
        for i in range(n):
            open_patch(a.max, 'threads_remote.maxpat')
            time.sleep(0.4)
            if not max_running():
                print(f'Max is gone at cycle {i + 1}')
                break
        print(f'{n} remotes closed while 1000 values a second stream in')
    else:
        open_patch(a.max, 'threads_osc_device.maxpat')
        time.sleep(1)
        open_patch(a.max, 'threads_osc_client.maxpat')
        time.sleep(3)
        out = os.path.join(tempfile.gettempdir(), 'max-osc.txt')
        subprocess.run(['sample', 'Max', '5', '-file', out], capture_output=True)
        text = open(out, errors='replace').read() if os.path.exists(out) else ''
        threads = socket_thread_outlets(text)
        print(f'sample: {out}, {len(text.splitlines())} lines')
        print('outlets called from: ' + (', '.join(threads) if threads else 'no socket thread'))
        ok = bool(text) and not threads
    time.sleep(2)
    alive = max_running()
    new = sorted(reports() - before)
    print('Max still running' if alive else 'Max is not running any more')
    for r in new:
        print(f'crash report: {r}')
    ok = ok and alive and not new
    print(f'RESULT: {"PASS" if ok else "FAIL"}')
    sys.exit(0 if ok else 1)


if __name__ == '__main__':
    main()
