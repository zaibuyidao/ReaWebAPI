import test from 'node:test';
import assert from 'node:assert/strict';
import vm from 'node:vm';
import { appSource as app, videoPreview } from './video_preview_module.mjs';
const { surfaceLayout, createSurfaceLayout, nativePresentationRate } = videoPreview;

test('Demo checks the host format, converter and per-output alignment before requesting I420', () => {
  const context = vm.createContext({});
  vm.runInContext(app.slice(app.indexOf('function canRequestI420('), app.indexOf('async function detach(')), context);
  const info = { available: true, width: 1920, height: 1080, nativeFormat: 'i420',
    colorMatrix: 'bt709', colorRange: 'limited', colorConversion: 'reaper-sse' };
  for (const native of [true, false]) {
    assert.equal(context.canRequestI420(info, native), true, 'older extensions omit hostFormat');
    assert.equal(context.canRequestI420({ ...info, hostFormat: 'YV12', colorConversion: 'reaper-neon' }, native), true);
    for (const invalid of [{ hostFormat: 'YUY2' }, { hostFormat: 'RGBA' }, { hostFormat: null }, { available: false },
      { nativeFormat: null }, { width: 1919 }, { height: 1079 }, { colorMatrix: 'bt601' }, { colorRange: null }, { colorConversion: null }])
      assert.equal(context.canRequestI420({ ...info, ...invalid }, native), false, JSON.stringify(invalid));
    assert.equal(context.canRequestI420({ ...info, width: 1918 }, native), native);
  }
});

test('Demo fit comparison keeps the limiting edge and never enlarges small sources', () => {
  const profile = { resolution: 'fit', preserveAspect: true, width: 1280, height: 624 };
  const context = vm.createContext({ profileKey: JSON.stringify(profile), stream: { info: { width: 1109, height: 624 } },
    source: { width: 1920, height: 1080 } });
  vm.runInContext(app.slice(app.indexOf('function sameOutput('), app.indexOf('function canRequestI420(')), context);
  assert.equal(context.sameOutput(profile), true);
  context.stream.info.height = 623;
  assert.equal(context.sameOutput(profile), false);
  context.source = context.stream.info = { width: 320, height: 180 };
  assert.equal(context.sameOutput(profile), true);
  context.source = { width: 1080, height: 1920 };
  context.stream.info = { width: 624, height: 1109 };
  assert.equal(context.sameOutput({ ...profile, width: 624, height: 1280 }), true);
});

test('Demo distinguishes host color, stream color, project timecode and preview limits', () => {
  let metrics;
  const context = vm.createContext({ metricData: { targetUpdateRate: 75, actualFPS: 65, width: 1920, height: 1080,
      format: 'i420', colorMatrix: 'bt709', sourceFrameRate: 60 },
    source: { width: 1920, height: 1080, hostFormat: 'YV12', colorMatrix: 'bt601', projectFrameRate: 120, dropFrame: false },
    canvas: { getBoundingClientRect: () => ({ width: 640, height: 360 }) }, stream: { readablePixels: false },
    devicePixelRatio: 1, nativeMetrics: null, drawRate: 60, t: key => key,
    $: () => ({ replaceChildren: (...nodes) => { metrics = nodes.map(n => [n.label, n.value, n.title]); } }),
    document: { createElement: () => ({ append(label, value) { this.label = label.textContent; this.value = value; } }), createTextNode: v => v }
  });
  const start = app.indexOf('function renderMetrics()');
  vm.runInContext(app.slice(start, app.indexOf('\ntranslate();', start)), context);
  context.renderMetrics();
  assert.equal(metrics[0][0], 'source · YV12 · BT.601');
  assert.equal(metrics[1][0], 'stream · I420 · BT.709');
  assert.deepEqual(metrics[3], ['projectFPS', '120.00 · NDF', 'nonDropTimecode']);
  assert.equal(metrics[4][1], '75.00 / 65.0 / 60.0');
  context.source.projectFrameRate = context.metricData.targetUpdateRate = 24000 / 1001;
  context.source.dropFrame = true;
  context.renderMetrics();
  assert.deepEqual(metrics[3], ['projectFPS', '23.976 · DF', 'dropTimecode']);
  assert.match(metrics[4][1], /^23\.976 /);
  context.source = { width: 1280, height: 720 };
  context.renderMetrics();
  assert.deepEqual(metrics[3], ['projectFPS', '60.00', undefined]);
  context.source.projectFrameRate = null;
  context.renderMetrics();
  assert.equal(metrics.length, 4, 'an unavailable project rate must not reuse a stale capture rate');
  Object.assign(context.metricData, { hostConfig: { video_delayms: -100 }, timelineId: 3,
    frameSelection: { timelineId: 2, cacheOffsetMs: -16.67 } });
  context.renderMetrics();
  assert.deepEqual(metrics[4], ['timing', '-100 / — ms', 'timingHint']);
  context.metricData.frameSelection.timelineId = 3;
  context.renderMetrics();
  assert.deepEqual(metrics[4], ['timing', '-100 / -16.7 ms', 'timingHint']);
  Object.assign(context.metricData.frameSelection, { fxMode: 1, playbackCacheSeconds: 0.5, alternateProject: true });
  context.renderMetrics();
  assert.match(metrics[0][0], /otherTab/);
  assert.equal(metrics[5][1], '1 / 0.5 s');
  context.metricData.timelineId++;
  context.renderMetrics();
  assert.doesNotMatch(metrics[0][0], /otherTab/);
  assert.equal(metrics.length, 5);
});

