"""Exercise the page -> resolved stream -> seek texture path on localhost."""
import http.server
import pathlib
import re
import subprocess
import sys
import tempfile
import threading
import time


def generate(directory):
    def ffmpeg(*args):
        subprocess.run(["ffmpeg", "-loglevel", "error", *args], cwd=directory, check=True)

    inputs = []
    for color in ("red", "lime", "blue"):
        inputs.extend(["-f", "lavfi", "-i", f"color={color}:s=320x180:r=25:d=2"])
    ffmpeg(*inputs, "-filter_complex", "[0:v][1:v][2:v]concat=n=3:v=1:a=0",
           "-c:v", "libx264", "-preset", "ultrafast", "-g", "25", "-sc_threshold", "0",
           "-movflags", "+faststart", "video.mp4")
    ffmpeg("-f", "lavfi", "-i", "anullsrc=r=44100:cl=stereo", "-t", "6", "-c:a", "aac", "audio.m4a")
    ffmpeg("-i", "video.mp4", "-c", "copy", "-movflags", "+dash+global_sidx", "-f", "mp4", "track.m4s")
    ffmpeg("-i", "video.mp4", "-c:v", "libvpx-vp9", "-g", "25", "-speed", "6", "video.webm")
    ffmpeg("-i", "video.mp4", "-c", "copy", "-seg_duration", "2", "-f", "dash", "manifest.mpd")
    ffmpeg("-i", "video.mp4", "-c:v", "ffv1", "-g", "25", "fallback.mkv")
    for name, kind in [("ts", "mpegts"), ("fragment", "fmp4")]:
        ffmpeg("-i", "video.mp4", "-c", "copy", "-hls_time", "2", "-hls_playlist_type", "vod",
               "-hls_segment_type", kind, name + ".m3u8")
    (directory / "master.m3u8").write_text(
        "#EXTM3U\n#EXT-X-STREAM-INF:BANDWIDTH=500000,RESOLUTION=320x180\nts.m3u8\n")
    files = {"/" + path.name: path.read_bytes() for path in directory.iterdir()}
    files["/stream?token=fixture"] = files["/video.mp4"]
    files["/stream?delay"] = files["/video.mp4"]
    files["/software"] = files["/video.mp4"]
    return files


class Handler(http.server.BaseHTTPRequestHandler):
    def log_message(self, *args):
        pass

    def do_GET(self):
        data = self.server.files.get(self.path)
        if not data:
            self.send_error(404)
            return
        if (self.headers.get("Referer") != "https://example.invalid/watch/fixture" or
                "fixture=ok" not in self.headers.get("Cookie", "")):
            self.server.denied.append(self.path)
            self.send_error(403)
            return
        self.server.requests.append(self.path)
        if self.path.endswith("?delay") and self.server.requests.count(self.path) == 2:
            time.sleep(2.5)
        size = len(data)
        span = re.fullmatch(r"bytes=(\d+)-(\d*)", self.headers.get("Range", ""))
        if span:
            first, last = int(span[1]), min(size - 1, int(span[2] or size - 1))
            if first > last:
                self.send_error(416)
                return
            data = data[first:last + 1]
            self.send_response(206)
            self.send_header("Content-Range", f"bytes {first}-{last}/{size}")
        else:
            self.send_response(200)
        self.send_header("Accept-Ranges", "bytes")
        self.send_header("Content-Length", str(len(data)))
        if self.path.endswith(".m3u8"):
            self.send_header("Content-Type", "application/vnd.apple.mpegurl")
        self.end_headers()
        try:
            self.wfile.write(data)
        except (BrokenPipeError, ConnectionResetError):
            pass


def main():
    with tempfile.TemporaryDirectory() as tmp, http.server.ThreadingHTTPServer(("127.0.0.1", 0), Handler) as server:
        server.files = generate(pathlib.Path(tmp))
        threading.Thread(target=server.serve_forever, daemon=True).start()
        base = f"http://127.0.0.1:{server.server_port}/"
        failed = []
        for case in sys.argv[2:] or ["video.mp4", "stream?token=fixture", "track.m4s", "ts.m3u8",
                                     "fragment.m3u8", "master.m3u8", "video.webm", "stream?delay",
                                     "manifest.mpd", "fallback.mkv", "software"]:
            server.requests = []
            server.denied = []
            args = [sys.argv[1], base + case, "--web-preview"]
            if case == "track.m4s":
                args.append(base + "audio.m4a")
            result = subprocess.run(args, capture_output=True, text=True, timeout=20)
            print(case, result.returncode, server.requests[:18])
            print("\n".join(line for line in result.stdout.splitlines() if line.startswith(("PROBE", "WEB"))))
            if (result.returncode or server.denied or
                    (case == "track.m4s" and server.requests.count("/audio.m4a") != 1) or
                    (case == "video.mp4" and server.requests.count("/video.mp4") != 1) or
                    (case == "stream?delay" and server.requests.count("/stream?delay") < 3)):
                print("Denied", server.denied)
                print(result.stderr[-900:], result.stdout[-500:])
                failed.append(case)
        server.shutdown()
        if failed:
            raise SystemExit("Failed: " + ", ".join(failed))


if __name__ == "__main__":
    main()
