"""Opt-in video cadence acceptance with a native 60 FPS, 12-bit barcode fixture."""
import argparse
import configparser
import json
import math
import os
from pathlib import Path
import shutil
import subprocess
import sys
import time
from video_preview_fixture import stage_linux_video_runtime, stage_video_preview_renderers

PAGE = r'''<!doctype html><meta charset="utf-8"><title>Video cadence</title><canvas width="1280" height="720" style="width:1280px;height:720px"></canvas><script type="module">
import { createFrameRenderer, createCanvasRenderer, createI420Renderer, createVideoRenderer } from './video-preview.js';
(async()=>{
 const sdk=(name,...args)=>reaper.native.run(`return ${name}(...input)`,args);
 const minimum=__MINIMUM__,windowFloor=__WINDOW_FLOOR__,maxSkipped=__MAX_SKIPPED__,modes=__PHASES__;
 const cache=__CACHE__,fx=__FX__;
 const presentation=__PRESENTATION__,flags=__FLAGS__,rate=__RATE__,soak=__SOAK__;
 const rendererMode=__RENDERER__,continuous=rendererMode==='continuous',barcode=__BARCODE__,pixelFormat=__FORMAT__;
 const result={phases:[],presentation,renderer:rendererMode,smokeOnly:minimum===null&&maxSkipped===null&&windowFloor===null,minimumUniqueFPS:minimum,minimumWindowFPS:windowFloor,maxSkippedFrames:maxSkipped,identity:barcode?'barcode':'sampledPixelHash'};let stream,renderer,videoRenderer,raf=0;
 const sleep=ms=>new Promise(r=>setTimeout(r,ms));
 try {
  await reaper.lifecycle.ready;await sdk('SetExtState','VideoCadence','progress','ready',false);await reaper.window.show();await sdk('SetExtState','VideoCadence','progress','shown',false);await reaper.window.focus();await sdk('SetExtState','VideoCadence','progress','focused',false);
  const duration=Number(await sdk('GetExtState','VideoCadence','duration'));
  result.audioDevice={};for(const key of ['MODE','SRATE','BSIZE'])result.audioDevice[key]=(await sdk('GetAudioDeviceInfo',key,null,512)).out.descOut;
  const probe=(await sdk('GetExtState','CadenceProbe','available'))==='1';result.nativeProbe=probe;
  if(probe){
   await sdk('SetExtState','CadenceProbe','prepared','',false);
   await sdk('SetExtState','CadenceProbe','request','prepare',false);
   const deadline=performance.now()+5000;let prepared='';
   while(prepared===''&&performance.now()<deadline){await sleep(20);prepared=await sdk('GetExtState','CadenceProbe','prepared');}
   if(prepared!=='1')throw Error('Native cadence probe could not verify the video module');
  }
  const canvas=document.querySelector('canvas'),painter=rendererMode!=='worker'&&__GPU__?(pixelFormat==='i420'?createI420Renderer(canvas):createCanvasRenderer(canvas)):null,ctx=painter||rendererMode==='worker'?null:canvas.getContext('2d');
  let onWorkerDraw=()=>{};
  if(rendererMode==='worker')videoRenderer=await createVideoRenderer(canvas,{platform:(await reaper.video.getCapabilities()).platform,presentation,format:pixelFormat,onDraw:sequence=>onWorkerDraw(sequence),onError:error=>{result.workerError=String(error);}});
  const stats=(ids)=>{let unique=new Set(ids),changes=0,skipped=0,previous;
   for(const id of ids){if(previous!==undefined&&id!==previous){++changes;const d=(id-previous+4096)%4096;if(barcode&&d<120)skipped+=Math.max(0,d-1);}previous=id;}
   return {samples:ids.length,distinct:unique.size,changes,skipped,first:ids[0],last:ids.at(-1)};};
  for(const mode of modes) {
   await sdk('SetExtState','VideoCadence','progress',mode,false);
   await reaper.audio.controlTransport('stop');await sdk('SetEditCurPos',1,false,true);
   const visible=(await sdk('GetToggleCommandState',50125))===1;
   if(visible!==(mode!=='app'))await sdk('Main_OnCommand',50125,0);
   let pending,record={active:false},received=[],painted=[],sequences=[],paintedSequences=[],times=[],ticks=[],receiveTicks=[],refreshTicks=[],paintAges=[],longTasks=[],arrivals=new WeakMap(),refresh=0;
   const workerFrames=new Map();
   let retained;
   const sample=bytes=>Array.from({length:128},(_,i)=>bytes[Math.floor(i*bytes.length/128)]);
   onWorkerDraw=sequence=>{const f=workerFrames.get(sequence);if(record.active&&f){painted.push(f.id);paintedSequences.push(Number(sequence));ticks.push(performance.now());paintAges.push(performance.now()-f.arrival);}for(const key of workerFrames.keys())if(key<=sequence)workerFrames.delete(key);};
   const refreshTick=t=>{if(record.active)refreshTicks.push(t);refresh=requestAnimationFrame(refreshTick);};
   const observer=PerformanceObserver.supportedEntryTypes?.includes('longtask')?new PerformanceObserver(list=>{if(record.active)for(const entry of list.getEntries())longTasks.push({start:entry.startTime,duration:entry.duration});}):null;
   observer?.observe({entryTypes:['longtask']});
   const decode=frame=>{if(!barcode){let hash=2166136261;for(let i=0;i<frame.bytes.length;i+=257)hash=Math.imul(hash^frame.bytes[i],16777619);return hash>>>0;}let id=0;for(let i=0;i<12;i++)if(frame.bytes[(24*canvas.width+24+i*20)*(pixelFormat==='i420'?1:4)]>128)id|=1<<i;return id;};
   const paint=(f,flush)=>{if(painter){if(!painter.draw(f,flush))return;}else ctx.putImageData(new ImageData(new Uint8ClampedArray(f.bytes.buffer,f.bytes.byteOffset,f.bytes.byteLength),canvas.width,canvas.height),0,0);if(record.active){painted.push(decode(f));paintedSequences.push(Number(f.sequence));ticks.push(performance.now());paintAges.push(performance.now()-arrivals.get(f));}};
   const draw=()=>{raf=0;if(continuous)raf=requestAnimationFrame(draw);if(!pending)return;const f=pending;pending=null;paint(f);};
   if(mode!=='native') {
    refresh=requestAnimationFrame(refreshTick);
    if(probe)await sdk('SetExtState','CadenceProbe','request','show',false);
    await reaper.window.setPosition(100,100);await reaper.window.setSize(1296,760);await reaper.window.show();await reaper.window.focus();
    const visibleDeadline=performance.now()+5000;while(document.hidden&&performance.now()<visibleDeadline)await sleep(50);
    if(document.hidden)throw Error('Preview page remains hidden');
    const deadline=performance.now()+10000;while(!stream){try{stream=await reaper.video.openStream(__OPTIONS__);}catch(e){if(e.code!=='VIDEO_FRAME_PENDING'||performance.now()>deadline)throw e;await sleep(100);}}
    if(videoRenderer)videoRenderer.resize(stream.info.width,stream.info.height,stream.info);else{canvas.width=stream.info.width;canvas.height=stream.info.height;painter?.configure?.(stream.info);}canvas.style.width='1280px';canvas.style.height='auto';
    if(rendererMode==='buffered'){
     const direct=painter?.kind==='webgl'&&pixelFormat==='rgba8'&&(await reaper.video.getCapabilities()).platform==='linux';
     renderer=createFrameRenderer(paint,undefined,presentation,undefined,direct);
    }
    if(videoRenderer)renderer=videoRenderer;
    stream.on('data',f=>{
     if(!videoRenderer&&record.active&&!retained)retained={bytes:f.bytes,sample:sample(f.bytes)};
     arrivals.set(f,performance.now());if(videoRenderer){workerFrames.set(f.sequence,{id:decode(f),arrival:performance.now()});if(workerFrames.size>32)workerFrames.delete(workerFrames.keys().next().value);}if(record.active){received.push(decode(f));sequences.push(Number(f.sequence));times.push(f.timestamp);receiveTicks.push(performance.now());}if(renderer){renderer.push(f);return;}pending=f;if(!raf)raf=requestAnimationFrame(draw);});
    const clear=()=>{renderer?.clear();pending=null;if(raf)cancelAnimationFrame(raf);raf=0;if(painter)painter.clear();else ctx?.clearRect(0,0,canvas.width,canvas.height);};
    stream.on('error',clear);stream.on('close',clear);
    if(continuous)raf=requestAnimationFrame(draw);
   }
   if(__VERIFY_PIXELS__&&stream){
    const deadline=performance.now()+10000;while((!stream.latest()||stream.latest().discontinuity)&&performance.now()<deadline)await sleep(50);
    await sleep(300);const frame=stream.latest();
    await sdk('SetExtState','CadenceProbe','snapshot','',false);await sdk('SetExtState','CadenceProbe','request','snapshot',false);
    const snapshotDeadline=performance.now()+10000;
    let native='';while(!native&&performance.now()<snapshotDeadline){await sleep(20);native=await sdk('GetExtState','CadenceProbe','snapshot');}
    if(!native)throw Error('Native pixel snapshot timed out');
    native=JSON.parse(native);
    const source=await reaper.video.getSourceInfo(),expected=__HOST_FORMAT__;
    const fourCC=String.fromCharCode(...[24,16,8,0].map(shift=>(native.hostFourCC>>>shift)&255));
    if(!source.available||source.hostFormat!==fourCC||(expected&&fourCC!==expected))
      throw Error('Host format mismatch '+JSON.stringify({expected,fourCC,source,native}));
    const expectedMatrix=__MATRIX__;
    if(expectedMatrix&&source.colorMatrix!==expectedMatrix)
      throw Error('Project color matrix mismatch '+JSON.stringify({expectedMatrix,source}));
    if(source.width!==native.width||source.height!==native.height||
       source.projectFrameRate!==Number(await sdk('GetExtState','VideoCadence','fps'))||
       source.dropFrame!==((await sdk('GetExtState','VideoCadence','drop'))==='true'))
      throw Error('Source metadata mismatch '+JSON.stringify(source));
    let hash=2166136261;for(let i=0;i<frame.bytes.length;i+=4)for(let c=0;c<3;c++)hash=Math.imul(hash^frame.bytes[i+c],16777619);
    painter.draw(frame);const gl=canvas.getContext(pixelFormat==='i420'?'webgl2':'webgl'),actual=new Uint8Array(canvas.width*canvas.height*4);gl.readPixels(0,0,canvas.width,canvas.height,gl.RGBA,gl.UNSIGNED_BYTE,actual);
    let mismatches=0,gpuHash=2166136261;for(let y=0;y<canvas.height;y++)for(let x=0;x<canvas.width*4;x++){
      const value=actual[(canvas.height-1-y)*canvas.width*4+x];
      if(pixelFormat==='rgba8'&&value!==frame.bytes[y*canvas.width*4+x])mismatches++;
      if(x%4<3)gpuHash=Math.imul(gpuHash^value,16777619);
    }
    result.pixels||=[];const comparison={mode,native,source,format:pixelFormat,streamRGBHash:pixelFormat==='rgba8'?hash>>>0:null,gpuRGBHash:gpuHash>>>0,gpuMismatchedBytes:pixelFormat==='rgba8'?mismatches:null,width:canvas.width,height:canvas.height};result.pixels.push(comparison);
    if(native.width!==canvas.width||native.height!==canvas.height||native.rgbHash!==(gpuHash>>>0)||(pixelFormat==='rgba8'&&native.rgbHash!==(hash>>>0))||mismatches)throw Error('Native/stream/GPU pixel comparison failed');
   }
   if(__IDLE__&&stream){
    await sleep(250);
    const a=await reaper.video.getDiagnostics();await sleep(1100);
    const b=await reaper.video.getDiagnostics();
    result.idle={copies:b.capturedFrames-a.capturedFrames,unchanged:b.unchangedReads-a.unchangedReads,selection:b.frameSelection};
    if(result.idle.copies>7||result.idle.unchanged<1)throw Error('Idle frame repeatedly copied '+JSON.stringify(result.idle));
   }
   if(rate!==null)await sdk('CSurf_OnPlayRateChange',rate);
   if(soak){
    await sdk('GetSet_LoopTimeRange',true,true,1,5,false);await sdk('GetSetRepeat',1);
   }
   await reaper.audio.controlTransport('play');await sleep(__WARMUP__*1000);
   if(soak){
    const begin=performance.now(),sync={samples:0,wraps:0,maxQueryFrames:0,maxCacheMs:0,stalls:0};
    let lastHead,lastCount,lastProgress=begin;
    while(performance.now()-begin<soak*1000){
     await sleep(200);
     const d=await reaper.video.getDiagnostics(),s=d.frameSelection;
     if(lastCount!==d.capturedFrames){lastCount=d.capturedFrames;lastProgress=performance.now();}
     else if(performance.now()-lastProgress>1000)++sync.stalls;
     if(!s||s.timelineId!==d.timelineId||s.queryState!==0||!Number.isFinite(s.writePosition))continue;
     if(s.writePosition<lastHead-1)++sync.wraps;
     lastHead=s.writePosition;
     const target=s.writePosition-s.playRate*(s.outputLatencyMs+s.videoDelayMs)/1000;
     if(target<1||target>=5)continue; // Host wraps the latency-adjusted position at the loop edges.
     const error=s.requestedIndex-target*d.sourceFrameRate;
     if(!sync.samples++)sync.firstError=error;
     sync.lastError=error;sync.maxQueryFrames=Math.max(sync.maxQueryFrames,Math.abs(error));
     sync.maxCacheMs=Math.max(sync.maxCacheMs,Math.abs(s.cacheOffsetMs));
    }
    sync.seconds=(performance.now()-begin)/1000;result.sync=sync;
    await sdk('GetSetRepeat',0);
    if(sync.samples<soak*2||sync.stalls||sync.maxQueryFrames>2||!sync.wraps)throw Error('Loop sync failed '+JSON.stringify(sync));
    await reaper.audio.controlTransport('stop');await sdk('SetEditCurPos',1,false,true);
    await reaper.audio.controlTransport('play');await sleep(__WARMUP__*1000);
   }
   const before=await reaper.video.getDiagnostics();
   if(probe)await sdk('SetExtState','CadenceProbe','request','start',false);
   const dropsBefore=renderer?.dropped||0;
   const begin=performance.now();record.active=true;await sleep(duration*1000);record.active=false;
   if(retained&&sample(retained.bytes).some((v,i)=>v!==retained.sample[i]))
    throw Error('Retained packet changed during playback');
   const rendererDrops=(renderer?.dropped||0)-dropsBefore;
   const measured={received:received.slice(),painted:painted.slice(),sequences:sequences.slice(),paintedSequences:paintedSequences.slice(),times:times.slice(),ticks:ticks.slice(),receiveTicks:receiveTicks.slice(),refreshTicks:refreshTicks.slice(),paintAges:paintAges.slice(),longTasks:longTasks.slice()};
   if(refresh)cancelAnimationFrame(refresh);
   const elapsed=(performance.now()-begin)/1000,after=await reaper.video.getDiagnostics();
   observer?.disconnect();
   let official=null;if(probe){await sdk('SetExtState','CadenceProbe','request','stop',false);await sleep(100);official=JSON.parse(await sdk('GetExtState','CadenceProbe','result'));}
   {
   const {received,painted,sequences,paintedSequences,times,ticks,receiveTicks,refreshTicks,paintAges,longTasks}=measured;
   const phase={mode,seconds:elapsed,received:stats(received),painted:stats(painted),receivedFPS:received.length/elapsed,paintedFPS:painted.length/elapsed,uniqueReceivedFPS:stats(received).changes/elapsed,uniquePaintedFPS:stats(painted).changes/elapsed,captured:after.capturedFrames-before.capturedFrames,capturedFPS:(after.capturedFrames-before.capturedFrames)/elapsed,target:after.targetUpdateRate,firstTimestamp:times[0],lastTimestamp:times.at(-1),maxPaintGapMs:Math.max(0,...ticks.slice(1).map((v,i)=>v-ticks[i])),official,checks:{}};
   phase.retainedPacketChecked=!!retained;
   for(const key of ['hostConfig','frameSelection','timelineId','pendingReads','unchangedReads','fallbackFrames'])phase[key]=after[key];
   if(mode!=='native'&&((fx!==null&&after.frameSelection?.fxMode!==fx)||
       (cache!==null&&Math.abs((after.frameSelection?.playbackCacheSeconds??-1)-cache)>1e-6)))
    throw Error('Live FX/cache settings mismatch '+JSON.stringify(after.frameSelection));
   if(mode!=='native'&&flags!==null){
    const s=after.frameSelection;
    if(s?.miscFlags!==flags||((flags&1)&&s.queryState===0&&(s.selectedIndex!==s.requestedIndex||after.fallbackFrames>before.fallbackFrames)))
     throw Error('Cache flag mismatch '+JSON.stringify(phase));
   }
   if(mode!=='native'&&rate!==null&&Math.abs((after.frameSelection?.playRate??0)-rate)>.001)
    throw Error('Playback rate mismatch '+JSON.stringify(phase));
   if(__DELAY__!==null&&mode!=='native'){
    const s=after.frameSelection, fps=after.sourceFrameRate;
    if(!s||s.timelineId!==after.timelineId||s.videoDelayMs!==__DELAY__||after.hostConfig.video_delayms!==__DELAY__||
       !Number.isFinite(s.writePosition)||!Number.isFinite(s.outputLatencyMs)||s.queryState!==0)
      throw Error('Missing playback clock or video delay '+JSON.stringify(after));
    phase.queryErrorFrames=s.requestedIndex-(s.writePosition-s.playRate*(s.outputLatencyMs+s.videoDelayMs)/1000)*fps;
    if(Math.abs(phase.queryErrorFrames)>2||Math.abs(s.cacheOffsetMs-(s.selectedIndex-s.requestedIndex)*1000/fps)>1e-5)
      throw Error('Playback timing mismatch '+JSON.stringify(phase.queryErrorFrames));
   }
   for(const key of ['captureFailures','droppedFrames','transportLatencyMs','captureMs'])phase[key]=after[key];
   phase.transportSequenceGaps=sequences.slice(1).reduce((n,v,i)=>n+Math.max(0,v-sequences[i]-1),0);
   phase.longTasks=longTasks.map(t=>({startMs:t.start-begin,durationMs:t.duration}));
   const gaps=values=>values.flatMap((v,i)=>i&&v-values[i-1]>25?[{atMs:v-begin,gapMs:v-values[i-1]}]:[]);
   phase.receiveGaps=gaps(receiveTicks);phase.paintGaps=gaps(ticks);
   phase.receiveSpanSeconds=(receiveTicks.at(-1)-receiveTicks[0])/1000;
   phase.refreshFPS=refreshTicks.length/elapsed;
   phase.refreshSpanFPS=(refreshTicks.length-1)*1000/(refreshTicks.at(-1)-refreshTicks[0]);
   phase.firstSequence=sequences[0];phase.lastSequence=sequences.at(-1);
   phase.beforeCaptured=before.capturedFrames;phase.afterCaptured=after.capturedFrames;
   phase.firstReceiveOffsetMs=receiveTicks[0]-begin;phase.lastReceiveOffsetMs=receiveTicks.at(-1)-begin;
   const drawn=new Set(paintedSequences);
   phase.receivedButNotPainted=sequences.filter(id=>id>paintedSequences[0]&&id<paintedSequences.at(-1)&&!drawn.has(id));
   phase.rendererDrops=rendererDrops;phase.maxPaintAgeMs=Math.max(0,...paintAges);phase.meanPaintAgeMs=paintAges.reduce((a,b)=>a+b,0)/Math.max(1,paintAges.length);
   phase.clearedFrames=after.clearedFrames-before.clearedFrames;
   if(barcode&&official?.frameIds&&received.length&&received[0]<received.at(-1)) {
    const seen=new Set(received);
    phase.observedButNotReceived=official.frameIds.filter(id=>id>received[0]&&id<received.at(-1)&&!seen.has(id));
   }
   if(mode!=='native') {
    for(const metric of ['capturedFPS','receivedFPS','paintedFPS','uniqueReceivedFPS','uniquePaintedFPS'])
     phase.checks[metric]={actual:phase[metric],minimum,passed:minimum===null?null:Number.isFinite(phase[metric])&&phase[metric]>=minimum};
    phase.checks.smokeFrames={actual:phase.painted.distinct,minimumExclusive:30,passed:phase.painted.distinct>30};
    phase.ok=minimum===null?phase.checks.smokeFrames.passed:Object.entries(phase.checks).filter(([name])=>name!=='smokeFrames').every(([,check])=>check.passed);
    // Count each source ID once per complete second, even if it was
    // repainted. Missing seconds must be visible, including a stalled tail.
    const counts=(ids,stamps)=>{
     const windows=Array.from({length:Math.floor(elapsed)},()=>new Set());
     for(let i=0;i<ids.length;++i)windows[Math.floor((stamps[i]-begin)/1000)]?.add(ids[i]);
     return windows.map(values=>values.size);
    };
    phase.distinctReceivedPerSecond=counts(received,receiveTicks);
    phase.distinctPaintedPerSecond=counts(painted,ticks);
    if(windowFloor!==null){
     const values=phase.distinctPaintedPerSecond.concat(phase.distinctReceivedPerSecond);
     const worst=values.length?Math.min(...values):0;
     phase.checks.sustained={actual:worst,minimum:windowFloor,passed:worst>=windowFloor};
     phase.ok&&=phase.checks.sustained.passed;
    }
    if(maxSkipped!==null){phase.checks.skippedFrames={maximum:maxSkipped,passed:phase.received.skipped<=maxSkipped&&phase.painted.skipped<=maxSkipped&&phase.transportSequenceGaps<=maxSkipped&&phase.rendererDrops<=maxSkipped&&phase.clearedFrames===0};phase.ok&&=phase.checks.skippedFrames.passed;}
   } else {
    phase.checks.nativeObservation={passed:official? !official.error&&official.samples>0&&official.changedFrames>0:null};
    phase.ok=phase.checks.nativeObservation.passed;
   }
   result.phases.push(phase);
   }
   await reaper.audio.controlTransport('stop');await stream?.close();stream=null;renderer?.clear();renderer=null;if(raf)cancelAnimationFrame(raf);raf=0;await sleep(200);
  }
  const appPhases=result.phases.filter(p=>p.mode!=='native');
  result.ok=appPhases.length?appPhases.every(p=>p.ok)&&result.phases.filter(p=>p.mode==='native'&&probe).every(p=>p.ok):result.phases.every(p=>p.ok===true);
 }catch(e){result.ok=false;result.error=String(e);result.stack=e.stack;}
 finally{renderer?.clear();videoRenderer?.dispose();if(raf)cancelAnimationFrame(raf);await stream?.close().catch(()=>{});}
 await reaper.host.send(JSON.stringify(result));
})();</script>'''
RUNNER = r'''
local r=reaper
local root=r.GetResourcePath()
local function write(name,text)local f=assert(io.open(root..'/'..name,'w'));f:write(text);f:close()end
local function main()
 assert(r.APIExists('ReaWeb_Open'),'extension not loaded')
 r.SetExtState('VideoCadence','duration','__DURATION__',false)
 write('setup.txt','before insert')
 r.GetSetProjectInfo(0,'PROJECT_SRATE',48000,true)
 r.InsertMedia(root..'/__MEDIA__',1)
 write('setup.txt','inserted')
 assert(r.GetMediaItem(0,0),'media import failed')
 local fps,drop=r.TimeMap_curFrameRate(0)
 r.SetExtState('VideoCadence','fps',string.format('%.17g',fps),false)
 r.SetExtState('VideoCadence','drop',tostring(drop),false)
 local fmt='__HOST_FORMAT__'
 if fmt~='' then
  local master=r.GetMasterTrack(0)
  local fx=r.TrackFX_AddByName(master,'Video processor',false,-1)
  assert(fx>=0 and r.TrackFX_SetNamedConfigParm(master,fx,'VIDEO_CODE',
    "colorspace='"..fmt.."'; gfx_blit(0); gfx_set(0,1,0,1); gfx_fillrect(0,0,16,16);"),'forcing final frame format failed')
 end
 r.Audio_Init()
 write('setup.txt','audio initialized')
 local id=r.ReaWeb_Open(root..'/app/index.html');assert(id>0,r.ReaWeb_GetLastError())
 write('setup.txt','opened')
 local begin=r.time_precise()
 local last_progress=''
 local function poll()
  local progress=r.GetExtState('VideoCadence','progress')
  if progress~=last_progress then last_progress=progress;write('progress.txt',progress)end
  local result=r.ReaWeb_Receive(id)
  if result~='' then write('result.json',result);write('diagnostics.json',r.ReaWeb_GetDiagnostics(id));r.ReaWeb_Close(id);r.OnStopButton();if r.GetToggleCommandState(50125)==1 then r.Main_OnCommand(50125,0)end;return end
  if r.time_precise()-begin>__TIMEOUT__ then write('error.txt','Page timeout');return end
  r.defer(poll)
 end
 r.defer(poll)
end
local ok,err=xpcall(main,debug.traceback);if not ok then write('error.txt',err)end
'''

