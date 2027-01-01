/// <reference path="../runtime/reaper.d.ts" />
async function browserIsolation() {
  const config: ReaWebWindowOpenOptions = {crossOriginIsolation: 'required'};
  const web = (await reaper.system.getCapabilities()).webRuntime;
  const support: boolean | null = web.crossOriginIsolation.supported;
  const worker: boolean | null = web.browser.worker;
  const reason: string | null = web.crossOriginIsolation.reason;
  void config; void support; void worker; void reason;
  // @ts-expect-error Only explicit off/required modes are supported.
  const invalid: ReaWebWindowOpenOptions = {crossOriginIsolation: 'auto'};
}
async function projectVideo() {
  const caps: ReaWebVideoCapabilities = await reaper.video.getCapabilities();
  await reaper.video.openStream({updateRate: 30000 / 1001});
  await reaper.video.openStream({updateRate: 75});
  const source: ReaWebVideoSourceInfo = await reaper.video.getSourceInfo();
  const hostFormat: 'RGBA' | 'YV12' | 'YUY2' | null = source.hostFormat;
  const fps: number | null = source.projectFrameRate;
  const dropFrame: boolean | null = source.dropFrame;
  void hostFormat; void fps; void dropFrame;
  await reaper.video.openStream({resolution:'source'});
  await reaper.video.openStream({resolution:'fit',width:1920,height:1080,preserveAspect:true});
  const stream: ReaWebStream = await reaper.video.openStream({source: 'project', width: 1280, height: 720, updateRate: 'auto'});
  stream.on('data', frame => { const bytes: Uint8Array = frame.bytes; const reset: boolean | undefined = frame.discontinuity; void bytes; void reset; });
  await stream.close();
  const state: ReaWebVideoState = await reaper.video.getState();
  const diagnostics: ReaWebVideoDiagnostics = await reaper.video.getDiagnostics();
  const timeline: number | undefined = stream.latest()?.timelineId;
  const delay: number | null = diagnostics.hostConfig.video_delayms;
  const delta: number | undefined = diagnostics.frameSelection?.cacheOffsetMs;
  const flags: number | undefined = diagnostics.frameSelection?.miscFlags;
  const repeats: number = diagnostics.unchangedReads;
  void timeline; void delay; void delta; void flags; void repeats;
  const tracks = await reaper.realtime.subscribe('track-controls', {
    tracks: ['{11111111-1111-1111-1111-111111111111}'], properties: ['volume', 'solo'],
    onData(snapshot) {
      const solo: number | undefined = snapshot.tracks[0].solo;
      void solo;
    }
  });
  const reading: Readonly<ReaWebTrackControlsSnapshot> | null = tracks.latest();
  await tracks.close();
  void caps; void state; void diagnostics; void reading;
  // @ts-expect-error Project output is the only video source.
  await reaper.video.openStream({source: 'file'});
}

async function hostMessages() {
  const accepted: boolean = await reaper.host.send({type: 'setVolume', value: 0.5, nested: [null, true]});
  await reaper.host.send('text');
  await reaper.events.on('message', text => { const original: string = text; });
  // @ts-expect-error Host messages require JSON values.
  await reaper.host.send({callback: () => {}});
  // @ts-expect-error Message events carry strings.
  await reaper.events.on('message', (data: number) => {});
}

async function nativeServices() {
  const service = reaper.host.service('test');
  const pong: string = await service.invoke<string>('ping');
  const sent: void = service.send('message', {text: pong});
  const callback = (value: {text: string}) => console.log(value.text);
  const dispose = await service.on('changed', callback);
  await service.off('changed', callback);
  await dispose();
  // The frame event is what drives the page; Lua's content arrives as text.
  await reaper.events.on('frame', frame => console.log(frame.sequence, frame.lua?.length, frame.luaAgeMs));
  await reaper.events.on('trackSelectionChanged', event => console.log(event.count, event.revision));
  await reaper.events.on('transportChanged', event => console.log(event.rate, event.recording));
  await reaper.events.on('projectChanged', event => console.log(event.projects));
  await reaper.events.on('currentRegionChanged', event => console.log(event.region?.name));
  void sent;
}
export {};