test('DXGI submission rate uses consecutive snapshots even when observations are unavailable', () => {
  const rate = videoPreview.nativeSubmissionRate;
  const a = { presentationCounter: 'dxgi-observed', submittedFrames: 140 };
  const b = { ...a, submittedFrames: 170, presentationAvailable: false };
  assert.equal(rate(b, a, 0.5), 60);
  assert.equal(rate(b, b, 1), 0);
  assert.equal(rate(a, b, 1), null);
  assert.equal(rate(b, null, 1), null);
  assert.equal(rate(b, { ...a, presentationCounter: 'metal' }, 1), null);
  assert.equal(rate({ ...b, submittedFrames: null }, a, 1), null);
  assert.equal(rate(b, a, 0), null);
});

test('Native presentation metrics preserve unavailable counters without inventing a draw rate', async () => {
  const unavailable = { presentationCounter: 'dxgi-observed', presentationAvailable: false, presentedFrames: null, presentationFPS: null };
  assert.equal(nativePresentationRate(unavailable, 60, 1), null);
  assert.equal(nativePresentationRate({ presentedFrames: null }, 60, 1), null);
  assert.equal(nativePresentationRate({ presentedFrames: 120, presentationFPS: null }, 60, 1), null);
  assert.equal(nativePresentationRate({ presentedFrames: 120 }, null, 1), null);
  assert.equal(nativePresentationRate({ presentedFrames: 120 }, 60, 1), 60);
  assert.equal(nativePresentationRate({ presentationCounter: 'dxgi-observed', presentationAvailable: true, presentationFPS: 59.94 }, null, 1), 59.94);
  const metrics = [];
  const context = vm.createContext({ metricData: { targetUpdateRate: 60, actualFPS: 60, width: 3840, height: 2160 },
    canvas: { getBoundingClientRect: () => ({ width: 1280, height: 720 }) }, stream: { readablePixels: false },
    source: { width: 3840, height: 2160 }, devicePixelRatio: 1, drawRate: null, nativeMetrics: null, t: key => key,
    $: () => ({ replaceChildren: (...nodes) => metrics.push(...nodes) }),
    document: { createElement: () => ({ append(...children) { this.children = children; } }), createTextNode: value => value }
  });
  vm.runInContext(app.slice(app.indexOf('function renderMetrics()'), app.indexOf('\ntranslate();', app.indexOf('function renderMetrics()'))) + '\nrenderMetrics();', context);
  assert.equal(metrics[3].children[0].textContent, 'nativeFps');
  assert.equal(metrics[3].children[1], '60.00 / 60.0 / —');
  assert.equal(metrics[3].title, undefined);
  vm.runInContext("stream.info={renderer:'native-d3d11'};drawRate=56.7;renderMetrics();", context);
  assert.equal(metrics[7].children[0].textContent, 'nativeObservedFps');
  assert.equal(metrics[7].children[1], '60.00 / 60.0 / 56.7');
  assert.equal(metrics[7].title, 'nativeObservedHint');
  vm.runInContext("stream.info={renderer:'native-metal'};nativeMetrics={presentationCounter:'dxgi-observed'};renderMetrics();", context);
  assert.equal(metrics[11].children[0].textContent, 'nativeObservedFps');
  Object.assign(context.nativeMetrics, { presentationRetries: 5, unobservedPresents: 2 });
  context.renderMetrics();
  assert.equal(metrics.at(-1).children[1], '5 / 2');
  Object.assign(context.nativeMetrics, { exposedSamplePoints: 0, pendingPresents: 12 });
  context.renderMetrics();
  assert.equal(metrics.at(-1).children[1], '0/9 · 12');
  assert.equal(metrics.at(-1).title, 'coverageHint');
  Object.assign(context.nativeMetrics, { maximumFrameLatency: 2, oldestPendingPresentMs: 44.56 });
  context.renderMetrics();
  assert.equal(metrics.at(-1).children[1], '2 / 44.6 ms');
  assert.equal(metrics.at(-1).title, 'queueHint');
  Object.assign(context.nativeMetrics, { refreshPeriodMs: null, singleRefreshSkips: 0 });
  context.renderMetrics();
  assert.equal(metrics.at(-2).children[1], '— / 0');
  Object.assign(context.nativeMetrics, { refreshPeriodMs: 16.6799, singleRefreshSkips: 2 });
  context.renderMetrics();
  assert.equal(metrics.at(-2).children[1], '16.68 ms · 59.95 Hz / 2');
  for (const ms of [0, -1, Infinity, undefined]) {
    context.nativeMetrics.refreshPeriodMs = ms;
    context.renderMetrics();
    assert.equal(metrics.at(-2).children[1], '— / 2');
  }
  context.nativeMetrics.refreshPeriodMs = 1000 / 119.998;
  context.renderMetrics();
  assert.equal(metrics.at(-2).children[1], '8.33 ms · 120.00 Hz / 2');
  assert.equal(metrics.at(-2).title, 'flipTimingHint');
  Object.assign(context.nativeMetrics, { submittedFrames: 90, submittedFPS: null });
  context.renderMetrics();
  const rate = () => metrics.filter(m => m.children[0].textContent === 'dxgiRates').at(-1);
  assert.equal(rate().children[1], '60.00 / 60.0 / — / 56.7');
  assert.equal(rate().title, 'dxgiRatesHint');
  Object.assign(context.nativeMetrics, { submittedFPS: 59.95 });
  context.renderMetrics();
  assert.equal(rate().children[1], '60.00 / 60.0 / 60.0 / 56.7');
  assert.equal(metrics.at(-1).title, 'queueHint');
  const drops = () => metrics.filter(m => m.children[0].textContent === 'dxgiDrops');
  assert.equal(drops().length, 0);
  Object.assign(context.nativeMetrics, { sourceDroppedFrames: 0, droppedFrames: 2 });
  context.renderMetrics();
  assert.equal(drops().at(-1).children[1], '0 / 2');
  assert.equal(drops().at(-1).title, 'dxgiDropsHint');
  Object.assign(context.nativeMetrics, { sourceDroppedFrames: 3, droppedFrames: 5, unobservedPresents: 43 });
  context.renderMetrics();
  assert.equal(drops().at(-1).children[1], '3 / 5');
  context.nativeMetrics.droppedFrames = 2;
  context.renderMetrics();
  assert.equal(drops().length, 2, 'ignore an inconsistent or incomplete snapshot');
});

