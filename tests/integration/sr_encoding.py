"""Check H.264 encoder selection and VFR timing through the production SR CLI."""

import argparse
import json
import re
import subprocess
import tempfile
from pathlib import Path


def packets(path, stream):
    data = subprocess.check_output([
        "ffprobe", "-v", "error", "-select_streams", stream, "-show_packets",
        "-show_data_hash", "sha256", "-show_entries",
        "packet=pts_time,dts_time,duration_time,data_hash", "-of", "json", str(path)])
    return json.loads(data)["packets"]


def verify(player, root, require_hardware):
    source = root / "vfr.mp4"
    # Repeated frames keep model inference short. Presentation gaps alternate 50/150 ms.
    subprocess.run([
        "ffmpeg", "-v", "error", "-f", "lavfi", "-i", "color=blue:s=160x90:r=20",
        "-f", "lavfi", "-i", "anullsrc=r=48000:cl=stereo",
        "-vf", "select='lt(mod(n,4),2)'", "-vsync", "vfr", "-t", "1",
        "-c:v", "libx264", "-bf", "2", "-c:a", "aac", str(source)], check=True)
    pts = sorted(float(p["pts_time"]) for p in packets(source, "v:0"))
    audio = packets(source, "a:0")
    if len(pts) != 10 or not audio:
        raise RuntimeError("Invalid test input")

    for mode in ("software", "hardware"):
        folder = root / mode
        folder.mkdir()
        result = subprocess.run([
            str(player), "--sr-export", str(source), str(folder), "384", "216",
            "auto", "cpu", "square-sar", "copy-audio", f"--{mode}-encode"],
            stdout=subprocess.PIPE, stderr=subprocess.STDOUT, encoding="utf-8", errors="replace")
        selected = re.search(r"Offline SR encoder: (\w+)", result.stdout)
        if result.returncode or not selected:
            raise RuntimeError(result.stdout)
        encoder = selected.group(1)
        if mode == "software" and encoder != "libx264":
            raise RuntimeError("Software selection opened " + encoder)
        if mode == "hardware" and encoder == "libx264":
            if require_hardware or "falling back to libx264" not in result.stdout:
                raise RuntimeError(result.stdout)
        output, = folder.glob("*.mp4")
        video = packets(output, "v:0")
        if [float(p["pts_time"]) for p in video] != pts or any(p["pts_time"] != p["dts_time"] for p in video):
            raise RuntimeError("Changed frame order or VFR timestamps")
        if packets(output, "a:0") != audio:
            raise RuntimeError("Changed copied audio payload or timing")
        print(mode, encoder, len(video), "frames OK")


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("player", type=Path)
    parser.add_argument("--require-hardware", action="store_true")
    args = parser.parse_args()
    with tempfile.TemporaryDirectory() as work:
        verify(args.player.resolve(), Path(work), args.require_hardware)
