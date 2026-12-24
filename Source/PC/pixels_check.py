"""Offline pixel regression for PadLink's 4:2:2 path. Run python -B pixels_check.py.

Requires Pillow and Playwright with a Chromium supporting ImageDecoder + I422.
Set CHROMIUM_PATH to an alternative local executable if necessary.
Uses the embedded index.html script, local synthetic test images, and no server.
"""
import base64
import io
import sys
from pathlib import Path

sys.dont_write_bytecode = True
from PIL import Image, ImageDraw, JpegImagePlugin
from playwright.sync_api import sync_playwright
from hq_check import fixture
from loop_check import find_chromium

DOCUMENT = Path(__file__).with_name('index.html').resolve().as_uri()


def color_grid(w,h,subsampling,phase):
    # Saturated chroma transitions, gradients and one-pixel edges, including
    # the rightmost pair of samples on non-MCU-aligned rows.
    im=Image.new('RGB',(w,h))
    d=ImageDraw.Draw(im)
    for x in range(w):
        v=(x+phase)%256
        d.line((x,0,x,h//2-1),fill=(v,255-v,(3*v+phase)%256))
        u=255*((x//2+phase)&1)
        d.line((x,h//2,x,h-1),fill=(u,255-u,255*(x%2)))
    for y in range(0,h,31):
        d.line((0,y,w-1,y),fill=(255,255,255))
    b=io.BytesIO()
    im.save(b,format='JPEG',quality=85,subsampling=subsampling)
    return b.getvalue()


def cases():
    return [
        ('tiles0',854,480,1,b''.join(fixture(0))),
        ('tiles7',854,480,1,b''.join(fixture(7))),
        ('tiles11',854,480,1,b''.join(fixture(11))),
        ('grid',640,360,1,color_grid(640,360,1,13)),
        ('edge',854,480,1,color_grid(854,480,1,79)),
        ('420',480,270,2,color_grid(480,270,2,1)),
        ('tiles23',854,480,1,b''.join(fixture(23))),
        ('420HQ',854,480,2,color_grid(854,480,2,5)),
        ('grid2',640,360,1,color_grid(640,360,1,244)),
        ('tiles3',854,480,1,b''.join(fixture(3)))
    ]


CHECK="""async ({b64,w,h})=>{
    const data=Uint8Array.from(atob(b64), c=>c.charCodeAt(0));
    // Mimic a slice into a larger stream read rather than an entire buffer.
    const region=new Uint8Array(data.byteLength+13);
    region.set(data,5);
    const jpeg=region.subarray(5,5+data.byteLength);
    const result=await decodeJPEG(jpeg);
    const path=result.planes?'fast':'classic';
    try {renderImage(result)} finally {result.close?.()}
    if(canvas.width!==w||canvas.height!==h||!raw)throw Error('incorrect dimensions');
    const reference=document.createElement('canvas');
    reference.width=w;reference.height=h;
    const old=reference.getContext('2d',{willReadFrequently:true});
    const bitmap=await createImageBitmap(new Blob([jpeg],{type:'image/jpeg'}));
    old.drawImage(bitmap,0,0);
    bitmap.close();
    const src=old.getImageData(0,0,w,h).data;
    const checks=[];
    for(let correction of [0,50,100]){
        apply(100,correction);
        const got=ctx.getImageData(0,0,w,h).data;
        const lutRef=new Uint8Array(256);
        for(let i=0;i<256;i++){
            const x=i/255;
            const full=x<=0.0031308?12.92*x:1.055*Math.pow(x,1/2.4)-.055;
            lutRef[i]=Math.round(255*(x+(full-x)*correction/100));
        }
        let mismatch=0,maxDiff=0,totalError=0,alphaErrors=0;
        const perChannel=[0,0,0,0];
        for(let i=0;i<src.length;i++){
            const expected=(i&3)===3?src[i]:lutRef[src[i]];
            const diff=Math.abs(got[i]-expected);
            if(!diff)continue;
            mismatch++;perChannel[i&3]++;
            if((i&3)===3)alphaErrors++;
            totalError+=diff;maxDiff=Math.max(diff,maxDiff);
        }
        checks.push({correction,bytes:src.length,mismatch,maxDiff,totalError,alphaErrors,perChannel});
    }
    return {native422,header:has422(jpeg),decodeErrors,path,checks};
}"""


def run(browser,images,mode):
    errors=[]
    context=browser.new_context(service_workers='block',offline=True)
    context.route('**/*',lambda route: route.continue_() if route.request.url.split('?')[0]==DOCUMENT else route.abort())
    page=context.new_page()
    page.on('pageerror',lambda error: errors.append(str(error)))
    # Keep initialization pending before video(), health() or settings can
    # talk to a server. Everything else is the unmodified embedded program.
    page.add_init_script("window.fetch=()=>new Promise(()=>{});")
    if mode=='unavailable':
        page.add_init_script("Object.defineProperty(window,'ImageDecoder',{value:undefined});")
    page.goto(DOCUMENT+('?decode=classic' if mode=='classic' else ''), wait_until='load')
    assert not errors,errors
    print(mode,page.evaluate("({origin:location.protocol,secure:isSecureContext,native422})"),flush=True)
    counts={'fast':0,'classic':0}
    total=wrong=0
    for name,w,h,sub,jpeg in images:
        with Image.open(io.BytesIO(jpeg)) as sample:
            assert sample.size==(w,h) and JpegImagePlugin.get_sampling(sample)==sub
        state=page.evaluate(CHECK,dict(b64=base64.b64encode(jpeg).decode('ascii'),w=w,h=h))
        wanted='fast' if mode=='auto' and sub==1 else 'classic'
        counts[state['path']]+=1
        if state['header']!=(sub==1) or state['path']!=wanted or state['decodeErrors']:
            errors.append((name,'wrong decoder path / decode failure',state))
        for check in state['checks']:
            total+=check['bytes']
            wrong+=check['mismatch']
            if check['mismatch']:
                print('Difference',name,state['path'],check,flush=True)
        print(f'{name}: {w}x{h} 4:2:{2 if sub==1 else 0} {state["path"]} '
              f'{sum(c["mismatch"] for c in state["checks"])} mismatches',flush=True)
    print(mode,counts,'RGBA bytes',total,'differing',wrong,flush=True)
    context.close()
    assert not errors,errors
    return wrong


def main():
    tests=cases()
    with sync_playwright() as pw:
        browser=pw.chromium.launch(executable_path=find_chromium(pw),headless=True,
              args=['--disable-background-networking','--disable-component-update','--disable-sync',
                    '--no-first-run','--mute-audio','--host-resolver-rules=MAP * ~NOTFOUND'])
        try:
            errors=run(browser,tests,'auto')
            errors+=run(browser,tests[:1],'classic')
            errors+=run(browser,tests[:1],'unavailable')
            assert not errors,f'{errors} differing RGBA bytes'
            print('PASS exact canvas match at 0, 50 and 100% correction')
        finally:
            browser.close()


if __name__=='__main__':
    main()
