"""Summarize completed --sync --seek-pixels probe runs with identical targets."""
import argparse
import math
import re
import statistics
from pathlib import Path


def read_run(path):
    text = re.sub(r'\x1b\[[0-9;]*m', '', path.read_text(errors='replace'))

    def rows(marker):
        return [dict(re.findall(r'(\w+)=(\S+)', line))
                for line in text.splitlines() if marker in line]

    timings = rows('Seek timing:')
    pixels = rows('PIXELS pts=')
    traces = rows('TRACE id=')
    # 前跳复用压缩队列时 serial 不变，必须同时校验目标。
    profiles = {(row['serial'], row['target']): row for row in rows('SEEK_PROFILE serial=')}
    if ('PROBE result=ok' not in text or not timings or
            len(timings) != len(traces) or len(pixels) != len(traces)):
        raise ValueError(f'{path}: incomplete seek run')
    for timing, pixel, trace in zip(timings, pixels, traces):
        profile = profiles.get((trace['serial'], trace['target']))
        if (not profile or profile['target'] != trace['target'] or timing['target'] != trace['target'] or
                pixel['pts'] != trace['presented'] or trace['queued'] != trace['presented']):
            raise ValueError(f"{path}: inconsistent observations at {trace['target']}")
        yield {**timing, **profile, 'hash': pixel['hash'], 'presented': pixel['pts']}


def summarize_http(paths):
    for path in paths:
        text = path.read_text(errors='replace')
        first = text.partition('restartDashMerger: seekTime=')[2].partition('Seek timing:')[0]
        rows = [dict(re.findall(r'(\w+)=(\S+)', line)) for line in first.splitlines()
                if 'DASH_HTTP track=' in line and 'phase=prepare' in line]
        for track in ('audio', 'video'):
            row = next((r for r in rows if r.get('track') == track), None)
            if row:
                print(f'{path.name} first DASH seek {track} ' + ' '.join(
                    f'{k}={row[k]}' for k in ('valid', 'slot', 'connects', 'tcpMs', 'tlsMs', 'totalMs')))
    # 请求与 Seek 并非一一对应：播放续读及已取消的旧输入也会产生请求。
    requests = [dict(re.findall(r'(\w+)=(\S+)', line)) for path in paths
                for line in path.read_text(errors='replace').splitlines() if 'DASH_HTTP track=' in line]
    windows = [dict(re.findall(r'(\w+)=(\S+)', line)) for path in paths
               for line in path.read_text(errors='replace').splitlines() if 'DASH_STREAM window=' in line]
    if windows:
        early = sum(r.get('early') == '1' for r in windows)
        yielded = sum(r.get('yielded') == '1' for r in requests)
        print(f'HTTP stream early={early}/{len(windows)} playbackYielded={yielded}')
    for track in ('audio', 'video'):
        group = [r for r in requests if r.get('track') == track]
        if not group:
            continue
        ok = [r for r in group if r.get('valid') == '1']
        reused = sum(r['connects'] == '0' for r in ok)
        print(f'HTTP {track} valid={len(ok)}/{len(group)} reused={reused} '
              f'cancelled={sum(r.get("rc") == "42" for r in group)}')
        for label, rows in [('new', [r for r in ok if r['connects'] != '0']),
                            ('reused', [r for r in ok if r['connects'] == '0'])]:
            if rows:
                print(f'  {label} n={len(rows)} mean ' + ' '.join(
                    f'{key}={statistics.mean(float(r[key]) for r in rows):.2f}'
                    for key in ('dnsMs', 'tcpMs', 'tlsMs', 'ttfbMs', 'waitMs', 'downloadMs', 'totalMs')))


def summarize_gop(paths, warmup):
    groups = {'audio': [], 'video': []}
    sessions = []
    for path in paths:
        text = path.read_text(errors='replace')
        sessions.extend(dict(re.findall(r'(\w+)=(\S+)', line)) for line in text.splitlines()
                        if 'DASH_CACHE track=' in line)
        # 以请求切分而非按目标去重；同一位置会反复出现，个别轨道在 EOF 前可能没有覆盖目标。
        for chunk in text.split('restartDashMerger: seekTime=')[1 + warmup:]:
            for line in chunk.splitlines():
                if 'DASH_GOP target=' in line:
                    row = dict(re.findall(r'(\w+)=(\S+)', line))
                    groups[row['track']].append(row)
    for track, rows in groups.items():
        if not rows:
            continue
        def total(key):
            return sum(int(r[key]) for r in rows)
        print(f'GOP {track} n={len(rows)} revisit={total("revisit")} full={total("full")} '
              f'blocks={total("cached")}/{total("blocks")} windowEvicted={total("windowEvicted")} '
              f'evictions={total("evictions")} duplicateBytes={total("duplicateBytes")} '
              f'reloadBytes={total("reloadBytes")} fetched={total("fetched")}')
        all_rows = [r for r in sessions if r['track'] == track]
        if all_rows:
            print(f'Cache {track} whole-session ' + ' '.join(
                f'{key}={sum(int(r[key]) for r in all_rows)}'
                for key in ('evictions', 'duplicateBytes', 'reloadBytes', 'insertedBytes')))


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('logs', type=Path, nargs='+')
    parser.add_argument('--http', action='store_true', help='summarize all DASH HTTP transfers, including playback')
    parser.add_argument('--gop', action='store_true', help='DASH compressed block coverage and eviction statistics')
    parser.add_argument('--warmup', type=int, default=0, help='exclude first N seeks per run')
    args = parser.parse_args()
    if args.http:
        summarize_http(args.logs)
    runs = [list(read_run(path)) for path in args.logs]
    sequence = [row['target'] for row in runs[0]]
    if any([r['target'] for r in run] != sequence for run in runs):
        parser.error('target sequences differ')
    if not 0 <= args.warmup < len(sequence):
        parser.error('invalid warmup count')
    if args.gop:
        summarize_gop(args.logs, args.warmup)
    sequence = sequence[args.warmup:]
    samples = [row for run in runs for row in run[args.warmup:]]
    backends = {r['backend'] for r in samples}
    if len(backends) != 1:
        parser.error('mixed decoder backends')
    hits = sum(row['path'] == 'hot-gop' for row in samples)
    print(f'n={len(samples)} backend={backends.pop()} hotGopHits={hits}')
    for key in ('totalMs', 'demuxMs', 'decodeAlignMs', 'packetWaitMs', 'flushMs',
                'sendMs', 'receiveMs', 'hardwareMs'):
        values = sorted(float(row[key]) for row in samples)
        print(f'{key:14} mean={statistics.mean(values):8.2f} '
              f'p50={statistics.median(values):8.2f} p95={values[math.ceil(len(values)*.95)-1]:8.2f}')
    for target in dict.fromkeys(sequence):
        frames = {(row['presented'], row['hash']) for row in samples if row['target'] == target}
        print(f'{target} {sorted(frames)}' + (' INCONSISTENT' if len(frames) > 1 else ''))


if __name__ == '__main__':
    main()
