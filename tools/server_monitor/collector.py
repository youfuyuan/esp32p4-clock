"""Read-only Ubuntu performance metrics for the desktop display."""

import argparse
import json
import os
import subprocess
import threading
import time
from http.server import BaseHTTPRequestHandler, ThreadingHTTPServer

import psutil


def containers():
    try:
        result = subprocess.run(
            ["docker", "ps", "-a", "--format", "{{json .}}"],
            capture_output=True, text=True, timeout=3, check=True,
        )
        rows = [json.loads(line) for line in result.stdout.splitlines() if line.strip()]
        return {
            "available": True,
            "running": sum(row.get("State", "").lower() == "running" for row in rows),
            "total": len(rows),
            "items": [{"name": row.get("Names", "")[:48],
                       "state": row.get("State", "unknown")[:24]} for row in rows[:10]],
        }
    except (OSError, subprocess.SubprocessError, ValueError):
        return {"available": False, "running": 0, "total": 0, "items": []}


def process_sample(previous, elapsed):
    current, rows = {}, []
    for proc in psutil.process_iter(["pid", "name", "create_time", "cpu_times", "memory_info"]):
        try:
            info = proc.info
            cpu = info["cpu_times"]
            memory = info["memory_info"]
            if cpu is None or memory is None:
                continue
            key = (info["pid"], info["create_time"])
            ticks = cpu.user + cpu.system
            current[key] = ticks
            percent = max(0.0, (ticks - previous.get(key, ticks)) / elapsed * 100) if elapsed else 0.0
            rows.append({"pid": info["pid"], "name": (info["name"] or "?")[:48],
                         "cpu": round(percent, 1), "rss": memory.rss})
        except (psutil.Error, KeyError, TypeError):
            continue
    return current, rows


class Sampler:
    def __init__(self, disk):
        self.disk = disk
        self.lock = threading.Lock()
        self.snapshot = None
        self.sample_time = 0

    def run(self):
        previous = {}
        last_time = time.monotonic()
        net = psutil.net_io_counters()
        psutil.cpu_percent()
        while True:
            time.sleep(2)
            now = time.monotonic()
            elapsed = max(now - last_time, 0.001)
            cpu = psutil.cpu_percent()
            previous, rows = process_sample(previous, elapsed)
            current_net = psutil.net_io_counters()
            rx = max(0, current_net.bytes_recv - net.bytes_recv) / elapsed
            tx = max(0, current_net.bytes_sent - net.bytes_sent) / elapsed
            net, last_time = current_net, now
            try:
                disk = psutil.disk_usage(self.disk)
                memory = psutil.virtual_memory()
                snapshot = {
                    "version": 1, "host": os.uname().nodename[:48],
                    "cpu": cpu, "memory": {"percent": memory.percent, "used": memory.total - memory.available,
                                             "total": memory.total},
                    "disk": {"percent": disk.percent, "used": disk.used, "total": disk.total},
                    "load": list(os.getloadavg()),
                    "network": {"rx": round(rx), "tx": round(tx)},
                    "process_cpu": sorted(rows, key=lambda r: r["cpu"], reverse=True)[:8],
                    "process_memory": sorted(rows, key=lambda r: r["rss"], reverse=True)[:8],
                    "docker": containers(),
                }
                with self.lock:
                    self.snapshot = snapshot
                    self.sample_time = time.monotonic()
            except (OSError, psutil.Error) as exc:
                print(f"Sampling failed: {exc}", flush=True)


def main():
    parser = argparse.ArgumentParser()
    parser.add_argument("--bind", default="127.0.0.1")
    parser.add_argument("--port", type=int, default=8765)
    parser.add_argument("--disk", default="/")
    args = parser.parse_args()
    sampler = Sampler(args.disk)
    threading.Thread(target=sampler.run, daemon=True).start()

    class Handler(BaseHTTPRequestHandler):
        def do_GET(self):
            if self.path != "/metrics":
                self.send_error(404)
                return
            with sampler.lock:
                snapshot = sampler.snapshot
                sample_time = sampler.sample_time
            if snapshot is None or time.monotonic() - sample_time > 20:
                self.send_error(503)
                return
            body = json.dumps(snapshot, ensure_ascii=True, allow_nan=False).encode()
            self.send_response(200)
            self.send_header("Content-Type", "application/json")
            self.send_header("Content-Length", str(len(body)))
            self.end_headers()
            self.wfile.write(body)

        def log_message(self, format, *args):
            pass

    print(f"Metrics listening on {args.bind}:{args.port}", flush=True)
    ThreadingHTTPServer((args.bind, args.port), Handler).serve_forever()


if __name__ == "__main__":
    main()
