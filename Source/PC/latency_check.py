"""Loopback, no audio. python -B latency_check.py ./receiver05 [./receiver06]

Linux + Playwright Chromium, Pillow; set CHROMIUM_PATH if needed. A deterministic
moving JPEG with a visible 12-bit frame number is sent at jittered 30 fps.
Times are measured from each sendto() entry through the preview's renderImage()
return, before reading the ID. This excludes the physical display, Wi-Fi,
Wii U acquisition/encoding and sound. No screenshots or recordings are written.
"""
import argparse
import hashlib
import io
import math
import os
from pathlib import Path
import random
import socket
import statistics
import struct
import subprocess
import tempfile
import time
from PIL import Image, ImageDraw
from playwright.sync_api import sync_playwright
from hq_check import fixture, UDP, FPS, W, H
from loop_check import BASE, HOST, PORT, find_chromium, status

WARM = FPS
MS = 1000.0
CLOCK = time.monotonic


def frames(count):
    # Keep the same moving scene in every run, including the warm-up.
    base = [b''.join(fixture(i)) for i in range(24)]
    digest = hashlib.sha256()
    batches = []
    for seq in range(1, count+1):
        with Image.open(io.BytesIO(base[seq % len(base)])) as im:
            draw = ImageDraw.Draw(im)
            for bit in range(12):
                c = 255 if seq & (1 << bit) else 0
                draw.rectangle((bit*16, 0, bit*16+15, 15), fill=(c,c,c))
            buf = io.BytesIO()
            im.save(buf, format='JPEG', quality=85, subsampling=1)
        jpeg = buf.getvalue()
        digest.update(jpeg)
        parts = [jpeg[i:i+1200] for i in range(0,len(jpeg),1200)]
        assert len(parts)*FPS <= 1200
        batches.append([struct.pack('!4sIHH', b'PAD1', seq, j, len(parts))+part
                        for j, part in enumerate(parts)])
    sizes = [sum(len(p)-12 for p in batch) for batch in batches]
    print(f'{W}x{H} JPEG Q85 4:2:2 {min(sizes)}..{max(sizes)} bytes, '
          f'SHA-256 {digest.hexdigest()}', flush=True)
    return batches


def offset_bounds(page):
    # Both clocks monotonic. Bound synchronization independently using RPC
    # brackets, including a 0.1 ms allowance for Chromium's timer coarsening.
    low, high = -math.inf, math.inf
    for _ in range(24):
        a = CLOCK()*MS
        t = page.evaluate('performance.now()')
        b = CLOCK()*MS
        low = max(low, a-t-.10)
        high = min(high, b-t+.10)
    assert low < high
    return low, high


