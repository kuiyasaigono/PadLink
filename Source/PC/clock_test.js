// Test scheduling with an inert clock and empty numeric buffers. No playback.
const fs=require('fs'),assert=require('assert'),vm=require('vm');
const html=fs.readFileSync(__dirname+'/index.html','utf8');
const script=html.slice(html.indexOf('let ac=null'),html.indexOf('function stop()'));
const begin=html.slice(html.indexOf('const query='),html.indexOf("if(obs)document"));
async function check(search,expected){
 const env={location:{search},URLSearchParams,volume:100,ended:true};
 vm.createContext(env);
 vm.runInContext(begin+script+';this.queue=queued;this.getEnd=()=>playTime;this.getLead=()=>lead',env);
 assert.strictEqual(env.getLead(),expected);
 let times=[],stopped=0;
 const context={
   currentTime:1,state:'running',destination:{},
   createBuffer:(count,n,rate)=>({duration:n/rate,getChannelData:()=>new Float32Array(n)}),
   createBufferSource:()=>({connect(){},disconnect(){},start(t){this.end=t+this.buffer.duration;times.push(t)},stop(){stopped++}})
 };
 for(const hz of [32000,48000]){
  const pcm=new DataView(new ArrayBuffer(hz*4*.006));
  times=[];stopped=0;
  for(let i=0;i<1500;i++){
   context.currentTime=1+i*.006;
   for(const s of env.queue)if(s.end<=context.currentTime)s.onended();
   env.schedule(pcm,hz,context);
   assert(Math.abs(times[i]-context.currentTime-expected)<1e-9);
  }
  assert(!stopped && env.queue.size<20);
  context.currentTime+=.35;env.schedule(pcm,hz,context);
  assert(Math.abs(times.at(-1)-context.currentTime-expected)<1e-9);
  for(let i=0;i<100;i++)env.schedule(pcm,hz,context);
  assert(stopped>0&&env.getEnd()-context.currentTime<=expected+(search ? .0761 : .0461));
  env.forgetAudio();assert.strictEqual(env.queue.size,0);assert.strictEqual(env.getEnd(),0);
 }
 // Split one header across reads, then send an oversized backlog of valid 6 ms packets.
 times=[];const len=288*4+8,bytes=new Uint8Array(len*24),view=new DataView(bytes.buffer);
 for(let k=0;k<24;k++){view.setUint32(k*len,len-8,true);view.setUint32(k*len+4,48000,true)}
 const chunks=[bytes.slice(0,4),bytes.slice(4,9),bytes.slice(9)];
 env.fetch=async()=>({ok:true,body:{getReader:()=>({read:async()=>chunks.length?{value:chunks.shift()}:{done:true}})}});
 await env.audioLoop(context,{aborted:false});
 assert.strictEqual(times.length, search?12:7);
 assert(env.getEnd()-context.currentTime<=expected+(search ? .0721 : .0421));
 console.log('PASS',expected*1000,'ms lead, 32000/48000 Hz, stalls, burst recovery, split headers');
}
(async()=>{await check('',.028);await check('?buffer=stable',.072)})().catch(e=>{console.error(e);process.exit(1)});