// Public Runtime names must match the reviewed inventory; no flat aliases may leak through.
type RuntimeAssert<T extends true> = T;
type RuntimeEqual<A, B> = [A] extends [B] ? ([B] extends [A] ? true : false) : false;
type NoFlatRuntime = RuntimeAssert<RuntimeEqual<Extract<keyof ReaWebAPI, `ReaWeb${string}` | 'ready'>, never>>;

type windowSurface = RuntimeAssert<RuntimeEqual<keyof ReaWebAPI['window'], 'open' | 'openDev' | 'getSize' | 'setSize' | 'getPosition' | 'setPosition' | 'show' | 'hide' | 'getState' | 'getMaxRefreshRate' | 'setTitle' | 'setIcon' | 'setIconVisible' | 'setFrameless' | 'setCornerRadius' | 'focus' | 'setDocked' | 'isDocked' | 'setKeyboardCapture' | 'setDawKeyboard' | 'setShortcutRouting' | 'setMouseMode' | 'setMouseRegions' | 'close' | 'reload'>>;
type themeSurface = RuntimeAssert<RuntimeEqual<keyof ReaWebAPI['theme'], 'getColors' | 'apply'>>;
type dialogSurface = RuntimeAssert<RuntimeEqual<keyof ReaWebAPI['dialog'], 'openFile' | 'saveFile' | 'selectFolder'>>;
type eventsSurface = RuntimeAssert<RuntimeEqual<keyof ReaWebAPI['events'], 'on' | 'off'>>;
type lifecycleSurface = RuntimeAssert<RuntimeEqual<keyof ReaWebAPI['lifecycle'], 'ready' | 'on'>>;
type lifecycleEvents = RuntimeAssert<RuntimeEqual<Parameters<ReaWebAPI['lifecycle']['on']>[0], 'before-close' | 'before-reload' | 'cleanup'>>;
type debugSurface = RuntimeAssert<RuntimeEqual<keyof ReaWebAPI['debug'], 'log' | 'warn' | 'error' | 'inspect' | 'getLogs' | 'getDiagnostics' | 'openDevTools'>>;
type fsSurface = RuntimeAssert<RuntimeEqual<keyof ReaWebAPI['fs'], 'openMedia' | 'openWrite' | 'readText' | 'readTextBatch' | 'writeText' | 'readBinary' | 'writeBinary' | 'readFile' | 'writeFile' | 'moveFile' | 'getKnownFolder' | 'getKnownFolders' | 'stat' | 'readDirectory' | 'makeDirectory' | 'watch'>>;
type audioSurface = RuntimeAssert<RuntimeEqual<keyof ReaWebAPI['audio'], 'openSource' | 'getFileInfo' | 'getWaveform' | 'getTrackMeter' | 'getSelectedTrackRef' | 'getTrackMix' | 'applyTrackGain' | 'controlTransport' | 'getFxRef' | 'setFxParameterLatest' | 'setTrackValueLatest' | 'openStream' | 'resetMeter' | 'decodeMeter'>>;
type clipboardSurface = RuntimeAssert<RuntimeEqual<keyof ReaWebAPI['clipboard'], 'readText' | 'writeText' | 'readBinary' | 'writeBinary'>>;
type dragDropSurface = RuntimeAssert<RuntimeEqual<keyof ReaWebAPI['dragDrop'], 'startFiles' | 'startText'>>;
type appSurface = RuntimeAssert<RuntimeEqual<keyof ReaWebAPI['app'], 'getInfo' | 'getId' | 'getName' | 'getVersion' | 'getRootPath' | 'getDataPath'>>;
type systemSurface = RuntimeAssert<RuntimeEqual<keyof ReaWebAPI['system'], 'getPlatform' | 'getArchitecture' | 'revealInFileManager' | 'openExternal' | 'getCapabilities' | 'getDevices' | 'getDisplays' | 'openMIDIInput' | 'schedule'>>;
type transactionSurface = RuntimeAssert<RuntimeEqual<keyof ReaWebAPI['transaction'], 'beginUndo' | 'endUndo' | 'withUndo'>>;

