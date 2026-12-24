// Pure numerical checks of the exact browser mixer and display curve. No playback.
const fs=require('fs'),assert=require('assert'),vm=require('vm');
const html=fs.readFileSync(__dirname+'/index.html','utf8');
const env={volume:100,amp:1,tone:100,sat:new Uint32Array(1024),lut:new Uint8Array(256)};
vm.createContext(env);
vm.runInContext(html.slice(html.indexOf("function limited"),html.indexOf("function schedule"))+'\n'+html.slice(html.indexOf("function rebuild"),html.indexOf("function draw")),env);
let checks=0;
for(let pct=0;pct<=400;pct+=5){
 const g=pct/100;
 let last=0;
 for(let n=0;n<=32768;n++){
  const x=n/32768, y=x*env.limited(x,g);
  assert(y>=last-1e-10&&y<=1.0000001);
  if(g<=1||x*g<=0.88)assert(Math.abs(y-x*g)<1e-9);
  last=y;checks++;
 }
}
for(let pct of [0,50,100,150,200,400]){
 const v=new DataView(new ArrayBuffer(4));
 v.setInt16(0,1234,true);v.setInt16(2,-2345,true);
 let l=[0],r=[0];env.volume=pct;env.amp=pct/100;env.mix(v,48000,l,r);
 assert(l[0]===1234/32768*pct/100 && r[0]===-2345/32768*pct/100);
}
for(const t of [0,50,100]){
 env.tone=t;env.rebuild();assert(env.lut[0]===0&&env.lut[255]===255);
 for(let i=1;i<256;i++)assert(env.lut[i]>=env.lut[i-1]);
}
console.log('PASS',checks,'peak/gain cases, stereo scale, mute, and 3 monotone curves');