def main():
 p=argparse.ArgumentParser(description=__doc__)
 for key in ('profile','reaper','extension','media'):p.add_argument('--'+key,type=Path,required=True)
 p.add_argument('--duration',type=int,default=10)
 p.add_argument('--warmup',type=float,default=1.5)
 p.add_argument('--native-probe',type=Path)
 p.add_argument('--resource-source',type=Path,help='Resource directory supplying license and macOS audio configuration')
 p.add_argument('--ffmpeg62-dir',type=Path,help='Windows only. Stage the five shared FFmpeg 62 decoder libraries from this directory')
 p.add_argument('--minimum-unique-fps',type=float,help='Require capture, receive, paint and unique-frame rates to meet this floor; omitted runs are smoke tests')
 p.add_argument('--minimum-window-fps',type=int,help='Require at least this many distinct barcode IDs received and drawn in every complete second')
 p.add_argument('--max-skipped-frames',type=int,help='Maximum numbered-frame and transport sequence gaps per phase')
 p.add_argument('--phases',default='native,app,both',help='Comma-separated phases: native,app,both')
 p.add_argument('--project-fps',type=float,default=60)
 p.add_argument('--video-delay-ms',type=int,help='Set and verify REAPER video delay in the isolated playback profile')
 p.add_argument('--playback-cache',type=float,choices=(0.1,0.25,0.5,1,1.5,2),help='Official video playback cache in seconds')
 p.add_argument('--fx-mode',type=int,choices=range(4),help='Official video FX cache mode in the isolated profile')
 p.add_argument('--misc-flags',type=int,choices=range(8),help='Check live video module flags and exact-only playback')
 p.add_argument('--play-rate',type=float,help='Verify playback rate in a disposable profile')
 p.add_argument('--verify-idle',action='store_true',help='Check duplicate suppression before playback')
 p.add_argument('--sync-seconds',type=int,default=0,help='Sample the host clock during four-second loops before the app phase')
 p.add_argument('--presentation',choices=('auto','smooth','low-latency'),default='auto')
 p.add_argument('--renderer',choices=('event','continuous','buffered','worker'),default='buffered')
 p.add_argument('--linux-audio',choices=('pulse','dummy'),default='pulse',help='Audio clock for the disposable Linux profile')
 p.add_argument('--continuous-raf',action='store_true',help='Legacy alias selecting the continuous renderer')
 p.add_argument('--no-barcode',action='store_true')
 p.add_argument('--source-resolution',action='store_true')
 p.add_argument('--video-format',choices=('rgba8','i420'),default='rgba8')
 p.add_argument('--host-format',choices=('RGBA','YV12','YUY2'),help='Force a final Video Processor format and verify its FourCC with the native probe')
 p.add_argument('--project-matrix',choices=('bt601','bt709','bt2020'),help='Set the project YUV matrix in the disposable profile and check source metadata')
 p.add_argument('--gpu',action='store_true')
 p.add_argument('--verify-pixels',action='store_true',help='Compare paused native RGB, full-resolution stream and GPU readback')
 args=p.parse_args()
 if args.ffmpeg62_dir and sys.platform!='win32':p.error('--ffmpeg62-dir requires Windows')
 if args.host_format and not args.verify_pixels:p.error('--host-format requires --verify-pixels')
 if args.project_matrix and (not args.verify_pixels or args.host_format=='RGBA'):p.error('--project-matrix requires --verify-pixels and a YUV source')
 if args.video_format=='i420' and not(args.source_resolution and args.gpu):p.error('I420 requires --source-resolution and --gpu')
 if args.verify_pixels and not (args.source_resolution and args.gpu and args.native_probe):p.error('--verify-pixels requires --source-resolution, --gpu and --native-probe')
 if args.verify_pixels and args.renderer=='worker':p.error('--verify-pixels requires the direct GPU renderer')
 phases=args.phases.split(',')
 if not phases or any(mode not in ('native','app','both') for mode in phases) or len(set(phases))!=len(phases):p.error('--phases must contain distinct native, app or both entries')
 if args.play_rate is not None and not .25<=args.play_rate<=4:p.error('Playback rate must be 0.25–4')
 if args.sync_seconds and (phases!=['app'] or args.sync_seconds<20 or args.video_delay_ms is None):
  p.error('--sync-seconds requires at least 20 seconds, --phases app and --video-delay-ms')
 if args.verify_pixels and phases==['native']:p.error('--verify-pixels requires an app or both phase')
 if args.duration<=0 or not math.isfinite(args.project_fps) or args.project_fps<=0:p.error('Duration and project FPS must be positive')
 if not math.isfinite(args.warmup) or args.warmup<0:p.error('--warmup must be finite and nonnegative')
 if args.minimum_unique_fps is not None and (not math.isfinite(args.minimum_unique_fps) or args.minimum_unique_fps<=0):p.error('--minimum-unique-fps must be finite and positive')
 if args.minimum_window_fps is not None and (args.minimum_window_fps<=0 or args.no_barcode or phases==['native']):p.error('--minimum-window-fps requires a positive count, barcode input and an app or both phase')
 if args.max_skipped_frames is not None and (args.max_skipped_frames<0 or args.no_barcode):p.error('--max-skipped-frames requires barcode input and a nonnegative limit')
 if phases==['native'] and not args.native_probe:p.error('--phases native requires --native-probe')
 if phases==['native'] and args.minimum_unique_fps is not None:p.error('--minimum-unique-fps requires an app or both phase')
 root=args.profile.resolve();root.mkdir(parents=True,exist_ok=False)
 for name in ('UserPlugins','EmptyPlugins','app'): (root/name).mkdir()
 shutil.copy2(args.extension,root/'UserPlugins'/args.extension.name)
 if args.native_probe:shutil.copy2(args.native_probe,root/'UserPlugins'/args.native_probe.name)
 source=args.reaper.resolve().parent;exe=args.reaper.resolve();resources=args.resource_source.resolve() if args.resource_source else source
 config='[reaper]\nloadlastproj=0\nshowlastproj=0\nsplash=0\nverchk=0\nerrnowarn=5\nhasrecentlyopened=1\nnewprojdo=0\nvstfullstate=58181\nvstpath64=\nvstpath=\nprojfrbase=60\nprojfrdrop=0\n'
 config=config.replace('projfrbase=60',f'projfrbase={round(args.project_fps)}').replace('projfrdrop=0',f'projfrdrop={int(args.project_fps!=round(args.project_fps))}')
 if args.video_delay_ms is not None:config+=f'video_delayms={args.video_delay_ms}\n'
 if args.project_matrix:
  flags=0x100|(('bt601','bt709','bt2020').index(args.project_matrix)<<16)
  config+=f'projvidflags={flags}\n'
 if sys.platform=='win32':
  exe=root/'reaper.exe';shutil.copy2(args.reaper,exe);(root/'Plugins').mkdir()
  for name in ('reaper_video.dll','reaper_wave.dll','FFmpeg.dll'):shutil.copy2(source/'Plugins'/name,root/'Plugins'/name)
  if args.ffmpeg62_dir:
   for name in ('avcodec-62.dll','avformat-62.dll','avutil-60.dll','swscale-9.dll','swresample-6.dll'):
    shutil.copy2(args.ffmpeg62_dir/name,root/'UserPlugins'/name)
  config+='clap_path_win64='+str(root/'EmptyPlugins')+'\n[audioconfig]\nmode=4\ndummy_srate=48000\ndummy_blocksize=256\nwaveout_devicein=-1\nwaveout_deviceout=0\nwaveout_srate=48000\nwaveout_bps=16\nwaveout_bs=256\nwaveout_numblocks=4\nwaveout_nch_out=2\n'
 elif sys.platform=='darwin':
  resources=args.resource_source.resolve() if args.resource_source else Path.home()/'Library/Application Support/REAPER'
  previous=configparser.RawConfigParser(strict=False);previous.read(resources/'reaper.ini')
  if previous.has_section('reaper'):config+=''.join(k+'='+v+'\n' for k,v in previous['reaper'].items() if k.startswith('coreaudio'))
  for path in (root/'UserPlugins').iterdir():subprocess.run(['codesign','--force','--sign','-',str(path)],check=True)
 else:
  config+=f'linux_audio_mode={2 if args.linux_audio=="dummy" else 3}\nlinux_audio_srate=48000\nlinux_audio_bsize=256\nlinux_audio_nch_out=2\n'
  stage_linux_video_runtime(args.extension,root/'UserPlugins')
 for name in ('reaper-license.rk','reaper-install-rev.txt'):
  if (resources/name).exists():shutil.copy2(resources/name,root/name)
 media_name='motion.avi' if args.media.suffix.lower()=='.avi' else 'motion.mp4'
 shutil.copy2(args.media,root/media_name)
 config+='[reaper_video]\nvisible=0\nleft=1450\ntop=100\nright=1840\nbottom=432\nresize_vidwin=0\n'
 if args.playback_cache is not None:config+=f'playback_cache={args.playback_cache}\n'
 if args.misc_flags is not None:config+=f'misc_flags={args.misc_flags}\n'
 if args.fx_mode is not None:config+=f'fx_mode={args.fx_mode}\n'
 (root/'reaper.ini').write_text(config)
 stage_video_preview_renderers(root/'app')
 options={'resolution':'source','updateRate':'auto'} if args.source_resolution else {'width':1280,'height':720,'updateRate':'auto'}
 if args.video_format!='rgba8':options['format']=args.video_format
 page=PAGE.replace('__HOST_FORMAT__',json.dumps(args.host_format)).replace('__MATRIX__',json.dumps(args.project_matrix))
 for name,value in [('PRESENTATION',args.presentation),('FLAGS',args.misc_flags),('CACHE',args.playback_cache),('FX',args.fx_mode),('RATE',args.play_rate),('SOAK',args.sync_seconds),('IDLE',args.verify_idle)]:
  page=page.replace('__'+name+'__',json.dumps(value))
 page=page.replace('__DELAY__',json.dumps(args.video_delay_ms))
 page=page.replace('__GPU__',str(args.gpu).lower()).replace('__FORMAT__',json.dumps(args.video_format)).replace('__VERIFY_PIXELS__',str(args.verify_pixels).lower()).replace('__OPTIONS__',json.dumps(options))
 (root/'app/index.html').write_text(page.replace('__RENDERER__',json.dumps('continuous' if args.continuous_raf else args.renderer)).replace('__BARCODE__',str(not args.no_barcode).lower()).replace('__MINIMUM__',json.dumps(args.minimum_unique_fps)).replace('__WINDOW_FLOOR__',json.dumps(args.minimum_window_fps)).replace('__MAX_SKIPPED__',json.dumps(args.max_skipped_frames)).replace('__WARMUP__',str(args.warmup)).replace('__PHASES__',json.dumps(phases)),encoding='utf-8')
 timeout=90+args.sync_seconds+math.ceil(args.duration+args.warmup)*len(phases)
 runner=RUNNER.replace('__MEDIA__',media_name).replace('__HOST_FORMAT__',args.host_format or '')
 (root/'runner.lua').write_text(runner.replace('__DURATION__',str(args.duration)).replace('__TIMEOUT__',str(timeout-5)))
 env=os.environ.copy();env['CLAP_PATH']=str(root/'EmptyPlugins');env['REAWEB_CADENCE_PROBE']='1'
 with (root/'process.log').open('w') as log:
  proc=subprocess.Popen([str(exe),'-newinst','-cfgfile',str(root/'reaper.ini'),'-new','-ignoreerrors','-nosplash',str(root/'runner.lua')],cwd=root,env=env,stdout=log,stderr=log)
  try:
   for _ in range(timeout*2):
    if (root/'result.json').exists() or (root/'error.txt').exists() or proc.poll() is not None:break
    time.sleep(.5)
  finally:
   if proc.poll() is None:
    proc.terminate()
    try:proc.wait(timeout=5)
    except subprocess.TimeoutExpired:proc.kill();proc.wait()
 if (root/'error.txt').exists():raise RuntimeError((root/'error.txt').read_text())
 result=json.loads((root/'result.json').read_text(encoding='utf-8'));print(json.dumps(result,indent=2))
 if not result['ok']:raise SystemExit(1)
if __name__=='__main__':main()