async function contract() {
  const entries = await reaper.fs.readDirectory('presets', {versions:true});
  const version: string | undefined = entries[0]?.version;
  const batch = await reaper.fs.readTextBatch('presets', ['a.json', 'b.csv'] as const);
  for (const item of batch) {
    const value: string = item.error === undefined ? item.text : item.error;
    void value;
  }
  void version;
  const text: string = await reaper.fs.readFile('data.json');
  const bytes: Uint8Array = await reaper.fs.readFile('data.bin', {encoding:'binary'});
  await reaper.fs.writeFile('copy.bin', bytes, {encoding:'binary'});
  const value: number = await reaper.transaction.withUndo('edit', async () => 42);
  const runtime: ReaWebRuntimeInfo = (await reaper.system.getCapabilities()).webRuntime;
  const contractVersion: 1 = runtime.contract;
  // @ts-expect-error Binary writes must explicitly select their encoding.
  await reaper.fs.writeFile('copy.bin', bytes);
  // @ts-expect-error The WebView has no top-level REAPER mirror.
  await reaper.CountTracks(0);
  // @ts-expect-error The batch builder and call-array entry point were retired.
  await reaper.transaction.batch([]);
  // @ts-expect-error Native output buffer configuration is no longer a WebView operation.
  await reaper.debug.setBufferSize(65536);
}

