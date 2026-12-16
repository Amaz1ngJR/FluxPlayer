#!/usr/bin/env python3
"""Generate local FluxPlayer regression fixtures using FFmpeg and ffprobe."""

import argparse
import hashlib
import json
import subprocess
from pathlib import Path


def probe(root, name, *options):
    command = ['ffprobe', '-v', 'error', '-of', 'json', *options, name]
    return json.loads(subprocess.check_output(command, cwd=root))


def inspect_media(root, name):
    data = probe(root, name, '-show_entries',
                 'format=duration:stream=codec_type,codec_name,duration,'
                 'avg_frame_rate,time_base,start_pts,start_time')
    streams = data['streams']
    result = {'duration': data.get('format', {}).get('duration'), 'streams': streams}
    if name == 'still.png' or not any(s['codec_type'] == 'video' for s in streams):
        return result

    frames = probe(root, name, '-select_streams', 'v:0', '-show_frames',
                   '-show_entries', 'frame=key_frame,pict_type')['frames']
    keys = [i for i, frame in enumerate(frames) if frame['key_frame']]
    b_frames = sum(frame['pict_type'] == 'B' for frame in frames)
    result.update(frame_count=len(frames), b_frames=b_frames, key_frames=keys,
                  gop_frames=[b - a for a, b in zip(keys, keys[1:])])
    if len(frames) != 300 or keys != [0, 100, 200] or not b_frames:
        raise RuntimeError(f'{name}: unexpected frame count, GOP or B frames: {result}')
    return result


def generate(root):
    def encode(*args):
        subprocess.run(['ffmpeg', '-nostdin', '-v', 'error', '-y', *args],
                       cwd=root, check=True)

    root.mkdir(parents=True, exist_ok=True)
    (root / 'hls').mkdir(exist_ok=True)
    encode('-f', 'lavfi', '-i', 'testsrc2=size=640x360:rate=25:duration=12',
           '-f', 'lavfi', '-i', 'sine=frequency=440:sample_rate=48000:duration=12',
           '-c:v', 'libx264', '-pix_fmt', 'yuv420p', '-threads:v', '1',
           '-g', '100', '-sc_threshold', '0', '-bf', '3', '-c:a', 'aac', 'av.mp4')
    encode('-i', 'av.mp4', '-vn', '-c:a', 'copy', 'audio.m4a')
    encode('-i', 'av.mp4', '-an', '-c:v', 'copy', 'video.mp4')
    encode('-i', 'av.mp4', '-c:v', 'copy', '-af', 'atrim=end=6',
           '-c:a', 'aac', 'audio-early.mp4')
    encode('-i', 'av.mp4', '-frames:v', '1', '-update', '1', 'still.png')
    encode('-i', 'av.mp4', '-c', 'copy', '-f', 'hls', '-hls_time', '4',
           '-hls_playlist_type', 'vod', '-hls_segment_filename', 'hls/part%d.ts',
           'hls/index.m3u8')

    names = ['av.mp4', 'audio.m4a', 'video.mp4', 'audio-early.mp4', 'still.png',
             'hls/index.m3u8']
    media = {name: inspect_media(root, name) for name in names}
    playlist = (root / 'hls/index.m3u8').read_text(encoding='utf-8')
    segments = ['hls/' + line for line in playlist.splitlines()
                if line and not line.startswith('#')]
    hashes = {name: hashlib.sha256((root / name).read_bytes()).hexdigest()
              for name in names + segments}
    manifest = json.dumps({'media': media, 'sha256': hashes}, indent=2)
    (root / 'manifest.json').write_text(manifest + '\n', encoding='utf-8')
    for name, digest in hashes.items():
        print(f'{digest}  {name}')


if __name__ == '__main__':
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('output', type=Path, help='dedicated media output directory')
    generate(parser.parse_args().output)
