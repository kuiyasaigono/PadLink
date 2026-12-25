"""Local integration test. Usage: python loop_check.py ./receiver05 [--shots DIR]

Uses localhost only. No audio packets, no sound, no external browser destinations.
"""
import argparse
import tempfile
import os
import http.client
import io
import json
from pathlib import Path
import socket
import struct
import subprocess
import threading
import time

from PIL import Image, ImageDraw
from playwright.sync_api import sync_playwright

HOST = "127.0.0.1"
PORT = 32146
BASE = f"http://{HOST}:{PORT}/"
W, H = 480, 270
CLOCK = time.monotonic
PATCHES = [0, 32, 128, 255]


def fixture():
    im = Image.new("RGB", (W, H))
    d = ImageDraw.Draw(im)
    for i, grey in enumerate(PATCHES):
        d.rectangle((i*120, 0, i*120+119, H-1), fill=(grey,)*3)
    out = io.BytesIO()
    im.save(out, format="JPEG", quality=95, subsampling=0)
    data = out.getvalue()
    return [data[i:i+1200] for i in range(0, len(data), 1200)]


def transmit(stop, errors):
    try:
        chunks = fixture()
        seq = 1
        with socket.socket(socket.AF_INET, socket.SOCK_DGRAM) as udp:
            while not stop.is_set():
                for i, chunk in enumerate(chunks):
                    pkt = struct.pack("!4sIHH", b"PAD1", seq, i, len(chunks)) + chunk
                    assert udp.sendto(pkt, (HOST, 32145)) == len(pkt)
                seq += 1
                stop.wait(.08)
    except Exception as err:
        errors.append(f"UDP sender {err!r}")


def status():
    c = http.client.HTTPConnection(HOST, PORT, timeout=1.5)
    try:
        c.request("GET", "/status")
        response = c.getresponse()
        assert response.status == 200, response.status
        return json.loads(response.read())
    finally:
        c.close()


def expected(tone):
    def one(px):
        x = px / 255
        y = 12.92*x if x <= .0031308 else 1.055*x**(1/2.4)-.055
        return int(255*(x+(y-x)*tone/100) + .5)
    return [one(px) for px in PATCHES]


def samples(page):
    return page.evaluate("""() => {
      let c = document.querySelector('canvas');
      if (!c) return null;
      let ctx = c.getContext('2d');
      if (!ctx) throw Error('No 2D canvas');
      return [c.width,c.height,...[1,3,5,7].map(k =>
        Array.from(ctx.getImageData(c.width*k/8,c.height/2,1,1).data))];
    }""")


def matches(actual, tone):
    return (actual and actual[:2] == [W, H] and
            all(px[3] == 255 and all(abs(v-goal) <= 3 for v in px[:3])
                for px, goal in zip(actual[2:], expected(tone))))


def slider_state(page):
    return page.evaluate("""() => ['tone','volume'].map(name => {
      const input = document.getElementById(name);
      return input ? [input.type,+input.min,+input.max,+(input.step||1),+input.value] : null;
    })""")


def slide(page, name, value):
    page.locator("#"+name).evaluate("""(input, value) => {
      input.value = String(value);
      for (const event of ['input','change']) input.dispatchEvent(new Event(event,{bubbles:true}));
    }""", value)
    assert page.locator("#"+name).input_value() == str(value)


def check_screen(pages, tone, timeout=4):
    t0 = CLOCK()
    while True:
        observed = {k: samples(p) for k,p in pages.items()}
        if all(matches(v, tone) for v in observed.values()):
            print(f"PASS tone {tone:3}% after {CLOCK()-t0:.2f}s", {k:[p[0] for p in x[2:]] for k,x in observed.items()}, flush=True)
            return
        if CLOCK()-t0 > timeout:
            raise AssertionError((f"expected tones {expected(tone)}", observed, {k:slider_state(p) for k,p in pages.items()}))
        time.sleep(.10)