async function runtimeContract(track: ReaWebTrackRef, take: { type: "MediaItem_Take"; id: string }) {
  const icon: boolean = await reaper.window.setIcon('logo.svg');
  const iconVisibility: boolean = await reaper.window.setIconVisible(false);
  const displayHz: number | null = await reaper.window.getMaxRefreshRate();
  const iconVisible: boolean = (await reaper.window.getState()).iconVisible;
  // @ts-expect-error Icon visibility requires a boolean.
  await reaper.window.setIconVisible('false');
  // @ts-expect-error Window icons require a local path string.
  await reaper.window.setIcon(new Uint8Array());
  const windowId: number = await reaper.window.open('other/index.html');
  const hiddenId: number = await reaper.window.open('other/index.html', {hidden:true});
  const framelessId: number = await reaper.window.open('other/index.html', {frameless:true, resizable:false});
  const frameState: boolean = (await reaper.window.getState()).framelessActive;
  const appearance: ReaWebWindowState = await reaper.window.setFrameless(true);
  const rounded: ReaWebWindowState = await reaper.window.setCornerRadius(24);
  const radius: number = rounded.cornerRadius;
  const clipped: boolean = rounded.cornerRadiusActive;
  const moved: {source: string; path: string; bytes: number} = await reaper.fs.moveFile('source.wav', 'target.wav', {overwrite: true});
  const desktop: string | null = await reaper.fs.getKnownFolder('desktop');
  const known: Record<ReaWebKnownFolder, string | null> = await reaper.fs.getKnownFolders();
  const selectedFolders = await reaper.fs.getKnownFolders(['music', 'documents']);
  const music: string | null = selectedFolders.music;
  // @ts-expect-error Only the requested keys are present.
  selectedFolders.cache;
  // @ts-expect-error Directory names are restricted to the known folder keys.
  await reaper.fs.getKnownFolder('profile');
  // @ts-expect-error Live frame changes require a boolean.
  await reaper.window.setFrameless(1);
  // @ts-expect-error Corner radii are numeric.
  await reaper.window.setCornerRadius('24');
  // @ts-expect-error File moves require separate source and target paths.
  await reaper.fs.moveFile({source: 'source.wav', target: 'target.wav'});

  const transparentId: number = await reaper.window.open('other/index.html', {frameless:true, transparent:true});
  const overlayId: number = await reaper.window.open('other/index.html', {layer:'overlay', mouseMode:'regions', mouseRegions:[]});
  const mouseUpdated: boolean = await reaper.window.setMouseRegions([{x:0,y:0,width:40,height:80}]);
  await reaper.window.setMouseMode('passthrough');
  // @ts-expect-error Layer is a creation-time enum.
  reaper.window.open('other/index.html', {layer:'topmost'});
  // @ts-expect-error Mouse mode is an enum.
  reaper.window.setMouseMode('none');
  const alphaState: boolean = (await reaper.window.getState()).transparentActive;
  const alphaSupport: boolean | undefined = (await reaper.system.getCapabilities()).runtime.window?.transparency.supported;
  // @ts-expect-error Transparency requires a boolean.
  reaper.window.open('other/index.html', {transparent:1});
  // @ts-expect-error Creation flags require booleans.
  reaper.window.open('other/index.html', {resizable:1});
  // @ts-expect-error Hidden startup requires a boolean.
  reaper.window.open('other/index.html', {hidden:1});
  // @ts-expect-error JS child windows do not accept Lua instance keys.
  reaper.window.open('other/index.html', {instanceKey:'child'});
  // @ts-expect-error The old entry name was removed; use window.open.
  reaper.ReaWebOpen('legacy/index.html');
  // @ts-expect-error Flat Runtime compatibility aliases are intentionally absent.
  reaper.ReaWeb_Open('legacy/index.html');
  // @ts-expect-error Runtime readiness belongs to lifecycle.
  await reaper.ready;
  const ready: Readonly<ReaWebCapabilities> = await reaper.lifecycle.ready;
  const reserved: ReaWebRuntimeNamespace[] = ready.runtime.reservedNamespaces;
  // @ts-expect-error Transactions have moved out of lifecycle; no compatibility alias.
  reaper.lifecycle.batch([]);
  // @ts-expect-error Clipboard I/O is separate from filesystem I/O.
  reaper.fs.readClipboardText();
  // @ts-expect-error External links belong to system.
  reaper.window.openExternal('https://example.com');
  // @ts-expect-error Capability discovery belongs to system.
  reaper.debug.getCapabilities();
  // @ts-expect-error Installation identity is read-only.
  reaper.app.setId('my-app');
  // @ts-expect-error Choose startFiles or startText explicitly.
  reaper.dragDrop.start();
  // @ts-expect-error The agreed namespace is transaction, not edit.
  reaper.edit.batch([]);
  const text: string = await reaper.fs.readText('settings.json');
  const bytes: Uint8Array = await reaper.fs.readBinary('settings.bin');
  await reaper.fs.writeText('settings.json', text, {overwrite:true});
  await reaper.fs.writeBinary('settings.bin', bytes, {overwrite:true});
  // @ts-expect-error Text helpers require text, not binary buffers.
  await reaper.fs.writeText('settings.json', bytes);
  // @ts-expect-error Binary helpers require byte buffers, not text.
  await reaper.fs.writeBinary('settings.bin', text);
  const bounds: ReaWebBounds = await reaper.window.setSize(800, 600);
  const selected: string | null = await reaper.dialog.openFile({filters:[{name:'Audio', extensions:['wav','flac']}]});
  const cleanup: ReaWebDispose = await reaper.lifecycle.on('cleanup', async () => { await reaper.fs.writeFile('state.json','{}',{overwrite:true}); });
  const stop = await reaper.events.on('track-added', event => { const ids: string[] = event.guids; });
  const waveform: ReaWebWaveform = await reaper.audio.getWaveform('sample.wav', {points:1024});
  const meter: ReaWebTrackMeter = await reaper.audio.getTrackMeter(track);
  const ref = await reaper.audio.getSelectedTrackRef();
  if (ref) {
    await reaper.audio.getTrackMeter(ref);
    const mix = await reaper.audio.getTrackMix(ref);
    await reaper.audio.applyTrackGain(ref, mix.volume, 'Restore gain');
    await reaper.audio.controlTransport('pause');
    // @ts-expect-error Only the three transport buttons are supported.
    await reaper.audio.controlTransport('Main_OnCommand');
    await reaper.audio.setTrackValueLatest(ref, 'D_VOL', 0.5);
  }
  const theme: ReaWebTheme = await reaper.theme.getColors();
  const logs: ReaWebLogEntry[] = await reaper.debug.getLogs();
  // @ts-expect-error Take handles cannot be used as track meters.
  await reaper.audio.getTrackMeter(take);
  // @ts-expect-error Event payloads depend on their event name.
  await reaper.events.on('tempo-changed', event => { event.guids; });
  // @ts-expect-error Mirror methods still return Promise values.
  const wrong: ReaWebTrackRef | null = reaper.GetTrack(0, 0);
  await cleanup(); await stop();
}