def measure(browser, receiver, udp, batches, jitter, sync_canvas):
    errors = []
    ctx = browser.new_context(viewport={'width':1280,'height':1000},service_workers='block')
    ctx.route('**/*', lambda route: route.continue_() if route.request.url.startswith(BASE) else route.abort())
    page = ctx.new_page()
    page.on('pageerror',lambda error: errors.append(str(error)))
    if sync_canvas:
        # Test-only override to check whether the desynchronized hint matters.
        page.add_init_script('''{
          const original=HTMLCanvasElement.prototype.getContext;
          HTMLCanvasElement.prototype.getContext=function(type,options){
            return original.call(this,type,options?.desynchronized?{...options,desynchronized:false}:options);
          };
        }''')
    response=page.goto(BASE, wait_until='domcontentloaded',timeout=5000)
    assert response.status==200
    page.wait_for_function("!document.hidden && !ended && tone===100 && typeof renderImage==='function'",timeout=4000)
    page.evaluate("""() => {
      const original=renderImage;
      window.padDraws=[];
      const method=typeof window.decodeJPEG==='function'?'decodeJPEG':'createImageBitmap';
      const arrivals=new WeakMap(), accept=framePart, bitmap=window[method];
      let arrived=0, decodingAt=0;
      framePart=function(blob){
        if(blob)arrivals.set(blob,performance.now());
        return accept(blob);
      };
      window[method]=function(blob,...rest){
        decodingAt=performance.now();
        arrived=arrivals.get(blob)??decodingAt;
        return bitmap.call(window,blob,...rest);
      };
      renderImage=function(...args) {
        const renderingAt=performance.now();
        const result=original.apply(this,args);
        const time=performance.now();
        const stripe=ctx.getImageData(0,8,192,1).data;
        let seq=0;
        for(let bit=0;bit<12;bit++)if(stripe[4*(bit*16+8)]>128)seq|=1<<bit;
        padDraws.push([seq,time,arrived,decodingAt,renderingAt]);
        return result;
      };
    }""")
    cdp=ctx.new_cdp_session(page)
    cdp.send('Performance.enable')
    origin = next(m['value'] for m in cdp.send('Performance.getMetrics')['metrics']
                  if m['name']=='NavigationStart')*MS
    lo, hi = offset_bounds(page)
    udp.sendto(b'PLT107 START',UDP)
    first = {}
    final = {}
    start = CLOCK()+.050
    for seq,batch in enumerate(batches,1):
        target = start + (seq-1)/FPS + jitter[seq-1]
        time.sleep(max(0,target-CLOCK()))
        first[seq] = CLOCK()*MS
        for part in batch[:-1]:
            if udp.sendto(part,UDP)!=len(part):
                raise OSError('incomplete UDP fragment')
        final[seq] = CLOCK()*MS
        if udp.sendto(batch[-1],UDP)!=len(batch[-1]):
            raise OSError('incomplete final UDP fragment')
    page.wait_for_timeout(350)
    a,b = offset_bounds(page)
    lo,hi=max(lo,a),min(hi,b)
    assert lo < hi, (lo,hi)
    # On Linux the CDP navigation origin and the host CLOCK_MONOTONIC
    # normally share an epoch. Otherwise use bounded midpoint calibration.
    if not lo <= origin <= hi:
        origin=(lo+hi)/2
    events, patch, tone, active, ended, hints = page.evaluate("""() => [
        padDraws,ctx.getImageData(40,40,1,1).data[0],tone,!document.hidden,ended,ctx.getContextAttributes?.()]""")
    report=status()
    ctx.close()
    assert active and not ended and tone == 100 and abs(patch-99)<=3 and not errors,(active,ended,tone,patch,errors)
    assert report['AudioPackets']==0
    ids=[row[0] for row in events]
    assert ids and ids==sorted(set(ids)) and ids[0]>=1 and ids[-1]<=len(batches),ids
    n=len(batches)-WARM
    measured=[row for row in events if row[0]>WARM]
    timings=[(row[0],row[1]+origin) for row in measured]
    dt=(first[len(batches)]-first[WARM+1])/1000
    print(f'{receiver.name}: {report["Frames"]}/{len(batches)} UDP received, '
          f'input {(n-1)/dt:.2f} fps, excluded {WARM} warm-up; '
          f'{len(timings)}/{n} rendered; clock cross-check bounds '
          f'{lo-origin:+.2f} to {hi-origin:+.2f} ms.', flush=True)
    assert len(timings)>0 and report['Frames']>WARM
    for label,send in [('first',first),('last',final)]:
        values=sorted(t-send[seq] for seq,t in timings)
        assert values[0]>=lo-hi,values[:5]
        print(f'  {label} UDP send -> canvas complete (ms): '
              f'median {statistics.median(values):.2f}, '
              f'p95 {values[math.ceil(.95*len(values))-1]:.2f}, '
              f'min {values[0]:.2f}, max {values[-1]:.2f}',flush=True)


    print('  2D context:',hints,'override:',sync_canvas,flush=True)
    stages=[(a+origin-final[seq],d-a,r-d,t-r) for seq,t,a,d,r in measured]
    print('  last send→JS, pending, JPEG decode, render (ms):',flush=True)
    for label,fn in [('median',statistics.median),('p95',lambda s: sorted(s)[math.ceil(.95*len(s))-1])]:
        print('   ',label,[round(fn(part),2) for part in zip(*stages)],flush=True)
    worst=sorted(stages,key=sum,reverse=True)[:3]
    print('    slowest frames',[[round(t,2) for t in row] for row in worst],flush=True)


def run(browser,receiver,batches,jitter,sync_canvas):
    with socket.socket() as probe:
        probe.settimeout(.3)
        if probe.connect_ex((HOST, PORT))==0:
            raise RuntimeError('Port 32146 in use')
    with socket.socket(socket.AF_INET,socket.SOCK_DGRAM) as probe:
        probe.bind(UDP)
    with tempfile.TemporaryDirectory() as config, socket.socket(socket.AF_INET,socket.SOCK_DGRAM) as udp:
        proc = subprocess.Popen([str(receiver.resolve())],
              env={**os.environ,'XDG_CONFIG_HOME':config,'APPDATA':config},
              stdout=subprocess.DEVNULL)
        try:
            for _ in range(60):
                assert proc.poll() is None,proc.returncode
                try:
                    status()
                    break
                except OSError:
                    time.sleep(.05)
            else:
                raise RuntimeError('No receiver')
            measure(browser,receiver,udp,batches,jitter,sync_canvas)
            assert proc.poll() is None,proc.returncode
        finally:
            if proc.poll() is None:
                proc.terminate()
                try:
                    proc.wait(timeout=2)
                except subprocess.TimeoutExpired:
                    proc.kill()
                    proc.wait()


def main():
    args=argparse.ArgumentParser()
    args.add_argument('receiver',nargs='+',type=Path)
    args.add_argument('--seconds',type=int,default=6)
    args.add_argument('--sync-canvas',action='store_true',help='test-only override: turn desynchronized hint off')
    opts=args.parse_args()
    assert 1<=opts.seconds<=120
    count=WARM+FPS*opts.seconds
    batches=frames(count)
    rng=random.Random(708)
    jitter=[rng.uniform(-.008,.008) for _ in range(count)]
    jitter[0]=jitter[WARM]=jitter[-1]=0.
    with sync_playwright() as pw:
        browser=pw.chromium.launch(executable_path=find_chromium(pw),headless=True,
               args=['--disable-background-networking','--disable-component-update',
                     '--disable-sync','--no-first-run','--mute-audio',
                     '--host-resolver-rules=MAP * ~NOTFOUND, EXCLUDE 127.0.0.1'])
        try:
            for receiver in opts.receiver:
                run(browser,receiver,batches,jitter,opts.sync_canvas)
        finally:
            browser.close()


if __name__=='__main__':
    main()
