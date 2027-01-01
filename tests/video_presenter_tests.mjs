import assert from 'node:assert/strict';
import { videoPreview } from './video_preview_module.mjs';
const { createCanvasRenderer, createVideoRenderer } = videoPreview;
let now=0,next=0;const callbacks=new Map();
globalThis.performance={now:()=>now};globalThis.requestAnimationFrame=fn=>{callbacks.set(++next,fn);return next};globalThis.cancelAnimationFrame=id=>callbacks.delete(id);
const flush=async()=>{for(let i=0;i<8;i++)await Promise.resolve()};
const wake=()=>{now+=17;const list=[...callbacks.values()];callbacks.clear();for(const fn of list)fn(now)};
globalThis.ImageData=class{constructor(data,width,height){Object.assign(this,{data,width,height})}};
const frame=n=>({sequence:BigInt(n),timestamp:n/60,bytes:new Uint8Array(16).fill(n)});
{
 let instance;globalThis.Worker=class{
  constructor(){instance=this;this.sent=[];this.terminated=false}
  postMessage(data,transfer){this.sent.push(data.type==='frame'?structuredClone(data,{transfer}):data);if(data.type==='probe'||data.type==='init')queueMicrotask(()=>this.onmessage({data:{type:data.type==='probe'?'probe':'ready',supported:true,kind:'webgl'}}))}
  terminate(){this.terminated=true}
 };
 const drawn=[],r=await createVideoRenderer({transferControlToOffscreen:()=>({})},{onDraw:id=>drawn.push(id)});
 const a=frame(1),b=frame(2),c=frame(3);r.push(a);r.push(b);for(let i=3;i<=6;i++)r.push(frame(i));r.push(c);
 assert.equal(a.bytes.byteLength,0);assert.equal(b.bytes.byteLength,0);assert.equal(c.bytes.byteLength,16);assert.equal(r.dropped,1);
 assert.deepEqual([...instance.sent.find(x=>x.type==='frame').frame.bytes],Array(16).fill(1));
 r.present(997,563,true);assert.deepEqual(instance.sent.at(-1),{type:'present',width:997,height:563,preserveAspect:true},'RGBA worker receives physical display sizing');
 r.clear();instance.onmessage({data:{type:'draw',generation:0,sequence:1n,dropped:0}});assert.equal(drawn.length,0);
 instance.onmessage({data:{type:'draw',generation:1,sequence:3n,dropped:0}});assert.deepEqual(drawn,[3n]);
 r.resize(3840,2160);assert.deepEqual(instance.sent.at(-1),{type:'resize',width:3840,height:2160,info:undefined});
 r.dispose();assert.ok(instance.terminated);r.push(frame(4));assert.equal(instance.sent.at(-1).type,'resize');
}
{
 const requests=[],shown=[],drawn=[];globalThis.createImageBitmap=(pixels,options)=>new Promise(resolve=>requests.push({pixels,options,resolve}));
 const canvas={width:2,height:2,getContext:type=>type==='bitmaprenderer'?{transferFromImageBitmap:image=>shown.push(image)}:null};
 const r=await createVideoRenderer(canvas,{platform:'macos',onDraw:id=>drawn.push(id)});
 r.push(frame(1));r.push(frame(2));wake();wake();assert.equal(requests.length,2);
 assert.deepEqual(requests[0].options,{premultiplyAlpha:'none',colorSpaceConversion:'none'});
 let closed=0;requests[1].resolve({id:2,close(){closed++}});await flush();requests[0].resolve({id:1,close(){closed++}});await flush();
 assert.deepEqual(drawn,[2n]);assert.equal(closed,1);assert.equal(r.dropped,1);
 r.push(frame(3));wake();r.clear();requests[2].resolve({id:3,close(){closed++}});await flush();
 assert.equal(closed,2);assert.equal(shown.at(-1),null);assert.deepEqual(drawn,[2n]);
 r.resize(3840,2160);assert.equal(canvas.width,3840);assert.equal(canvas.height,2160);
 r.push({...frame(4),width:4,height:2,bytes:new Uint8Array(32)});
 r.push({...frame(5),width:2,height:4,bytes:new Uint8Array(32)});wake();wake();
 assert.deepEqual(requests.slice(-2).map(r=>[r.pixels.width,r.pixels.height]),[[4,2],[2,4]],'Bitmap work retains its own geometry');
 requests[4].resolve({id:5,close(){closed++}});await flush();requests[3].resolve({id:4,close(){closed++}});await flush();
 assert.deepEqual([canvas.width,canvas.height],[2,4],'An older completion cannot restore stale dimensions');
 assert.equal(shown.at(-1).id,5);r.dispose();assert.equal(callbacks.size,0);
}
console.log('Video worker ownership, backpressure, stale completion and bitmap ordering passed');
{
 const calls = [], events = {}, errors = [], drawn = [];
 const gl = new Proxy({ MAX_TEXTURE_SIZE: 1, COMPILE_STATUS: 2, LINK_STATUS: 3, NO_ERROR: 0,
   getParameter: () => 64, getShaderParameter: () => true, getProgramParameter: () => true, getError: () => 0,
   getAttribLocation: () => 0, getUniformLocation: () => ({}),
 }, { get(target, key) { return target[key] ?? (String(key).startsWith('create') ? () => ({}) : (...args) => calls.push([key, ...args])); } });
 const canvas = { width: 2, height: 2, getContext: name => name === 'webgl2' ? gl : null,
   addEventListener: (name, fn) => { events[name] = fn; }, removeEventListener: name => { delete events[name]; } };
 const r = await createVideoRenderer(canvas, { platform: 'macos', format: 'i420', onDraw: id => drawn.push(id), onError: error => errors.push(error.code) });
 const info = { format: 'i420', colorMatrix: 'bt709', colorRange: 'limited', colorConversion: 'reaper-neon' };
 r.resize(6, 2, info); r.push({ sequence: 1n, timestamp: 0, bytes: new Uint8Array(18) }); wake();
 assert.deepEqual(drawn, [1n]);
 assert.deepEqual(calls.filter(c => c[0] === 'texImage2D').at(-1).slice(4, 6), [6, 3]);
 assert.equal(calls.filter(c => c[0] === 'texSubImage2D').length, 1, 'All planes use one texture upload');
 const uploads = calls.filter(c => c[0] === 'texSubImage2D').length;
 r.present(3, 6, true);
 assert.deepEqual([canvas.width, canvas.height], [3, 6]);
 assert.deepEqual(calls.filter(c => c[0] === 'uniform4f').at(-1).slice(2), [0, 2.5, 3, 1], 'Contain preserves the source aspect inside the display surface');
 assert.equal(calls.filter(c => c[0] === 'texSubImage2D').length, uploads, 'Resizing redraws the original texture without another pixel upload');
 r.present(3, 6, false);
 assert.deepEqual(calls.filter(c => c[0] === 'uniform4f').at(-1).slice(2), [0, 0, 3, 6], 'Fill uses the entire display surface');
 assert.deepEqual(drawn, [1n], 'Presentation changes do not count as new video frames');
 r.clear(); const draws = calls.filter(c => c[0] === 'drawArrays').length;
 r.present(6, 2, true);
 assert.equal(calls.filter(c => c[0] === 'drawArrays').length, draws, 'A cleared frame is not restored by a display resize');
 assert.throws(() => r.present(65, 2, true), { code: 'VIDEO_RENDER_LIMIT' });
 assert.throws(() => r.resize(6, 2, { ...info, colorMatrix: 'bt601' }), { code: 'VIDEO_RENDER_UNSUPPORTED' });
 assert.throws(() => r.resize(6, 2, { ...info, colorConversion: 'unknown' }), { code: 'VIDEO_RENDER_UNSUPPORTED' });
 events.webglcontextlost({ preventDefault() {} }); r.push({ sequence: 2n, timestamp: 0.1, bytes: new Uint8Array(18) }); wake(); assert.equal(drawn.length, 1);
 events.webglcontextrestored(); r.resize(6, 2, info); r.push({ sequence: 3n, timestamp: 0.2, bytes: new Uint8Array(18) }); wake(); assert.deepEqual(drawn, [1n, 3n]);
 assert.throws(() => r.resize(64, 48, info), { code: 'VIDEO_RENDER_LIMIT' });
 r.resize(6, 2, info); r.push({ sequence: 4n, timestamp: 0.3, bytes: new Uint8Array(17) }); wake(); assert.deepEqual(errors, ['VIDEO_RENDER_LIMIT']);
 const allocation = calls.filter(c => c[0] === 'texImage2D').length;
 r.push({ sequence: 5n, timestamp: 0.32, width: 4, height: 4, bytes: new Uint8Array(24) });
 r.push({ sequence: 6n, timestamp: 0.34, width: 8, height: 2, bytes: new Uint8Array(24) });
 wake(); wake();
 assert.deepEqual(calls.filter(c => c[0] === 'texImage2D').slice(allocation).map(c => c.slice(4, 6)), [[4, 6], [8, 3]],
   'Queued I420 frames retain their dimensions even when byte counts match');
 assert.deepEqual(drawn.slice(-2), [5n, 6n]);
 assert.deepEqual([canvas.width, canvas.height], [6, 2], 'Source resizing preserves the display surface');
 r.dispose(); assert.equal(Object.keys(events).length, 0);
}
console.log('I420 single-upload layout, color validation, context recovery and texture limits passed');