async function mediaContract() {
  const media = await reaper.fs.openMedia('sample.wav');
  const url: string = media.url;
  const size: number = media.size;
  const type: string = media.type;
  const closed: boolean = await media.close();
  // @ts-expect-error Media URLs require a local path string.
  await reaper.fs.openMedia(new Uint8Array());
  // @ts-expect-error Media descriptors are read-only.
  media.url = 'other.wav';
  // @ts-expect-error Releasing a media URL is asynchronous.
  const immediate: boolean = media.close();
}

async function appContract() {
  const info: ReaWebAppInfo = await reaper.app.getInfo(); void info;
  const id: string = await reaper.app.getId();
  const name: string = await reaper.app.getName();
  const version: string | null = await reaper.app.getVersion();
  const root: string = await reaper.app.getRootPath();
  const data: string = await reaper.app.getDataPath();
  const platform: ReaWebPlatform = await reaper.system.getPlatform();
  const arch: ReaWebArchitecture = await reaper.system.getArchitecture();
  const revealed: boolean = await reaper.system.revealInFileManager(data);
  const copied: boolean = await reaper.dragDrop.startFiles([root + '/sample.wav']);
  const text: boolean = await reaper.dragDrop.startText('hello');
  const callback = (drop: ReaWebDropPayload) => { const path: string | undefined = drop.files[0]; };
  const dispose: ReaWebDispose = await reaper.events.on('native-drop', callback);
  await reaper.events.off('native-drop', callback);
  await dispose();
  // @ts-expect-error Removed duplicate logging API.
  reaper.debug.info('hello');
  // @ts-expect-error Namespace remains camelCase, without a lowercase alias.
  reaper.dragdrop.startText('hello');
}

async function streamContract() {
  const stream: ReaWebStream = await reaper.stream.open('test.video');
  const sequence: bigint | undefined = stream.latest()?.sequence;
  stream.on('data', packet => { const bytes: Uint8Array = packet.bytes; });
  await stream.close();
  const meter = await reaper.audio.openStream('meter', {source: 'master', updateRate: 30, forceMono: true, resetOnPlaybackStart: false});
  const reset: boolean = await reaper.audio.resetMeter(meter.info.name);
  const aggregate = await reaper.audio.openStream('spectrum', {source: 'selected-track', aggregate: true});
  await aggregate.close();
  const stop = await reaper.system.schedule(() => {}, {delay: 10, interval: 100});
  const watch = await reaper.fs.watch('.', event => console.log(event.type), {recursive: true});
  await reaper.clipboard.writeBinary('application/octet-stream', new Uint8Array([1]));
  const devices: ReaWebDevices = await reaper.system.getDevices();
  await stop(); await watch(); await meter.close();
  // @ts-expect-error Native timers use delay and interval in milliseconds.
  await reaper.system.schedule(() => {}, {delayMs: 10});
}

const meterSnapshot = reaper.audio.decodeMeter(new Float32Array(40), 2);
const exactSampleClips: bigint = meterSnapshot.sampleClipCount[0];
const exactTrueClips: bigint = meterSnapshot.truePeakClipCount[0];
void exactSampleClips; void exactTrueClips;

