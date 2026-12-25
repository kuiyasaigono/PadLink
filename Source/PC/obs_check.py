"""OBS-style Chromium checks: actual composited output, no sound or external sites.
Not OBS itself. Usage: CHROMIUM_PATH=/path/to/chromium python3 obs_check.py ./receiver
"""
import io
import os
import socket
import struct
from pathlib import Path
import subprocess
import sys
import tempfile
import time
import threading
from PIL import Image
from playwright.sync_api import sync_playwright
from hq_check import send, fixture, UDP
from loop_check import BASE, HOST, PORT, find_chromium, status

def launch(exe, config):
    proc = subprocess.Popen([str(exe)], env={**os.environ,"XDG_CONFIG_HOME":config,"APPDATA":config})
    try:
        for _ in range(60):
            assert proc.poll() is None
            try:
                status()
                return proc
            except OSError:
                time.sleep(.05)
        raise RuntimeError("localhost timeout")
    except BaseException:
        halt(proc)
        raise

def halt(proc):
    if proc.poll() is None:
        proc.terminate()
        proc.wait(timeout=3)

def obs_tab(browser, path, errors, emulate=False):
    context=browser.new_context(viewport={"width":854,"height":480},device_scale_factor=1,service_workers="block")
    if emulate:
        context.add_init_script("""{
          Object.defineProperty(window,'obsstudio',{value:{}});
          Object.defineProperty(document,'hidden',{get:()=>true});
        }""")
    context.add_init_script("""{
        window.canvasCalls=0;
        HTMLCanvasElement.prototype.getContext=function(){window.canvasCalls++;return null};
        Object.defineProperty(window,'ImageDecoder',{value:undefined});
        Object.defineProperty(window,'createImageBitmap',{value:undefined});
    }""")
    p=context.new_page()
    context.add_init_script("""{
      window.audioStreams=0;
      const fetchOriginal=window.fetch;
      window.fetch=async (...args)=>{
        const r=await fetchOriginal(...args);
        if(String(args[0]).startsWith('/audio')&&r.ok)window.audioStreams++;
        return r;
      };
    }""")
    p.on("pageerror",lambda e: errors.append(str(e)))
    resp=p.goto(BASE+path,wait_until="domcontentloaded",timeout=4000)
    assert resp.status==200
    p.wait_for_function('typeof video==="function"&&obs&&direct&&window.canvasCalls===0',timeout=3000)
    assert p.locator('header').is_hidden() and p.locator('footer').is_hidden()
    return p

def check_pixels(page, goal, timeout=5):
    end=time.monotonic()+timeout
    while time.monotonic()<end:
        page.wait_for_timeout(60)
        img=Image.open(io.BytesIO(page.screenshot(omit_background=True))).convert("RGBA")
        assert img.size==(854,480)
        pixel=img.getpixel((47,46))
        if max(abs(v-goal) for v in pixel[:3])<=3 and pixel[3]==255:
            print("PASS rendered image",page.url,"patch",pixel,flush=True)
            return
    raise AssertionError((goal,pixel,page.evaluate('({displayed, tone, direct, ended, n:picture.innerHTML, filter:picture.style.filter})')))

def clear_test(page):
    page.wait_for_function("!activeURL&&!picture.childElementCount",timeout=2500)
    page.wait_for_timeout(50)
    img=Image.open(io.BytesIO(page.screenshot(omit_background=True))).convert("RGBA")
    assert img.getchannel("A").getextrema()==(0,0)

def submit_level(page,tone):
    result=page.evaluate("""async t=>(await fetch('/settings',{method:'POST',
        headers:{'Content-Type':'application/json'},body:JSON.stringify({tone:t,volume:150})})).status""",tone)
    assert result==200

def main(exe):
    with socket.socket() as probe:
        assert probe.connect_ex((HOST,PORT))!=0,"Stop running receiver before testing"
    with socket.socket(socket.AF_INET,socket.SOCK_DGRAM) as probe:
        probe.bind(UDP)
    with tempfile.TemporaryDirectory() as config, sync_playwright() as pw, socket.socket(socket.AF_INET,socket.SOCK_DGRAM) as udp:
        errors=[]
        browser=pw.chromium.launch(executable_path=find_chromium(pw),headless=True,
               args=["--disable-background-networking","--disable-component-update","--disable-sync",
                     "--no-first-run","--mute-audio","--host-resolver-rules=MAP * ~NOTFOUND, EXCLUDE 127.0.0.1"])
        proc=launch(exe,config)
        stopped=threading.Event()
        fixtures=[fixture(i,32) for i in range(12)]
        def stream():
            try:
                origin=time.monotonic()
                for n in range(1,1801):
                    send(udp,n,fixtures[n%12])
                    udp.sendto(struct.pack('!4sII',b'AUD1',n,48000)+bytes(1152),UDP)
                    if stopped.wait(max(0,origin+n/30-time.monotonic())):return
            except Exception as e:errors.append(str(e))
        tx=threading.Thread(target=stream,daemon=True)
        try:
            p=obs_tab(browser,"obs",errors)
            q=obs_tab(browser,"?mute=1",errors,True)
            for page in (p,q):clear_test(page)
            udp.sendto(b'PLT107 START',UDP)
            tx.start()
            for page in (p,q):check_pixels(page,99)
            p.wait_for_function("audioStreams===1&&ac!==null",timeout=4000)
            assert q.evaluate("audioStreams===0")
            for t,expected in [(0,32),(50,66),(100,99)]:
                submit_level(p,t)
                for page in (p,q):check_pixels(page,expected)
            raw=obs_tab(browser,"obs?mute=1&view=raw",errors)
            check_pixels(raw,32)
            fourth=obs_tab(browser,"obs?decode=classic&mute=1&debug=1",errors)
            fourth.wait_for_function("el('wait').textContent.includes('上限')",timeout=3200)
            raw.context.close()
            check_pixels(fourth,99)
            fourth.context.close()
            print("PASS 429 then auto-recovery, no refresh")
            first=p.evaluate("displayed")
            start=time.monotonic()
            p.wait_for_timeout(2000)
            print("DOM frames processed per second",round((p.evaluate("displayed")-first)/(time.monotonic()-start),1))
            halt(proc)
            for page in (p,q):clear_test(page)
            proc=launch(exe,config)
            for page in (p,q):check_pixels(page,99)
            p.wait_for_function("audioStreams===2&&ac!==null",timeout=5000)
            assert q.evaluate("audioStreams===0")
            print("PASS receiver restarted with both pages still open")
            stopped.set()
            tx.join(1)
            udp.sendto(b'PLT107 SWITCH',UDP)
            for page in (p,q):clear_test(page)
            udp.sendto(b'PLT107 START',UDP)
            send(udp,1,fixture(1,128))
            for page in (p,q):check_pixels(page,188)
            udp.sendto(b'PLT1STOP',UDP)
            for page in (p,q):
                clear_test(page)
                assert page.evaluate("canvasCalls===0&&!ended")
            print("PASS SWITCH, START, STOP, no stale image; no canvas, WebCodecs or ImageBitmap")
            assert not errors,errors
        finally:
            stopped.set()
            if tx.is_alive():tx.join(1)
            browser.close()
            halt(proc)

if __name__=="__main__":
    main(Path(sys.argv[1]).resolve())