def check(browser, shots, errors):
    pages = {}
    for name, path in (("preview",""), ("OBS", "obs?mute=1&decode=canvas")):
        # Chromium / OBS do not share origin storage in real use.
        context = browser.new_context(viewport={"width":1280,"height":1000}, service_workers="block")
        context.route("**/*", lambda route: route.continue_() if route.request.url.startswith(BASE) else route.abort())
        page = context.new_page()
        pages[name] = page
        page.on("pageerror",lambda error,k=name:errors.append(f"{k} pageerror: {error}"))
        def console(msg, k=name):
            if msg.type in ("error","warning"):
                print(k, msg.type, msg.text, msg.location.get("url",""), flush=True)
                if msg.type == "error" and not msg.location.get("url","").endswith("/favicon.ico"):
                    errors.append(f"{k} {msg.text}")
        page.on("console", console)
        response = page.goto(BASE+path, wait_until="domcontentloaded", timeout=5000)
        assert response.status == 200, response.status
        page.wait_for_selector("canvas",timeout=3500)
    preview = pages["preview"]
    preview.bring_to_front()
    try:
        check_screen(pages,100)
        tone, volume = slider_state(preview)
        print("Preview slider ranges and defaults", tone, volume, flush=True)
        assert tone == ["range",0,100,1,100], tone
        assert volume[:3] == ["range",0,400] and volume[4] == 100, volume
        for tone, volume in [(0,200),(50,400),(100,150)]:
            slide(preview,"volume",volume)
            slide(preview,"tone",tone)
            check_screen(pages,tone)
            print("OBS slider state (diagnostic only)",slider_state(pages["OBS"]),flush=True)
            assert not errors, errors
        preview.locator("#save").click()
        preview.wait_for_function("document.getElementById('saveMsg').textContent.includes('保存しました')")
        with preview.expect_download() as dl:
            preview.locator("#shot").click()
        saved = Image.open(dl.value.path())
        assert saved.size==(480,270)
        assert [saved.getpixel((k,135))[0] for k in [60,180,300,420]]==expected(100)
        print("PASS explicit save and corrected screenshot PNG")
        s = status()
        print("Receiver status:",s,flush=True)
        assert s["Frames"] > 0 and s["Width"] == W and s["Height"] == H
        assert not s["AudioPackets"]
        assert not errors, errors
    finally:
        if shots:
            shots.mkdir(parents=True,exist_ok=True)
            for name,page in pages.items():
                page.screenshot(path=str(shots/f"{name}.png"),full_page=True)


def find_chromium(pw):
    paths = [Path(os.getenv("CHROMIUM_PATH","")), Path(pw.chromium.executable_path)]
    for folder in [Path(__file__).resolve().parent/"loop_browsers", Path.home()/".cache/ms-playwright"]:
        for filename in ("chrome-headless-shell","headless_shell","chrome"):
            paths.extend(sorted(folder.glob("chromium*/*/"+filename),reverse=True))
    paths.extend(map(Path,["/usr/lib/chromium/chromium","/opt/google/chrome/chrome","/usr/bin/chromium"]))
    for path in paths:
        if path.is_file() and os.access(path, os.X_OK):
            check=subprocess.run([str(path),"--version"],text=True,capture_output=True,timeout=5)
            if not check.returncode:
                print("Using",path,check.stdout.strip(),flush=True)
                return str(path)
    raise RuntimeError("Chromium not available; set CHROMIUM_PATH")


def main():
    parser = argparse.ArgumentParser()
    parser.add_argument("receiver",type=Path)
    parser.add_argument("--shots",type=Path)
    args = parser.parse_args()
    errors = []
    stop = threading.Event()
    with socket.socket() as temporary:
        temporary.settimeout(.2)
        if temporary.connect_ex((HOST,PORT)) == 0:
            raise RuntimeError("Port 32146 already has a receiver")
    with socket.socket(socket.AF_INET,socket.SOCK_DGRAM) as temporary:
        temporary.bind((HOST, 32145))
    temp=tempfile.TemporaryDirectory()
    proc = subprocess.Popen([str(args.receiver.resolve())],env={**os.environ,"XDG_CONFIG_HOME":temp.name,"APPDATA":temp.name})
    try:
        for _ in range(60):
            assert proc.poll() is None, f"receiver failed: {proc.returncode}"
            try:
                status()
                break
            except OSError:
                time.sleep(.05)
        else:
            raise RuntimeError("No localhost /status after 3 seconds")
        with sync_playwright() as pw:
            browser = pw.chromium.launch(executable_path=find_chromium(pw),headless=True,
                args=["--disable-background-networking","--disable-component-update","--disable-sync","--no-first-run","--mute-audio","--host-resolver-rules=MAP * ~NOTFOUND, EXCLUDE 127.0.0.1"])
            tx = threading.Thread(target=transmit,args=(stop,errors),daemon=True)
            tx.start()
            try:
                check(browser,args.shots,errors)
            finally:
                stop.set()
                tx.join(timeout=1)
                browser.close()
        assert proc.poll() is None and not errors, (proc.returncode,errors)
        print("PASS UDP to Go to preview and separate OBS browser, endpoints preserved, no JS errors")
    finally:
        stop.set()
        if proc.poll() is None:
            proc.terminate()
            try:proc.wait(timeout=2)
            except subprocess.TimeoutExpired:
                proc.kill()
                proc.wait()


if __name__ == "__main__":
    main()