test('Native video layout keeps CSS coordinates and clips scrolling against the viewport', () => {
  const canvas = { getBoundingClientRect: () => ({ left: -300, top: -100, width: 1920, height: 1080 }) };
  const stage = { getBoundingClientRect: () => ({ left: 16, top: 60 }), clientLeft: 1, clientTop: 1, clientWidth: 768, clientHeight: 432 };
  assert.deepEqual(surfaceLayout(canvas, stage, true, { width: 800, height: 480 }), {
    rect: { x: -300, y: -100, width: 1920, height: 1080 }, clip: { x: 17, y: 61, width: 768, height: 419 }, preserveAspect: true
  });
  stage.getBoundingClientRect = () => ({ left: 900, top: 700 });
  assert.deepEqual(surfaceLayout(canvas, stage, false, { width: 800, height: 480 }).clip,
    { x: 800, y: 480, width: 0, height: 0 });
});

test('Native layout coalesces resize and scroll while preserving the newest pending update', async () => {
  const scheduled = new Map(); let serial = 0, x = 10, resolveFirst;
  globalThis.innerWidth = 800; globalThis.innerHeight = 600;
  globalThis.requestAnimationFrame = callback => { scheduled.set(++serial, callback); return serial; };
  globalThis.cancelAnimationFrame = id => scheduled.delete(id);
  const pump = () => { for (const [id, callback] of [...scheduled]) { scheduled.delete(id); callback(); } };
  const calls = [], errors = [];
  const surface = { closed: false, setLayout: value => {
    calls.push(value); return calls.length === 1 ? new Promise(resolve => { resolveFirst = resolve; }) : Promise.resolve(true);
  } };
  const canvas = { getBoundingClientRect: () => ({ left: x, top: 20, width: 640, height: 360 }) };
  const stage = { getBoundingClientRect: () => ({ left: 0, top: 0 }), clientLeft: 0, clientTop: 0, clientWidth: 800, clientHeight: 600 };
  const layout = createSurfaceLayout(surface, canvas, stage, error => errors.push(error));
  layout.update(true); x = 11; layout.update(true); pump();
  assert.equal(calls.length, 1); assert.equal(calls[0].rect.x, 11);
  x = 12; layout.update(true); x = 13; layout.update(false); pump();
  assert.equal(calls.length, 1);
  resolveFirst(true); await new Promise(setImmediate);
  assert.equal(calls.length, 2); assert.equal(calls[1].rect.x, 13); assert.equal(calls[1].preserveAspect, false);
  layout.update(false); pump(); await new Promise(setImmediate); assert.equal(calls.length, 2);
  x = 14; layout.update(true); layout.dispose(); pump();
  assert.equal(calls.length, 2); assert.deepEqual(errors, []);
});

