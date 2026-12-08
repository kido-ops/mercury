#!/usr/bin/env python3
"""Stream a large HTTP file to stdout using parallel range requests.

    python3 tools/itch/stream.py URL | gunzip -c | itch_stats AAPL ...

Chunks are fetched concurrently but written strictly in order, with at most
`workers * 2` chunks held in memory, so a multi-gigabyte file streams through a
pipe without ever being written to disk. Progress goes to stderr.
"""
import sys
import time
import urllib.request
from concurrent.futures import ThreadPoolExecutor

CHUNK = 8 << 20
WORKERS = 6


def size_of(url):
    req = urllib.request.Request(url, method="HEAD")
    with urllib.request.urlopen(req, timeout=60) as r:
        return int(r.headers["Content-Length"])


def fetch(url, start, end, tries=6):
    for attempt in range(tries):
        try:
            req = urllib.request.Request(url, headers={"Range": f"bytes={start}-{end}"})
            with urllib.request.urlopen(req, timeout=120) as r:
                data = r.read()
            if len(data) == end - start + 1:
                return data
        except Exception:  # retry on any transient network error
            pass
        time.sleep(2 ** attempt)
    raise RuntimeError(f"failed to fetch bytes {start}-{end}")


def main():
    url = sys.argv[1]
    total = size_of(url)
    ranges = [(s, min(s + CHUNK, total) - 1) for s in range(0, total, CHUNK)]
    out = sys.stdout.buffer
    t0 = time.time()
    done = 0

    def emit(data):
        nonlocal done
        out.write(data)
        before, done = done, done + len(data)
        if done // (128 << 20) != before // (128 << 20):
            rate = done / (time.time() - t0) / 1e6
            eta = (total - done) / max(rate * 1e6, 1) / 60
            print(f"fetched {done / 1e9:.2f}/{total / 1e9:.2f} GB  {rate:.2f} MB/s  eta {eta:.0f} min",
                  file=sys.stderr, flush=True)

    # Keep at most 2 * WORKERS chunks in flight; write them strictly in order.
    with ThreadPoolExecutor(WORKERS) as pool:
        pending = []
        for rng in ranges:
            pending.append(pool.submit(fetch, url, *rng))
            if len(pending) >= WORKERS * 2:
                emit(pending.pop(0).result())
        for f in pending:
            emit(f.result())
    out.flush()
    print(f"fetched {done / 1e9:.2f} GB in {time.time() - t0:.0f}s", file=sys.stderr)


if __name__ == "__main__":
    main()
