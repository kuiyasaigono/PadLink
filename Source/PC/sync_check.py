"""Check sync.html locally with a silent, deterministic two-patch WebM.

Run with Python 3, Playwright, Chromium and ffmpeg (libvpx).
Set CHROMIUM_PATH if the browser is not installed by Playwright.
No server or receiver is required. The temporary video has no audio stream.
"""
import os
from pathlib import Path
import subprocess
from tempfile import TemporaryDirectory

from playwright.sync_api import sync_playwright

RATE = 60
FRAMES = 48
# Zero-based first frame of each transition on the left and right.
CHANGES = [(3, 6), (14, 20), (31, 35), (44, 41)]


def make_video(path):
    data = bytearray()
    for index in range(FRAMES):
        left, right = [sum(index >= pair[side] for pair in CHANGES) % 2 for side in (0, 1)]
        a = bytes((240, 80, 40) if left else (8, 8, 8))
        b = bytes((30, 235, 110) if right else (8, 8, 8))
        data.extend((a*80 + b*80)*90)
    subprocess.run(
        ["ffmpeg", "-v", "error", "-nostdin", "-f", "rawvideo", "-pix_fmt", "rgb24",
         "-video_size", "160x90", "-framerate", str(RATE), "-i", "pipe:0", "-an",
         "-c:v", "libvpx", "-threads", "1", "-g", "12", "-pix_fmt", "yuv420p", str(path)],
        input=data, check=True,
    )


def check(page, path):
    page.set_default_timeout(5000)
    page.goto(Path(__file__).with_name("sync.html").resolve().as_uri())
    text = lambda name: page.locator("#" + name).inner_text()
    click = lambda name: page.locator("#" + name).click()
    page.locator("#calc summary").click()
    for fps, n, label in [("60", 3, 50), ("30", 3, 100), ("59.94005994005994", 10, 167)]:
        page.select_option("#rate", fps)
        page.fill("#frames", str(n))
        for side, name in [("1", "キャプボ"), ("-1", "PadLink")]:
            page.select_option("#earlier", side)
            assert text("manualResult") == f"{name}を {label} ms 遅らせる", text("manualResult")
    page.fill("#frames", "0")
    assert "補正なし" in text("manualResult")
    for bad in ["", "-1", "601", "1.5"]:
        page.fill("#frames", bad)
        assert "整数" in text("manualResult")
    page.locator("#calc summary").click()
    page.select_option("#rate", str(RATE))
    print("PASS manual directions, 60/30/59.94 fps, zero and invalid counts")
    page.set_input_files("#file", path)

    def sample(index):
        page.wait_for_function("""idx=>{
            const v=document.querySelector('#movie'),s=document.querySelector('#seek');
            return !s.disabled && Number(s.value)===idx && v.paused &&
                   !v.seeking && v.readyState>=2 && !document.querySelector('#card').disabled;
        }""", arg=index)
        # Read actual decoded pixels, not just the slider's target time.
        pair = page.evaluate("""()=>{
            const v=document.getElementById('movie'),c=document.createElement('canvas');
            c.width=160;c.height=90;
            const ctx=c.getContext('2d',{willReadFrequently:true});
            ctx.drawImage(v,0,0,160,90);
            return [ctx.getImageData(40,45,1,1).data[0]>128,
                    ctx.getImageData(120,45,1,1).data[1]>128];
        }""")
        expected = [bool(sum(index >= p[side] for p in CHANGES) % 2) for side in (0, 1)]
        assert pair == expected, (index, pair, expected, text("position"))
        return pair

    previous = sample(0)
    assert page.locator("#prev").is_disabled()
    assert page.get_attribute("#seek", "max") == str(FRAMES-1)
    click("next")
    sample(1)
    click("prev")
    sample(0)
    transitions = [[], []]
    for index in range(1, FRAMES):
        if index % 2:
            click("next")
        else:
            page.keyboard.press("ArrowRight")
        now = sample(index)
        for side, button in enumerate(("card", "pad")):
            if now[side] == previous[side]:
                continue
            transitions[side].append(index)
            click(button)
            count = len(transitions[side])
            if count != len(transitions[1-side]):
                assert page.locator("#keep").is_disabled()
                continue
            delta = transitions[1][-1]-transitions[0][-1]
            name = "キャプボ" if delta > 0 else "PadLink"
            assert text("result") == f"{name}を {round(abs(delta)*1000/RATE)} ms 遅らせる"
            assert f"{abs(delta)} コマ" in text("detail")
            if count <= 3:
                click("keep")
                assert page.locator("#keep").is_disabled()
                assert f"確定済み {count} 回" in text("sampleInfo")
                assert text("result") == f"キャプボを {[50,75,67][count-1]} ms 遅らせる"
                if count == 3:
                    assert "3回の中央値" in text("detail")
                    assert "ばらつき" in text("sampleInfo")
                    click("undo")
                    assert text("result") == "キャプボを 75 ms 遅らせる"
                    click("clear")
                    assert page.locator("#undo").is_disabled()
                    assert "2か所" in text("result")
        previous = now
    assert list(zip(*transitions)) == CHANGES
    assert page.locator("#next").is_disabled()
    assert text("result") == "PadLinkを 50 ms 遅らせる"
    page.keyboard.press("ArrowLeft")
    sample(FRAMES-2)
    print("PASS actual decoded frames", list(zip(*transitions)), "3/6/4 median +67 ms, reverse -50 ms, undo and reset")


def main():
    errors = []
    with TemporaryDirectory() as temp, sync_playwright() as pw:
        path = Path(temp) / "two-patches.webm"
        make_video(path)
        browser = pw.chromium.launch(
            headless=True, executable_path=os.getenv("CHROMIUM_PATH") or None,
            args=["--disable-background-networking", "--disable-component-update", "--disable-sync",
                  "--no-first-run", "--mute-audio", "--host-resolver-rules=MAP * ~NOTFOUND"],
        )
        try:
            context = browser.new_context(offline=True, service_workers="block")
            page = context.new_page()
            page.on("pageerror", lambda error: errors.append(str(error)))
            page.on("request", lambda req: errors.append(req.url)
                    if req.url.startswith(("http:", "https:", "ws:", "wss:")) else None)
            check(page, path)
            assert not errors, errors
            print("PASS file:// only, offline, no page errors")
        finally:
            browser.close()


if __name__ == "__main__":
    main()