test('Demo native initialization failures restore the requested canvas profile and menu controls', async () => {
  for (const platform of ['macos', 'windows']) for (const code of ['VIDEO_FORMAT_UNSUPPORTED', 'VIDEO_RENDERER_UNAVAILABLE']) for (const mode of ['fit', 'source', 'custom']) {
    const classes = () => { const values = new Set(); return { add: value => values.add(value), remove: value => values.delete(value), contains: value => values.has(value), toggle: (value, on) => on ? values.add(value) : values.delete(value) }; };
    const element = () => ({ value: '', checked: false, disabled: false, hidden: false, style: {}, classList: classes(),
      clientLeft: 0, clientTop: 0, clientWidth: 640, clientHeight: 360, setAttribute() {},
      getBoundingClientRect: () => ({ left: 0, top: 60, width: 640, height: 360 }), replaceChildren() {} });
    const nodes = new Map(), get = id => { if (!nodes.has(id)) nodes.set(id, element()); return nodes.get(id); };
    let canvas = Object.assign(element(), { width: 1, height: 1 });
    canvas.cloneNode = () => ({ ...canvas, style: {} }); canvas.replaceWith = replacement => { canvas = replacement; };
    get('resolution').value = mode; get('aspect').checked = true; get('width').value = '1920'; get('height').value = '1080';
    const documentEvents = {}, timers = new Map(), nativeOptions = [], byteOptions = [], resizes = [], errorMessages = [];
    let timer = 0, cleanup;
    const root = { dataset: {}, classList: classes() };
    const document = { documentElement: root, hidden: false, getElementById: get, querySelector: () => canvas,
      querySelectorAll: () => [], addEventListener: (name, callback) => { documentEvents[name] = callback; } };
    const renderer = { kind: 'test-canvas', dropped: 0, clear() {}, dispose() {}, present() {}, push() {}, resize: (w, h) => resizes.push([w, h]) };
    const source = { available: true, width: 3840, height: 2160, nativeFormat: 'i420', colorMatrix: 'bt709', colorRange: 'limited', colorConversion: platform === 'macos' ? 'reaper-neon' : 'reaper-sse' };
    const reaper = { lifecycle: { ready: Promise.resolve(), on: async (_, callback) => { cleanup = callback; } },
      window: { setIconVisible: async () => {} }, video: {
        getCapabilities: async () => ({ available: true, platform, resolutionModes: ['source', 'fit', 'custom'], formats: ['rgba8', 'i420'], nativePresentation: { available: true, backend: platform === 'macos' ? 'metal' : 'd3d11' } }),
        getSourceInfo: async () => source,
        openSurface: async options => { nativeOptions.push({ ...options }); throw Object.assign(new Error('Native initialization failed'), { code }); },
        openStream: async options => { byteOptions.push({ ...options }); return {
          info: { width: options.width || 3840, height: options.height || 2160 }, closed: false,
          close() { this.closed = true; return Promise.resolve(); }, on() {}, latest: () => null
        }; }
      } };
    const context = vm.createContext({ document, window: { addEventListener() {} }, reaper,
      localStorage: { getItem: () => null, setItem() {} }, devicePixelRatio: 2, innerWidth: 800, innerHeight: 600,
      performance, console: { error: value => errorMessages.push(value) },
      setTimeout: callback => { timers.set(++timer, callback); return timer; }, clearTimeout: id => timers.delete(id),
      setInterval: () => 1, clearInterval() {}, ResizeObserver: class { observe() {} disconnect() {} },
      createVideoRenderer: async () => renderer, createSurfaceLayout: () => { throw new Error('Failed native surface must not bind a layout'); }
    });
    vm.runInContext(app, context); await new Promise(setImmediate);
    assert.equal(nativeOptions.length, code === 'VIDEO_FORMAT_UNSUPPORTED' && mode !== 'custom' ? 2 : 1, `${code} ${mode}: native attempt`);
    for (const [id, callback] of [...timers]) { timers.delete(id); callback(); }
    await new Promise(setImmediate);
    assert.equal(byteOptions.length, 1, `${code} ${mode}: canvas fallback`);
    assert.equal(byteOptions[0].resolution, mode);
    if (mode === 'fit') {
      assert.equal(nativeOptions[0].resolution, 'source'); assert.equal(nativeOptions[0].width, undefined);
      assert.equal(byteOptions[0].format, undefined); assert.deepEqual([byteOptions[0].width, byteOptions[0].height], [1280, 720]);
    } else if (mode === 'custom') assert.deepEqual([byteOptions[0].width, byteOptions[0].height], [1920, 1080]);
    else assert.equal(byteOptions[0].format, 'i420', 'a native failure does not disable a compatible web renderer');
    assert.equal(root.classList.contains('native-video'), false);
    assert.equal(get('resolution').value, mode); assert.equal(get('resolution').disabled, false);
    assert.equal(resizes.length, 1); assert.deepEqual(errorMessages, []);
    documentEvents.scroll(); assert.equal(byteOptions.length, 1);
    await cleanup();
  }
});

