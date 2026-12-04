#!/usr/bin/env python3
"""Replay a native Gfx call trace in Chrome's WebGPU and compare with the native run.

usage: run_replay.py CHROME CHROMEDRIVER TRACE.jsonl [WGSL_DIR]

Serves the repository over loopback, drives Chrome through chromedriver's
WebDriver protocol, runs tests/web/replay.html and exits nonzero on any
difference. Standard library only.
"""
import functools
import http.server
import json
import os
import socket
import subprocess
import sys
import threading
import time
import urllib.request

VARIANTS = [None, "dispatch_indirect", "split_push"]
ROOT = os.path.dirname(os.path.dirname(os.path.dirname(os.path.abspath(__file__))))


def free_port():
    with socket.socket() as s:
        s.bind(("127.0.0.1", 0))
        return s.getsockname()[1]


class Handler(http.server.SimpleHTTPRequestHandler):
    trace = None

    def translate_path(self, path):
        if path.split("?")[0] == "/trace.jsonl":
            return self.trace
        return super().translate_path(path)

    def end_headers(self):
        self.send_header("Cache-Control", "no-store")
        super().end_headers()

    def log_message(self, *args):
        pass


Handler.extensions_map = {**http.server.SimpleHTTPRequestHandler.extensions_map,
                          ".js": "text/javascript", ".wasm": "application/wasm"}


def wd(base, method, path, body=None, timeout=600):
    data = None if body is None else json.dumps(body).encode()
    req = urllib.request.Request(base + path, data=data, method=method,
                                 headers={"Content-Type": "application/json"})
    try:
        with urllib.request.urlopen(req, timeout=timeout) as r:
            return json.load(r)["value"]
    except urllib.error.HTTPError as e:
        raise RuntimeError(f"webdriver {method} {path}: {e.read().decode()[:2000]}") from None


def main():
    if len(sys.argv) not in (4, 5):
        print(__doc__, file=sys.stderr)
        return 2
    chrome, driver, trace = sys.argv[1:4]
    wgsl = sys.argv[4] if len(sys.argv) == 5 else os.path.join(ROOT, "shaders/out/wgsl")
    Handler.trace = os.path.abspath(trace)
    http_port = free_port()
    server = http.server.ThreadingHTTPServer(("127.0.0.1", http_port), functools.partial(Handler, directory=ROOT))
    threading.Thread(target=server.serve_forever, daemon=True).start()
    wd_port = free_port()
    proc = subprocess.Popen([driver, f"--port={wd_port}"], stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)
    base = f"http://127.0.0.1:{wd_port}"
    session = None
    try:
        for _ in range(100):
            try:
                wd(base, "GET", "/status", timeout=2)
                break
            except Exception:
                time.sleep(0.1)
        caps = {"capabilities": {"alwaysMatch": {"browserName": "chrome", "goog:chromeOptions": {
            "binary": chrome,
            # SwiftShader Vulkan for WebGPU and the compositor: on a host without
            # a GPU, presenting a WebGPU canvas through the default GL
            # compositor loses the device (no shared-image backing).
            "args": ["--headless=new", "--enable-unsafe-webgpu", "--enable-unsafe-swiftshader",
                     "--use-vulkan=swiftshader", "--enable-features=Vulkan", "--use-angle=vulkan"],
        }}}}
        session = wd(base, "POST", "/session", caps)["sessionId"]
        s = f"/session/{session}"
        wd(base, "POST", s + "/timeouts", {"script": 600000})
        wd(base, "POST", s + "/url", {"url": f"http://127.0.0.1:{http_port}/tests/web/replay.html"})
        for _ in range(100):
            if wd(base, "POST", s + "/execute/sync", {"script": "return !!window.hgfxReady", "args": []}):
                break
            time.sleep(0.1)
        wgsl_url = "/" + os.path.relpath(os.path.abspath(wgsl), ROOT)
        results = {}
        for variant in VARIANTS:
            results[variant] = wd(base, "POST", s + "/execute/async", {"script": """
                const done = arguments[arguments.length - 1];
                window.hgfxReplay('/trace.jsonl', arguments[0], arguments[1]).then(done,
                    e => done({ failures: [{ op: 'exception', why: String(e && e.stack || e) }], log: [] }));
            """, "args": [wgsl_url, variant]})
        table = wd(base, "POST", s + "/execute/async", {"script": """
            const done = arguments[arguments.length - 1];
            window.hgfxInvalid(arguments[0]).then(done,
                e => done([{ name: 'exception', ok: false, got: String(e && e.stack || e), want: '', why: '' }]));
        """, "args": [wgsl_url]})
    finally:
        if session:
            try:
                wd(base, "DELETE", f"/session/{session}", timeout=30)
            except Exception:
                pass
        proc.terminate()
        proc.wait(timeout=30)
        server.shutdown()
    failed = 0
    for variant, result in results.items():
        print(f"variant {variant or 'as-traced'}:")
        for r in result["log"]:
            print(f"  line {r['line']:>3} {r['op']}{' msaa' if r['msaa'] else ''}: "
                  f"{r['over']}/{r['pixels']} px over 1 (allowed {r['allowed']}), worst {r['worst']}")
        for f in result["failures"]:
            print(f"  FAIL line {f.get('line', '-')} {f['op']}: {f['why']}")
        failed += len(result["failures"])
    print("invalid-input table:")
    for t in table:
        if not t["ok"]:
            failed += 1
        print(f"  {'ok  ' if t['ok'] else 'FAIL'} {t['name']}: {t['got']}"
              + ("" if t["ok"] else f" (want {t['want']})") + (f" -- {t['why']}" if t["why"] else ""))
    print("REPLAY " + ("PASSED" if not failed else f"FAILED ({failed})"))
    return 0 if not failed else 1


if __name__ == "__main__":
    sys.exit(main())