async function jsfxContract() {
  const association: import('../runtime/jsfx-webui.mjs').JSFXWebUIAssociation = {
    schema: 1, JSFX_WebUI: { entry: 'index.html', dawKeyboard: false, crossOriginIsolation: 'required', videoHighRefreshRate: true }
  };
  // @ts-expect-error The association must identify the local entry.
  const missingEntry: typeof association = { schema: 1, JSFX_WebUI: {} };
  void missingEntry;
  // @ts-expect-error Isolation uses a mode, not a boolean.
  association.JSFX_WebUI.crossOriginIsolation = true;
  // @ts-expect-error The refresh preference is a boolean.
  association.JSFX_WebUI.videoHighRefreshRate = 'true';
  // @ts-expect-error The keyboard preference is a boolean.
  association.JSFX_WebUI.dawKeyboard = 1;
  const { connectJSFX } = await import('../runtime/jsfx-webui.mjs');
  const jsfx = await connectJSFX(reaper);
  if ((await jsfx.getCapabilities()).features.identity) {
    const identity: import('../runtime/jsfx-webui.mjs').JSFXIdentity = await jsfx.getIdentity();
    const guid: readonly number[] = identity.fxGuid;
    const location: 'track' | 'input' | 'take' = identity.fxLocation;
    void guid; void location;
    // @ts-expect-error Instance identity is immutable.
    identity.fxGuid[0] = 1;
  }
  const size = await jsfx.editor.setSize(1035, 239);
  const width: number = size.width;
  const sizeOff: () => Promise<void> = await jsfx.editor.onSizeChange(next => console.log(next.revision));
  await sizeOff();
  // @ts-expect-error Editor dimensions are numbers.
  await jsfx.editor.setSize('1035', 239);
  // @ts-expect-error Editor preferences are immutable snapshots.
  size.width = width;
  const state = await jsfx.params.getState();
  // @ts-expect-error JSFX parameters have no section metadata.
  state.parameters[0].section;
  // @ts-expect-error JSFX parameters have no unit metadata.
  state.parameters[0].unit;
  // @ts-expect-error Enum metadata is a top-level parameter field.
  state.parameters[0].reaweb;
  const options = state.parameters[0].enum;
  if (options) {
    const value: number = options[0].value;
    const label: string = options[0].label;
    void value; void label;
    // @ts-expect-error Enum options are immutable snapshots.
    options[0].label = 'Changed';
    // @ts-expect-error Enum arrays are immutable snapshots.
    options.push({ value: 3, label: 'Other' });
  }
  const revision: string = state.revision;
  const result = await jsfx.params.set(0, .5);
  const applied: boolean = result.applied;
  await jsfx.params.beginEditGroup([0, 1]);
  await jsfx.params.setMany([{ index: 0, normalized: .4 }, { index: 1, normalized: .6 }]);
  await jsfx.params.endEditGroup();
  const off: () => Promise<void> = await jsfx.params.onChange(snapshot => console.log(snapshot.revision));
  await off();
  // @ts-expect-error Parameter state has no legacy root alias.
  jsfx.state;
  // @ts-expect-error Parameter snapshots are immutable.
  state.parameters[0].normalized = .4;
  // @ts-expect-error Writes accept normalized numbers only.
  await jsfx.params.set(0, { value: .4 });
  await jsfx.dispose();
}

async function workerVideoContract(reaper: ReaWebAPI, worker: Worker) {
  const stream = await reaper.video.openWorkerStream(worker, { resolution: 'source' });
  stream.on('data', frame => {
    const sequence: bigint = frame.sequence;
    void sequence;
    // @ts-expect-error Pixels belong to the rendering worker.
    frame.bytes;
  });
  await stream.close();
}

