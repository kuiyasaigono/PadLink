"""Local video load test: python hq_check.py ./receiver05

Use an isolated preview and a separate muted /obs Chromium context.
Only synthetic JPEG calibration data goes to localhost. No audio packets.
The reported draw rate counts JavaScript renderImage completions, not display
refreshes. Performance varies with hardware and environment.
"""
import argparse
import io
import os
from pathlib import Path
import socket
import struct
import subprocess
import tempfile
import threading
import time

from PIL import Image, ImageDraw, JpegImagePlugin
from playwright.sync_api import sync_playwright
from loop_check import BASE, CLOCK, HOST, PORT, find_chromium, status

W, H = 854, 480
FPS, DURATION = 30, 5
UDP = (HOST, 32145)


def fixture(phase, level=32):
    # Synthetic moving colour tiles plus a neutral calibration patch.
    image = Image.new("RGB", (W, H))
    draw = ImageDraw.Draw(image)
    for j in range(15):
        for i in range(27):
            rgb = ((i*27+phase*7) % 256, (j*41+phase*9) % 256, (i*j*15+phase*13) % 256)
            draw.rectangle((i*32, j*32, i*32+31, j*32+31), fill=rgb)
    draw.rectangle((0, 0, 95, 95), fill=(level,)*3)
    for k in range(25):
        x, y = (k*73+phase*19) % (W-34), 110+(k*137) % 320
        draw.ellipse((x, y, x+32, y+32), outline=(246, 240, 220), width=3)
    out = io.BytesIO()
    image.save(out, format="JPEG", quality=85, subsampling=1)
    jpeg = out.getvalue()
    with Image.open(io.BytesIO(jpeg)) as sample:
        assert sample.size == (W, H) and JpegImagePlugin.get_sampling(sample) == 1
    parts = [jpeg[n:n+1200] for n in range(0, len(jpeg), 1200)]
    assert len(parts) * FPS <= 1200, "fixture exceeds Wii U video budget"
    return parts


def send(udp, seq, parts):
    for i, data in enumerate(parts):
        pkt = struct.pack("!4sIHH", b"PAD1", seq, i, len(parts)) + data
        if udp.sendto(pkt, UDP) != len(pkt):
            raise OSError("incomplete datagram")


def snapshot(page):
    return page.evaluate("""() => ({
      displayed, tone, active: !document.hidden, ended,
      size: [canvas.width, canvas.height],
      patch: Array.from(ctx.getImageData(40,40,1,1).data),
      waiting: !el('wait').hidden, hasImage: !!raw
    })""")


def check_patch(pages, expected):
    for page in pages.values():
        page.wait_for_function("""target => raw && tone===100 &&
            Math.abs(ctx.getImageData(40,40,1,1).data[0]-target)<=3""",
            arg=expected, timeout=3000, polling=25)
        s = snapshot(page)
        assert s["size"] == [W, H] and s["tone"] == 100 and s["patch"][3] == 255, s
        assert not s["waiting"] and not s["ended"], s


