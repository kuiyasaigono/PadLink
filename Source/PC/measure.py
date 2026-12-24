"""PadLink loopback, Linux. Run python measure.py [./receiver] [--hq]. No output files."""
import os,time,struct,subprocess,socket,threading,io,json,http.client,sys
from PIL import Image, ImageDraw
clock=time.monotonic
hz=os.sysconf("SC_CLK_TCK")
host='127.0.0.1'
dst=(host,32145)
def conn():return http.client.HTTPConnection(host,32146,timeout=3)
def status():
    h=conn();h.request('GET','/status');r=json.loads(h.getresponse().read());h.close();return r
def jpeg(k):
    im=Image.new("RGB",(480,270));d=ImageDraw.Draw(im)
    for y in range(0,270,15):
        for x in range(0,480,15):
            d.rectangle((x,y,x+14,y+14),fill=((x*8+k)%256,(x*y*13)%256,(y*11)%256))
    out=io.BytesIO();im.save(out,format="JPEG",quality=55);return out.getvalue()
hq='--hq' in sys.argv
fps=30 if hq else 15
if hq:
    from hq_check import fixture
    images=[b''.join(fixture(n)) for n in range(4*fps)]
else:
    images=[jpeg(n) for n in range(4*fps)]
chunks=[[im[i:i+1200] for i in range(0,len(im),1200)] for im in images]
seen=set();nget=naudio=0
errors=[];stop=threading.Event();ready=threading.Event()
def audio():
    global naudio
    h=conn()
    try:
        h.request('GET','/audio');r=h.getresponse();assert r.status==200;ready.set()
        while not stop.is_set():
            n,hz=struct.unpack('<II',r.read(8));assert hz==48000 and n%4==0
            p=r.read(n);assert len(p)==n
            assert p==sample*(n//4)
            naudio+=n//4
    except Exception as ex:
        if not stop.is_set():errors.append(repr(ex))
    finally:h.close()
def video():
    global nget
    h=conn()
    try:
        while not stop.is_set():
            h.request('GET','/frame');resp=h.getresponse();data=resp.read()
            if resp.status==200:
                assert data in images
                seen.add(data);nget+=1
            else:assert resp.status==204
            stop.wait(.030 if data else .160)
    except Exception as ex:errors.append(repr(ex))
    finally:h.close()
def snap():
    assert proc.poll() is None
    stat=open('/proc/%d/stat'%proc.pid).read().rsplit(')',1)[1].split()
    return clock(),(int(stat[11])+int(stat[12]))/hz,int(stat[21])*os.sysconf('SC_PAGE_SIZE')/1048576
def report(kind,s):
    sec=s[-1][0]-s[0][0]
    print('%s %.3fs CPU %.2f%% (one core) RSS avg %.2f MiB peak %.2f MiB final %.2f MiB'%(kind,sec,100*(s[-1][1]-s[0][1])/sec,sum(i[2] for i in s)/len(s),max(i[2] for i in s),s[-1][2]),flush=True)
sample=struct.pack('<hh',1234,-2345)
proc=subprocess.Popen([sys.argv[1] if len(sys.argv)>1 else './receiver'],stdout=subprocess.DEVNULL)
try:
    for _ in range(50):
        try:status();break
        except OSError:time.sleep(.05)
    else:raise RuntimeError('receiver did not start')
    time.sleep(.15)
    s=[snap()]
    for i in range(1,61):
        time.sleep(max(0,s[0][0]+i*.05-clock()));s.append(snap())
    report('idle (no client)',s)
    before=status()
    a=socket.socket(socket.AF_INET,socket.SOCK_DGRAM);v=socket.socket(socket.AF_INET,socket.SOCK_DGRAM)
    s=[snap()];start=s[0][0]
    threading.Thread(target=audio,daemon=True).start();assert ready.wait(1)
    vi=ai=0
    while clock()<start+4:
        now=clock()-start
        if vi<len(images) and now>=vi/fps:
            parts=chunks[vi]
            for j,part in enumerate(parts):v.sendto(struct.pack('!4sIHH',b'PAD1',vi,j,len(parts))+part,dst)
            if vi==0:threading.Thread(target=video,daemon=True).start()
            vi+=1
        if ai<667 and now>=ai*.006:
            a.sendto(struct.pack('!4sII',b'AUD1',ai,48000)+sample*min(288,192000-288*ai),dst);ai+=1
        if now>=len(s)*.05:s.append(snap())
        time.sleep(max(0,start+min(vi/fps,ai*.006,4)-clock()))
    s.append(snap());report('flow (one browser equivalent HTTP)',s)
    time.sleep(.05);stop.set()
    after=status()
    fv=after['Frames']-before['Frames'];fa=after['AudioPackets']-before['AudioPackets']
    print(('JPEG 854x480 Q85 422' if hq else 'JPEG 480x270')+' mean payload %.0f bytes. Sent %d frames, %d audio packets. Received %d frames, %d audio packets. HTTP %d successful JPEG GETs, %d distinct frames, %d stereo sample pairs (%d Hz).'%(sum(map(len,images))/len(images),vi,ai,fv,fa,nget,len(seen),naudio,after['Hz']))
    assert not errors,errors
    assert fv>len(images)*.90 and fa>630 and len(seen)>45 and naudio>=180000
finally:
    stop.set();proc.terminate();proc.wait()