test('Native windows share one source profile while aspect and viewport changes remain display-only', async () => {
  const optionsAndMatch = app.slice(app.indexOf('function options()'), app.indexOf('async function detach('));
  const reconcile = app.slice(app.indexOf('async function reconcile()'), app.indexOf('function schedule()'));
  const sharedProfile = { source: 'project', resolution: 'source', preserveAspect: true, updateRate: 'auto', format: 'i420' };
  const windows = [true, false].map((aspect, index) => {
    const controls = { original: { checked: false }, resolution: { value: 'fit' }, aspect: { checked: aspect } };
    const layouts = [];
    const state = { $: name => controls[name], preferNative: () => true, devicePixelRatio: 2,
      stage: { clientWidth: index ? 640 : 1280, clientHeight: index ? 360 : 720 },
      stream: { closed: false, info: { width: 3840, height: 2160, dynamicResolution: true } }, source: { width: 3840, height: 2160 },
      profileKey: JSON.stringify(sharedProfile), wanted: true, closing: false, busy: false, dirty: false, document: { hidden: false },
      layout: () => layouts.push(controls.aspect.checked),
      detach: () => { throw new Error('Display-only changes must not reopen the source'); },
      report: error => { throw error; }
    };
    const context = vm.createContext(state); vm.runInContext(optionsAndMatch + reconcile, context);
    return { controls, layouts, context, state };
  });
  for (const window of windows) {
    assert.equal(vm.runInContext('options().preserveAspect', window.context), true);
    await vm.runInContext('reconcile()', window.context);
    window.controls.aspect.checked = !window.controls.aspect.checked;
    window.state.stage.clientWidth += 100;
    await vm.runInContext('reconcile()', window.context);
    assert.deepEqual(window.layouts, [!window.controls.aspect.checked, window.controls.aspect.checked]);
    assert.equal(vm.runInContext('options().preserveAspect', window.context), true);
    window.controls.resolution.value = 'source'; await vm.runInContext('reconcile()', window.context);
    assert.equal(window.layouts.length, 3);
    window.state.source = { width: 1280, height: 720 };
    await vm.runInContext('reconcile()', window.context);
    assert.equal(window.layouts.length, 4, 'A source size change keeps the dynamic connection');
  }
});