async function nativeVideoSurfaceContract(reaper: ReaWebAPI) {
  const capabilities = await reaper.video.getCapabilities();
  const backend: 'metal' | 'd3d11' | null = capabilities.nativePresentation.backend;
  const windowsPresentation: typeof capabilities.nativePresentation = { available: true, backend: 'd3d11' };
  const surface: ReaWebVideoSurface = await reaper.video.openSurface({ resolution: 'source', format: 'i420' });
  const renderer: 'native-metal' | 'native-d3d11' = surface.info.renderer;
  const readable: false = surface.readablePixels;
  const layout: ReaWebVideoSurfaceLayout = {
    rect: { x: -100, y: 20, width: 1920, height: 1080 },
    clip: { x: 0, y: 20, width: 800, height: 500 }
  };
  const applied: boolean = await surface.setLayout(layout);
  await surface.setLayout({ ...layout, preserveAspect: true });
  const diagnostics: ReaWebVideoSurfaceDiagnostics = await surface.getDiagnostics();
  const windowsDiagnostics: ReaWebVideoSurfaceDiagnostics = { closed: false, renderer: 'native-d3d11',
    refreshPeriodMs: null, singleRefreshSkips: 0,
    presentationCounter: 'dxgi-observed', presentationAvailable: false, presentedFrames: null, presentationFPS: null };
  const failedSurface: ReaWebVideoSurfaceDiagnostics = { closed: true, errorCode: 'VIDEO_RENDERER_UNAVAILABLE', error: 'Device initialization failed' };
  const closed: boolean = diagnostics.closed;
  const off = surface.on('close', error => console.log(error.code)); off();
  surface.on('error', error => console.log(error.message));
  await surface.close();
  void readable; void applied; void closed; void backend; void renderer; void windowsPresentation; void windowsDiagnostics; void failedSurface;
  // @ts-expect-error Native surfaces do not expose pixel data events.
  surface.on('data', () => {});
  // @ts-expect-error Native surfaces do not expose a byte-frame cache.
  surface.latest();
  // @ts-expect-error Native surfaces do not expose a readable stream queue.
  surface.read();
  // @ts-expect-error Native presentation does not become a readable canvas.
  surface.readablePixels = true;
  // @ts-expect-error Only implemented native presentation backends are exposed.
  const unsupportedRenderer: ReaWebVideoSurfaceDiagnostics = { closed: false, renderer: 'native-webgpu' };
}

async function realtimeContract(reaper: ReaWebAPI) {
  const caps: ReaWebRealtimeCapabilities = await reaper.realtime.getCapabilities();
  const sub = await reaper.realtime.subscribe('transport', {updateRate:120, onData(state) {
    const position: number = state.position;
    const musical: number[] = [state.playRate, state.tempo, state.beatPosition, state.timeSignature.numerator, state.timeSignature.denominator];
    void musical;
    const epoch: bigint = state.projectEpoch;
    void position; void epoch;
  }});
  const state: Readonly<ReaWebTransportSnapshot> | null = sub.latest();
  await sub.close();
  const diagnostics: ReaWebRealtimeDiagnostics = await reaper.realtime.getDiagnostics();
  const tracks = await reaper.realtime.subscribe('track-controls', {
    tracks: ['{11111111-1111-1111-1111-111111111111}'], properties: ['volume', 'solo'],
    onData(snapshot) {
      const solo: number | undefined = snapshot.tracks[0].solo;
      void solo;
    }
  });
  const reading: Readonly<ReaWebTrackControlsSnapshot> | null = tracks.latest();
  await tracks.close();
  void caps; void state; void diagnostics; void reading;
  const target = await reaper.audio.getFxRef({track:'track-guid', chain:'take', take:'take-guid', fx:'fx-guid'});
  await reaper.audio.setFxParameterLatest(target, 2, 0.5);
  // @ts-expect-error Take FX must identify the owning take.
  await reaper.audio.getFxRef({track:'track-guid', chain:'take', fx:'fx-guid'});
  const fx = await reaper.realtime.subscribe('fx-parameters', { track: 'track-guid', fx: 'fx-guid', parameters: [1, 0] });
  const normalized: number | undefined = fx.latest()?.values[0].normalized;
  void normalized;
  await fx.close();
  // @ts-expect-error Only implemented sources are exposed by this SDK.
  await reaper.realtime.subscribe('unknown');
}

async function audioFileSource(path: string, signal: AbortSignal) {
  const source = await reaper.audio.openSource(path);
  try {
    const {samples}: ReaWebAudioBlock = await source.readSamples({start: 1, sampleRate: 48000, channels: 2, frames: 512});
    const pcm: Float32Array = samples;
    for await (const part of source.readChunks({startFrame: 4, chunkFrames: 4096, signal})) pcm[0] = part.samples[0];
    // @ts-expect-error Single reads take frames, not chunkFrames.
    await source.readSamples({chunkFrames: 512});
  } finally { await source.close(); }
}
