"""Test two concurrent Chromium pages and the 15 fps server-side limit on Linux."""
from obs_check import *
import psutil

def measure(exe):
    with tempfile.TemporaryDirectory() as cfg, sync_playwright() as pw, socket.socket(socket.AF_INET,socket.SOCK_DGRAM) as udp:
        browser=pw.chromium.launch(executable_path=find_chromium(pw),headless=True,args=['--disable-background-networking','--disable-component-update','--mute-audio','--host-resolver-rules=MAP * ~NOTFOUND, EXCLUDE 127.0.0.1'])
        proc=launch(exe,cfg)
        stop=threading.Event()
        try:
            errors=[]
            pages=[obs_tab(browser,s,errors) for s in ('obs','obs?lite=1')]
            frames=[fixture(i,32) for i in range(16)]
            def feed():
                t=time.monotonic()
                a,v=0,0
                while not stop.is_set():
                    now=time.monotonic()-t
                    if now>=v/30:
                        send(udp,v+1,frames[v%16])
                        v+=1
                    if now>=a*.006:
                        udp.sendto(struct.pack('!4sII',b'AUD1',a,48000)+bytes(1152),UDP)
                        a+=1
                    stop.wait(max(0,min(v/30,a*.006)+t-time.monotonic()))
            tx=threading.Thread(target=feed,daemon=True)
            tx.start()
            for page in pages:
                check_pixels(page,99)
                page.wait_for_function('audioStreams===1', timeout=3000)
            pr=psutil.Process(proc.pid)
            pages[0].wait_for_timeout(1000)
            base=[p.evaluate('displayed') for p in pages]
            s=status()
            start=time.monotonic()
            pr.cpu_percent()
            mem=[]
            for n in range(80):
                pages[0].wait_for_timeout(250)
                mem.append(pr.memory_info().rss/1048576)
            cpu=pr.cpu_percent()
            elapsed=time.monotonic()-start
            fps=[(p.evaluate('displayed')-base[i])/elapsed for i,p in enumerate(pages)]
            after=status()
            print('duration, receiver CPU % one core, peak RSS MiB, input fps, normal/lite, audio packets',elapsed,cpu,max(mem),(after['Frames']-s['Frames'])/elapsed,fps,after['AudioPackets']-s['AudioPackets'])
            assert 12<=fps[1]<=15.3 and fps[0]>23 and not errors,errors
            stop.set();tx.join(1)
            for page in pages:
                page.wait_for_function("!activeURL",timeout=4000)
                clear_test(page)
            print("PASS both displays and stale clear")
        finally:
            stop.set();halt(proc);browser.close()
if __name__=='__main__':measure(Path(sys.argv[1]).resolve())