test('Demo falls back after asynchronous renderer failure but keeps native presentation after normal close', async () => {
  const functions = app.slice(app.indexOf('function options()'), app.indexOf('async function detach(')) +
    app.slice(app.indexOf('async function reconcile()'), app.indexOf('function schedule()'));
  for (const errorCode of ['VIDEO_RENDERER_UNAVAILABLE', 'VIDEO_PROJECT_CHANGED', null]) {
    const nativeOptions = [], byteOptions = [], events = new Map(), reports = [];
    const controls = { original: { checked: false }, resolution: { value: 'fit' }, aspect: { checked: true } };
    const state = { $: key => controls[key], stage: { clientWidth: 640, clientHeight: 360 }, devicePixelRatio: 2,
      nativeUnavailable: false, nativeLayout: null, nativeMetrics: null, renderer: null, rendererFormat: 'rgba8', i420Unavailable: false,
      stream: null, profileKey: '', source: { width: 3840, height: 2160 }, wanted: true, closing: false, busy: false, dirty: false,
      capabilities: { formats: ['rgba8', 'i420'] }, document: { hidden: false, documentElement: { classList: { add() {}, remove() {} } } },
      canvas: {}, performance, layout() {}, clear() {}, resetMetrics() {}, discardRetainedFrame() {}, status() {}, report: error => reports.push(error.code),
      createSurfaceLayout: () => ({ update() {}, dispose() {} }),
      reaper: { video: {
        getSourceInfo: async () => ({ available: true, width: 3840, height: 2160, nativeFormat: 'i420', colorMatrix: 'bt709', colorRange: 'limited', colorConversion: 'reaper-sse' }),
        openSurface: async options => { nativeOptions.push({ ...options }); return { closed: false, readablePixels: false,
          info: { width: 3840, height: 2160 }, on: (event, callback) => events.set(event, callback), close: async () => {} }; }
      } }
    };
    const context = vm.createContext(Object.assign(state, { byteOptions }));
    vm.runInContext(`const preferNative=()=>!nativeUnavailable;
      async function detach(){nativeLayout?.dispose();nativeLayout=null;const old=stream;stream=null;profileKey='';await old?.close();}
      async function selectRenderer(format){rendererFormat=format;renderer={resize(){},clear(){},present(){},push(){},openStream:async options=>{byteOptions.push({...options});return {closed:false,info:{width:options.width,height:options.height},on(){},close:async()=>{}};}};}
      ` + functions, context);
    await vm.runInContext('reconcile()', context);
    assert.equal(nativeOptions.length, 1); assert.equal(byteOptions.length, 0);
    if (errorCode) events.get('error')({ code: errorCode, message: 'Native presentation ended' });
    events.get('close')();
    await vm.runInContext('reconcile()', context);
    if (errorCode === 'VIDEO_RENDERER_UNAVAILABLE') {
      assert.equal(nativeOptions.length, 1); assert.equal(byteOptions.length, 1);
      assert.deepEqual([byteOptions[0].resolution, byteOptions[0].width, byteOptions[0].height], ['fit', 1280, 720]);
    } else { assert.equal(nativeOptions.length, 2); assert.equal(byteOptions.length, 0); }
    assert.deepEqual(reports, errorCode ? [errorCode] : []);
  }
});