def test(browser, udp, fixtures):
    errors, pages = [], {}
    for name, path in (("obs", "obs?mute=1&decode=canvas"), ("preview", "")):
        context = browser.new_context(viewport={"width":1280,"height":1000},
                                      service_workers="block")
        context.route("**/*", lambda route: route.continue_()
                      if route.request.url.startswith(BASE) else route.abort())
        page = context.new_page()
        pages[name] = page
        page.on("pageerror", lambda error,k=name: errors.append(f"{k}: {error}"))
        res = page.goto(BASE+path, wait_until="domcontentloaded", timeout=5000)
        assert res.status == 200
        page.wait_for_function("generation>0 && !ended", timeout=4000, polling=25)
    preview = pages["preview"]
    preview.bring_to_front()
    udp.sendto(b"PLT107 START", UDP)
    send(udp, 1, fixtures[0])
    check_patch(pages, 99)  # sRGB 32 -> 99
    preview.wait_for_timeout(100)
    before = {k: snapshot(p) for k,p in pages.items()}
    assert before["preview"]["active"], before
    initial = status()["Frames"]
    count = DURATION * FPS
    timing = {}

    def transmit():
        try:
            start = CLOCK()
            for n in range(count):
                send(udp, 2+n, fixtures[n % len(fixtures)])
                time.sleep(max(0, start+(n+1)/FPS-CLOCK()))
            timing["duration"] = CLOCK()-start
        except Exception as exc:
            errors.append(repr(exc))

    tx = threading.Thread(target=transmit, daemon=True)
    tx.start()
    while tx.is_alive():
        preview.wait_for_timeout(40)
    tx.join()
    assert not errors, errors
    sample = status()
    # Give the final pending decode one opportunity to finish.
    preview.wait_for_timeout(120)
    after = {k: snapshot(p) for k,p in pages.items()}
    received = status()["Frames"]-initial
    draws = {k:s["displayed"]-before[k]["displayed"] for k,s in after.items()}
    elapsed = timing["duration"]
    print(f"854x480 4:2:2 Q85, {elapsed:.3f}s; UDP sent {count} ({count/elapsed:.2f} fps), "
          f"completed {received} ({received/elapsed:.2f} fps), rolling FPS {sample['FPS']}")
    for k,v in draws.items():
        print(f"{k} displayed {v} ({v/elapsed:.2f} fps), tone {after[k]['tone']}%")
        assert v > 0 and not after[k]["ended"] and after[k]["tone"] == 100, after[k]
    assert sample["AudioPackets"] == 0 and received > 0
    assert after["preview"]["active"] and not errors, (after,errors)
    switch = CLOCK()
    udp.sendto(b"PLT107 SWITCH", UDP)
    for page in pages.values():
        page.wait_for_function("!raw && !el('wait').hidden", timeout=3000, polling=25)
        s = snapshot(page)
        assert s["patch"][3] == 0 and not s["ended"], s
    switched = status()
    assert switched["TestText"] == "07 SWITCH" and switched["FPS"] == 0 and switched["VideoAge"] < 0
    print(f"Clear on 07 SWITCH observed on both canvases within {(CLOCK()-switch)*1000:.0f}ms")
    udp.sendto(b"PLT107 START", UDP)
    send(udp, 1, fixture(0, 128))
    check_patch(pages, 188)  # New neutral patch confirms no stale image.
    restarted = status()
    assert restarted["Frames"] == switched["Frames"]+1 and restarted["TestText"]=="07 START"
    assert not restarted["AudioPackets"] and not errors, errors
    print("PASS same UDP port, sequence 1 after 07 START, new sRGB patch on both pages")


def main():
    parser = argparse.ArgumentParser()
    parser.add_argument("receiver", type=Path)
    args = parser.parse_args()
    fixtures = [fixture(i) for i in range(24)]
    sizes = [sum(map(len, v)) for v in fixtures]
    print(f"Calibration JPEG size {min(sizes)}…{max(sizes)} bytes")
    with socket.socket() as probe:
        probe.settimeout(.3)
        if probe.connect_ex((HOST, PORT)) == 0:
            raise RuntimeError("Port 32146 already occupied")
    with socket.socket(socket.AF_INET,socket.SOCK_DGRAM) as probe:
        probe.bind(UDP)
    with tempfile.TemporaryDirectory() as config:
        proc = subprocess.Popen([str(args.receiver.resolve())],
            env={**os.environ, "XDG_CONFIG_HOME":config, "APPDATA":config})
        try:
            for _ in range(60):
                assert proc.poll() is None, proc.returncode
                try:
                    status()
                    break
                except OSError:
                    time.sleep(.05)
            else:
                raise RuntimeError("No receiver")
            with sync_playwright() as pw, socket.socket(socket.AF_INET,socket.SOCK_DGRAM) as udp:
                browser = pw.chromium.launch(executable_path=find_chromium(pw), headless=True,
                    args=["--disable-background-networking", "--disable-component-update",
                          "--disable-sync", "--no-first-run", "--mute-audio",
                          "--host-resolver-rules=MAP * ~NOTFOUND, EXCLUDE 127.0.0.1"])
                try:
                    test(browser,udp,fixtures)
                finally:
                    browser.close()
            assert proc.poll() is None,proc.returncode
        finally:
            if proc.poll() is None:
                proc.terminate()
                try:
                    proc.wait(timeout=2)
                except subprocess.TimeoutExpired:
                    proc.kill()
                    proc.wait()


if __name__=="__main__":
    main()
