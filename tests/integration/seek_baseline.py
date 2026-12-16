"""Measure the fixed AV fixture. A late, failed or missing observation fails the run."""
import argparse
import math
import re
import subprocess
from pathlib import Path


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('probe', type=Path)
    parser.add_argument('media', type=Path)
    parser.add_argument('log', type=Path)
    parser.add_argument('--backend', default='videotoolbox')
    args = parser.parse_args()
    targets = [5, 2] + [6, 2] * 15
    exe = args.probe.resolve()
    with args.log.open('x') as output:
        process = subprocess.run([str(exe), str(args.media.resolve()), *map(str, targets)],
                                 cwd=exe.parent, stdout=output, stderr=subprocess.STDOUT,
                                 timeout=180)
    text = args.log.read_text(errors='replace')
    rows = [dict(re.findall(r'(\w+)=(\S+)', line)) for line in text.splitlines()
            if line.startswith('TRACE id=')]
    failures = abs(len(rows) - len(targets))
    for target, row in zip(targets, rows):
        t0, t1, t2, t3, t4, ta = (int(row[k]) for k in ('t0', 't1', 't2', 't3', 't4', 'ta'))
        if not (0 < t0 <= t1 <= t2 <= t3 <= t4 and ta >= t2 and
                float(row['target']) == float(row['queued']) == float(row['presented']) == target):
            failures += 1
    print(f'expected={len(targets)} observed={len(rows)} failed_or_missing={failures}')
    if (process.returncode or failures or 'PROBE result=ok' not in text or
            f'HW accel enabled: {args.backend}' not in text or
            re.search(r'\[SW\]|falling back to software', text, re.I)):
        raise SystemExit(f'Baseline rejected; see {args.log}')
    for end, start in [('t1', 't0'), ('t2', 't1'), ('t3', 't2'), ('t4', 't3'),
                       ('t4', 't0'), ('ta', 't0')]:
        values = sorted((int(row[end]) - int(row[start])) / 1e6 for row in rows[2:])
        p50, p95 = (values[math.ceil(len(values) * q) - 1] for q in (.5, .95))
        print(f'{end}-{start} n={len(values)} p50={p50:.2f}ms p95={p95:.2f}ms')


if __name__ == '__main__':
    main()