test('Canvas fit reconnect keeps the displayed canvas until the replacement draws', async () => {
  const functions = app.slice(app.indexOf('function discardRetainedFrame()'), app.indexOf('function layout()')) +
    app.slice(app.indexOf('async function detach('), app.indexOf('async function reconcile()'));
  const ready = new Set(['ready']), classes = new Set();
  const previous = {
    classList: classes, cloneNode: () => ({}), before() {}, remove() { this.removed = true; }
  };
  const oldRenderer = { clear() { assert.fail('The retained canvas must keep its pixels'); }, dispose() { this.disposed = true; } };
  let onDraw, closed = false;
  const context = vm.createContext({
    retainedFrame: undefined, canvas: previous, renderer: oldRenderer, rendererFormat: 'rgba8', painted: 0,
    nativeLayout: null, nativeMetrics: null, profileKey: '', stage: { classList: { contains: key => ready.has(key),
      add: key => ready.add(key), remove: key => ready.delete(key) } },
    stream: { close: async () => { closed = true; } },
    document: { documentElement: { classList: { remove() {} } } },
    capabilities: { platform: 'linux' },
    $: id => id === 'presentation' ? { value: 'low-latency' } : undefined,
    createVideoRenderer: async (_, options) => {
      assert.equal(options.presentation, 'low-latency');
      onDraw = options.onDraw; return {};
    }
  });
  vm.runInContext(functions, context);
  await vm.runInContext("detach(true).then(() => selectRenderer('rgba8'))", context);
  assert.ok(closed && classes.has('retained-frame'));
  assert.ok(!previous.removed && !oldRenderer.disposed && !ready.has('ready'));
  onDraw();
  assert.ok(previous.removed && oldRenderer.disposed && ready.has('ready'));
});


test('Demo retries unsupported native I420 as native RGBA before considering a web fallback', async () => {
  const begin = app.indexOf('    const connect = async () => {');
  const end = app.indexOf('\n    let next;', begin);
  assert.ok(begin >= 0 && end > begin);
  const calls = [], surface = { readablePixels: false };
  const context = vm.createContext({
    native: true, nextOptions: { resolution: 'source', format: 'i420' }, i420Unavailable: false,
    performance, closing: false, wanted: true, document: { hidden: false },
    reaper: { video: { openSurface: async options => {
      calls.push({ ...options });
      if (options.format === 'i420') throw Object.assign(new Error('Unverified frame layout'), { code: 'VIDEO_FORMAT_UNSUPPORTED' });
      return surface;
    }, openStream: () => { throw new Error('Unexpected web fallback'); } } }
  });
  vm.runInContext(app.slice(begin, end) + '\nglobalThis.connect = connect;', context);
  assert.equal(await context.connect(), surface);
  assert.deepEqual(calls, [{ resolution: 'source', format: 'i420' }, { resolution: 'source', format: 'rgba8' }]);
  assert.equal(context.i420Unavailable, false);
  calls.length = 0;
  assert.equal(await context.connect(), surface);
  assert.deepEqual(calls, [{ resolution: 'source', format: 'rgba8' }]);
  context.reaper.video.openSurface = async () => { throw Object.assign(new Error('Unavailable'), { code: 'VIDEO_RENDERER_UNAVAILABLE' }); };
  await assert.rejects(context.connect(), { code: 'VIDEO_RENDERER_UNAVAILABLE' });
  context.reaper.video.openSurface = async () => { throw Object.assign(new Error('Unsupported RGBA'), { code: 'VIDEO_FORMAT_UNSUPPORTED' }); };
  await assert.rejects(context.connect(), { code: 'VIDEO_FORMAT_UNSUPPORTED' });
});
