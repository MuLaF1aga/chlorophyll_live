"""Serve an AVC/AAC GOP at its media clock and sample the separate player's GPU counter."""

import ctypes
from ctypes import wintypes
from http.server import BaseHTTPRequestHandler, ThreadingHTTPServer
import json
from pathlib import Path
import statistics
import subprocess
import sys
import threading
import time


def read_gop(path):
    with open(path, "rb") as source:
        header = source.read(13)
        if header[:3] != b"FLV":
            raise ValueError("expected a short FLV file")
        prefix = bytearray(header)
        packets = []
        origin = None
        while len(tag_header := source.read(11)) == 11:
            size = int.from_bytes(tag_header[1:4], "big")
            tag = tag_header + source.read(size + 4)
            if len(tag) != size + 15:
                raise ValueError("truncated input tag")
            if tag[0] not in (8, 9) or size < 2:
                continue
            if tag[12] == 0:
                prefix.extend(tag)
                continue
            if tag[12] != 1:
                continue
            stamp = int.from_bytes(tag[4:7], "big") + (tag[7] << 24)
            if origin is None and tag[0] == 9 and tag[11] >> 4 == 1:
                origin = stamp
            if origin is not None and stamp >= origin:
                packets.append((stamp - origin, tag))
    if not packets or not 3_000 <= packets[-1][0] <= 10_000:
        raise ValueError("expected a three to ten second GOP")
    duration = max(stamp for stamp, _ in packets) + 1
    return bytes(prefix), packets, duration


class CounterValue(ctypes.Structure):
    _fields_ = [("status", wintypes.DWORD), ("number", ctypes.c_double)]


class CounterItem(ctypes.Structure):
    _fields_ = [("name", wintypes.LPWSTR), ("value", CounterValue)]


class GpuMeter:
    def __init__(self, pid):
        self.dll = ctypes.WinDLL("pdh")
        self.query = wintypes.HANDLE()
        self.counter = wintypes.HANDLE()
        path = rf"\GPU Engine(pid_{pid}_*engtype_VideoDecode)\Utilization Percentage"
        self.available = not self.dll.PdhOpenQueryW(None, 0, ctypes.byref(self.query))
        if self.available:
            self.available = not self.dll.PdhAddEnglishCounterW(self.query, path, 0, ctypes.byref(self.counter))

    def sample(self):
        if not self.available or self.dll.PdhCollectQueryData(self.query):
            return None
        size, count = wintypes.DWORD(), wintypes.DWORD()
        get = self.dll.PdhGetFormattedCounterArrayW
        get(self.counter, 0x200, ctypes.byref(size), ctypes.byref(count), None)
        if not size.value:
            return None
        buffer = ctypes.create_string_buffer(size.value)
        if get(self.counter, 0x200, ctypes.byref(size), ctypes.byref(count), buffer):
            return None
        items = ctypes.cast(buffer, ctypes.POINTER(CounterItem))
        values = [items[i].value.number for i in range(count.value) if items[i].value.status in (0, 1)]
        return sum(values) if values else None

    def close(self):
        if self.query:
            self.dll.PdhCloseQuery(self.query)


def main(executable, fixture, destination):
    directory = Path(destination).resolve()
    if directory.exists():
        raise ValueError("the output directory must be new")
    prefix, packets, period = read_gop(fixture)
    active = threading.Event()
    started = []

    class Feed(BaseHTTPRequestHandler):
        def log_message(self, *args):
            pass

        def do_GET(self):
            if self.path != "/reference.flv":
                self.send_error(404)
                return
            self.send_response(200)
            self.send_header("Content-Type", "video/x-flv")
            self.send_header("Connection", "close")
            self.end_headers()
            self.wfile.write(prefix)
            start = time.monotonic()
            started.append(start)
            active.set()
            base = 0
            try:
                while base < 630_000:
                    for offset, tag in packets:
                        stamp = 0x70000000 + base + offset
                        group = tag[:4] + (stamp & 0xFFFFFF).to_bytes(3, "big") + bytes([stamp >> 24]) + tag[8:]
                        due = start + (base + offset) / 1000 - time.monotonic()
                        if due > 0:
                            time.sleep(due)
                        self.wfile.write(group)
                    base += period
            except (ConnectionError, OSError):
                pass

    with ThreadingHTTPServer(("127.0.0.1", 0), Feed) as server:
        threading.Thread(target=server.serve_forever, daemon=True).start()
        url = f"http://127.0.0.1:{server.server_port}/reference.flv"
        process = subprocess.Popen([str(Path(executable).resolve()), str(directory), "--reference-view", url])
        meter = GpuMeter(process.pid)
        samples = []
        try:
            deadline = time.monotonic() + 670
            while process.poll() is None and time.monotonic() < deadline:
                sample = meter.sample()
                if active.is_set() and sample is not None:
                    samples.append({"seconds": round(time.monotonic() - started[0], 2), "gpu_decode_percent": sample})
                time.sleep(1)
            if process.poll() is None:
                raise TimeoutError("reference playback did not finish")
            if process.returncode or len(started) != 1:
                raise RuntimeError(f"viewer exit {process.returncode}, source connections {len(started)}")
        finally:
            if process.poll() is None:
                process.kill()
                process.wait(8)
            meter.close()
            server.shutdown()
            values = [sample["gpu_decode_percent"] for sample in samples if 30 <= sample["seconds"] < 599]
            report = {"gop_ms": period, "media_mbps": sum(len(tag) for _, tag in packets) * 0.008 / period,
                      "source_connections": len(started), "gpu_samples": samples}
            if values:
                report["gpu_mean_percent"] = statistics.mean(values)
                report["gpu_p95_percent"] = statistics.quantiles(values, n=100)[94] if len(values) >= 2 else values[0]
            if directory.is_dir():
                (directory / "external-sample.json").write_text(json.dumps(report, indent=2), encoding="utf-8")


if __name__ == "__main__":
    main(*sys.argv[1:])