{
 const calls = [], events = {};
 const gl = new Proxy({getParameter: () => 64, getShaderParameter: () => true, getProgramParameter: () => true,
   getError: () => 0, NO_ERROR: 0, NEAREST: 9728, LINEAR: 9729, getAttribLocation: () => 0, getUniformLocation: (_, name) => name,
 }, {get(target, key){return target[key] ?? (String(key).startsWith('create') ? () => ({}) : (...args) => calls.push([key, ...args]));}});
 const canvas = {width: 8, height: 4, getContext: name => name === 'webgl' ? gl : null,
   addEventListener: (name, fn) => events[name] = fn, removeEventListener: name => delete events[name]};
 const painter = createCanvasRenderer(canvas);
 painter.configure({width: 8, height: 4}); painter.present(3, 6, true);
 painter.draw({width: 8, height: 4, bytes: new Uint8Array(128)});
 assert.deepEqual([canvas.width, canvas.height], [3, 6]);
 assert.deepEqual(calls.filter(c => c[0] === 'texImage2D').at(-1).slice(4, 6), [8, 4]);
 assert.deepEqual(calls.filter(c => c[0] === 'uniform4f').at(-1).slice(2), [0, 2.25, 3, 1.5]);
 const uploads = calls.filter(c => c[0] === 'texSubImage2D').length;
 const scaled = calls.filter(c => c[0] === 'useProgram').at(-1)[1];
 painter.present(8, 4, true);
 assert.notEqual(calls.filter(c => c[0] === 'useProgram').at(-1)[1], scaled);
 assert.deepEqual(calls.filter(c => c[0] === 'texParameteri').slice(-2).map(c => c[3]), [gl.NEAREST, gl.NEAREST]);
 painter.present(7, 5, false);
 assert.equal(calls.filter(c => c[0] === 'useProgram').at(-1)[1], scaled);
 assert.deepEqual(calls.filter(c => c[0] === 'texParameteri').slice(-2).map(c => c[3]), [gl.LINEAR, gl.LINEAR]);
 assert.deepEqual(calls.filter(c => c[0] === 'uniform4f').at(-1).slice(2), [0, 0, 7, 5]);
 assert.equal(calls.filter(c => c[0] === 'texSubImage2D').length, uploads, 'Resize reuses the uploaded source texture');
 assert.equal(calls.filter(c => c[0] === 'flush').length, 0);
 painter.draw({width: 4, height: 8, bytes: new Uint8Array(128)}, true);
 assert.deepEqual(calls.slice(-2).map(c => c[0]), ['drawArrays', 'flush']);
 assert.deepEqual([canvas.width, canvas.height], [7, 5], 'Source changes do not reset physical display dimensions');
 assert.deepEqual(calls.filter(c => c[0] === 'texImage2D').at(-1).slice(4, 6), [4, 8]);
 painter.clear(); const draws = calls.filter(c => c[0] === 'drawArrays').length;
 painter.present(4, 8, true); assert.equal(calls.filter(c => c[0] === 'drawArrays').length, draws);
 assert.throws(() => painter.present(65, 2), {code: 'VIDEO_RENDER_LIMIT'});
 painter.dispose();
 const inputCalls = [], outputCalls = [];
 const input = {putImageData: (...args) => inputCalls.push(args)};
 const output = {fillRect(){}, clearRect(){}, drawImage: (...args) => outputCalls.push(args)};
 const offscreen = {width: 1, height: 1, getContext: () => input};
 const fallback = {width: 8, height: 4, getContext: name => name === '2d' ? output : null,
   ownerDocument: {createElement: () => offscreen}};
 const software = createCanvasRenderer(fallback);
 software.present(3, 6, true); software.draw({width: 8, height: 4, bytes: new Uint8Array(128)});
 assert.deepEqual([offscreen.width, offscreen.height], [8, 4]);
 assert.deepEqual(outputCalls.at(-1).slice(1), [0, 2.25, 3, 1.5]);
 assert.equal(output.imageSmoothingQuality, 'high'); assert.equal(output.imageSmoothingEnabled, true);
 software.present(7, 5, false); assert.equal(inputCalls.length, 1, 'Canvas2D resizes retain the original pixels');
 software.clear(); const count = outputCalls.length; software.present(8, 4, true); assert.equal(outputCalls.length, count);
 software.dispose();
}
console.log('RGBA display sizing and retained source redraw passed');
