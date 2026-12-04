#!/usr/bin/env python3
"""Replay a native Gfx call trace in Chrome's WebGPU and compare with the native run.

usage: run_replay.py CHROME CHROMEDRIVER TRACE.jsonl [--wgsl DIR] [--refused TEXT]... [--no-table]

--refused names a documented WebGPU refusal (docs/webgpu.md#refusals) the
trace must hit where native succeeded; see replay() in tests/web/replay.js.
--no-table skips the invalid-input table (run it once per CI job).

Serves the repository over loopback, drives Chrome through chromedriver's
WebDriver protocol, runs tests/web/replay.html and exits nonzero on any
difference. Standard library only.
"""
import argparse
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


FP = 65536
FOCUSED, CAPTURED, RAW, CLOCK_BROWSER = 1, 2, 4, 24
MOTION, BUTTON, EPOCH = 1, 2, 3
KEY_DOWN, KEY_UP, TEXT_CHAR, MOUSE_BUTTON = 3, 4, 5, 6


def js(call, expr, *args):
    return call("POST", "/execute/async", {"script": f"""
        const done = arguments[arguments.length - 1];
        Promise.resolve().then(() => {expr}).then(done, e => done({{ error: String(e && e.stack || e) }}));
    """, "args": list(args)})


def input_cases(call):
    """Trusted pointer and key actions against the canvas at (20, 20, 200x150).
    Every expectation below is derived from the action script."""
    out = []
    check = lambda name, ok, got="": out.append((name, bool(ok), got))
    setup = js(call, "window.hgfxInput.inputSetup()")
    if "error" in setup:
        return [("setup", False, setup["error"])]
    move = lambda x, y, origin="viewport": {"type": "pointerMove", "duration": 0, "x": x, "y": y, "origin": origin}
    rel = [(7, 3), (-4, 9)]
    call("POST", "/actions", {"actions": [{"type": "pointer", "id": "mouse", "parameters": {"pointerType": "mouse"},
        "actions": [move(5, 5), move(60, 50), *[move(x, y, "pointer") for x, y in rel],
                    {"type": "pointerDown", "button": 0}, move(11, 0, "pointer"),
                    {"type": "pointerDown", "button": 2}, move(0, -6, "pointer"),
                    {"type": "pointerUp", "button": 2}, {"type": "pointerUp", "button": 0},
                    move(400, 300), move(100, 100)]}]})
    call("POST", "/actions", {"actions": [{"type": "key", "id": "kbd", "actions": [
        {"type": "keyDown", "value": "w"}, {"type": "keyUp", "value": "w"},
        {"type": "keyDown", "value": "a"}, {"type": "keyUp", "value": "a"}]}]})
    call("DELETE", "/actions")
    d = js(call, "window.hgfxInput.inputDrain()")
    if "error" in d:
        return out + [("drain", False, d["error"])]
    sm = d["samples"]
    # Collapse runs of motion into segments, keeping their deltas.
    shape, segs = [], []
    for x in sm:
        if x["kind"] == MOTION:
            if not shape or shape[-1] != "M":
                shape.append("M"); segs.append([])
            segs[-1].append((x["dx"], x["dy"]))
        elif x["kind"] == BUTTON:
            shape.append(f"B{x['code']}{x['value']}")
        else:
            shape.append(f"E{x['epoch']}:{x['flags']}")
    want = ["E1:1", "M", "B01", "M", "B11", "M", "B10", "B00", "E2:0", "E3:1", "M"]
    check("order: enter, motion, chorded edges in place, leave and re-enter epochs", shape == want, f"{shape} want {want}")
    if shape == want:
        check("relative motion is the scripted delta in 16.16",
              segs[0][1:] == [(x * FP, y * FP) for x, y in rel] and segs[1] == [(11 * FP, 0)] and segs[2] == [(0, -6 * FP)],
              str(segs))
    dated = [x for x in sm if x["kind"] != EPOCH]
    check("motion and edges carry the browser clock, focus, and no raw flag",
          dated and all(x["flags"] == FOCUSED | CLOCK_BROWSER for x in dated), str({x["flags"] for x in dated}))
    t = [x["time_ns"] for x in sm if x["time_ns"]]
    check("timestamps are nondecreasing on one clock", t and t == sorted(t), str(t[:6]))
    cur, stamped = 0, True
    for x in sm:
        if x["kind"] == EPOCH:
            cur = x["epoch"]
        stamped = stamped and x["epoch"] == cur
    check("every sample carries the epoch of the boundary before it", stamped, str([x["epoch"] for x in sm]))
    check("metadata: epoch 3, focused, nothing dropped", d["meta"] == {"dropped": 0, "epoch": 3, "flags": FOCUSED}, str(d["meta"]))
    ev = [(e["kind"], e["code"], e["value"]) for e in d["events"] if e["kind"] in (KEY_DOWN, KEY_UP, TEXT_CHAR, MOUSE_BUTTON)]
    want_ev = [(MOUSE_BUTTON, 0, 1), (MOUSE_BUTTON, 1, 1), (MOUSE_BUTTON, 1, 0), (MOUSE_BUTTON, 0, 0),
               (KEY_DOWN, 0x1A, 1), (TEXT_CHAR, 0x1A, ord("w")), (KEY_UP, 0x1A, 0),
               (KEY_DOWN, 0x04, 1), (TEXT_CHAR, 0x04, ord("a")), (KEY_UP, 0x04, 0)]
    check("discrete events: button bit indices, HID key usages, text", ev == want_ev, f"{ev}")
    tm = [e["time_ms"] for e in d["events"]]
    check("event times are nondecreasing", tm == sorted(tm), str(tm))
    sum_dx = sum(x["dx"] for x in sm if x["kind"] == MOTION)
    check("raw mouse accumulates every canvas motion and reports no held button",
          d["raw"][0] == sum_dx and d["raw"][4] == 0, f"{d['raw']} vs dx {sum_dx}")
    f = js(call, "window.hgfxInput.inputFlood(600)")
    xs = f.get("samples", [])
    check("overflow keeps the newest 512 and counts 88 drops",
          len(xs) == 512 and f["meta"]["dropped"] == 88 and xs[0]["dx"] == 89 * FP and xs[-1]["dx"] == 600 * FP
          and xs[-1]["dy"] == -600 * FP, f"{len(xs)} {f.get('meta')} {xs[:1]}")
    g = js(call, "window.hgfxInput.inputFlood(20, 8)")
    xs = g.get("samples", [])
    check("bounded caller storage drains in order across polls",
          g.get("polls") == 3 and [x["dx"] // FP for x in xs] == list(range(1, 21)) and g["meta"]["dropped"] == 88,
          f"{g.get('polls')} {[x['dx'] // FP for x in xs]}")
    # Pointer lock needs transient activation: click the canvas, then lock.
    call("POST", "/actions", {"actions": [{"type": "pointer", "id": "mouse", "parameters": {"pointerType": "mouse"},
        "actions": [move(80, 80), {"type": "pointerDown", "button": 0}, {"type": "pointerUp", "button": 0}]}]})
    js(call, "window.hgfxInput.inputDrain()")
    lk = js(call, "window.hgfxInput.inputLock()")
    call("POST", "/actions", {"actions": [{"type": "pointer", "id": "mouse", "parameters": {"pointerType": "mouse"},
        "actions": [move(5, 2, "pointer")]}]})
    ul = js(call, "window.hgfxInput.inputUnlock()")
    d = js(call, "window.hgfxInput.inputDrain()")
    sm = d.get("samples", [])
    shape = [(x["kind"], x["flags"] & ~RAW) for x in sm]
    raw = sm[0]["flags"] & RAW if sm else 0
    check("pointer lock: captured epoch, locked motion, release epoch "
          f"({'unadjusted' if raw else 'unadjusted movement unsupported, RAW clear'})",
          lk.get("locked") == "hgfx-input" and ul.get("locked") is None
          and shape == [(EPOCH, FOCUSED | CAPTURED), (MOTION, FOCUSED | CAPTURED | CLOCK_BROWSER), (EPOCH, FOCUSED)]
          and (sm[1]["dx"], sm[1]["dy"]) == (5 * FP, 2 * FP) and sm[2]["epoch"] == sm[0]["epoch"] + 1,
          f"{lk} {ul} {sm}")
    return out


def main():
    ap = argparse.ArgumentParser(usage=__doc__)
    ap.add_argument("chrome")
    ap.add_argument("driver")
    ap.add_argument("trace")
    ap.add_argument("--wgsl", default=os.path.join(ROOT, "shaders/out/wgsl"))
    ap.add_argument("--refused", action="append", default=[])
    ap.add_argument("--no-table", action="store_true")
    a = ap.parse_args()
    chrome, driver, trace, wgsl = a.chrome, a.driver, a.trace, a.wgsl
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
                window.hgfxReplay('/trace.jsonl', arguments[0], arguments[1], arguments[2]).then(done,
                    e => done({ failures: [{ op: 'exception', why: String(e && e.stack || e) }], log: [] }));
            """, "args": [wgsl_url, variant, a.refused]})
        inputs = [] if a.no_table else input_cases(lambda m, path, body=None: wd(base, m, s + path, body))
        table = [] if a.no_table else wd(base, "POST", s + "/execute/async", {"script": """
            const done = arguments[arguments.length - 1];
            window.hgfxInvalid(arguments[0]).then(done,
                e => done([{ name: 'exception', ok: false, got: String(e && e.stack || e), want: '', why: '' }]));
        """, "args": ["/shaders/out/wgsl"]})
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
        print(f"variant {variant or 'as-traced'}: adapter {json.dumps(result.get('adapter'))}")
        for r in result["log"]:
            if "refused" in r or "skipped" in r:
                print(f"  line {r['line']:>3} {r['op']}: {r.get('refused') and 'refused: ' + r['refused'] or 'skipped: ' + r['skipped']}")
                continue
            print(f"  line {r['line']:>3} {r['op']}{' msaa' if r['msaa'] else ''}: "
                  f"{r['over']}/{r['pixels']} px over 1 (allowed {r['allowed']}), worst {r['worst']}")
        for f in result["failures"]:
            print(f"  FAIL line {f.get('line', '-')} {f['op']}: {f['why']}")
        failed += len(result["failures"])
    if not a.no_table:
        print("input queue (WebDriver actions):")
        for name, ok, got in inputs:
            failed += 0 if ok else 1
            print(f"  {'ok  ' if ok else 'FAIL'} {name}" + ("" if ok else f": {got}"))
    if not a.no_table:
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
