/** ReaWebAPI Runtime contract 2. */
type ReaWebDispose = () => Promise<void>;
interface ReaWebVideoOptions {
  /** updateRate follows the project by default, or accepts a fixed finite rate from 1 to 75 FPS. */
  source?: 'project'; width?: number; height?: number; updateRate?: number | 'auto';
  resolution?: 'custom' | 'fit' | 'source'; preserveAspect?: boolean;
  /** I420 is opt-in, source-resolution only, on verified Windows x64, macOS ARM64 and Linux x86_64 converters. */
  format?: 'rgba8' | 'i420';
}
interface ReaWebVideoSourceInfo {
  available: boolean; width: number; height: number; originalSupported: boolean; error: string | null;
  /** The selected host frame before conversion. This is independent of the stream pixel format. */
  hostFormat: 'RGBA' | 'YV12' | 'YUY2' | null;
  directDrawHD: 'active' | 'configured' | null;
  /** TimeMap_curFrameRate values, before the preview rate limit. */
  projectFrameRate: number | null; dropFrame: boolean | null;
  nativeFormat: 'i420' | null; colorMatrix: 'bt601' | 'bt709' | 'bt2020' | null; colorRange: 'limited' | null;
  colorConversion: 'reaper-neon' | 'reaper-sse' | 'reaper-directdraw' | null;
}
interface ReaWebVideoCapabilities {
  available: boolean; backend: 'reaper-internal'; source: 'project';
  backendAvailable: boolean; companionInstalled: false; platform: 'windows' | 'macos' | 'linux';
  requiresVideoWindow: false; requiresCompanion: false; companion: null; hiddenVideoWindow: true;
  maxWidth: number; maxHeight: number; maxUpdateRate: number; maxFrameBytes: number; maxPixels: number;
  resolutionModes: ('custom' | 'fit' | 'source')[];
  defaultWidth: number; defaultHeight: number; defaultUpdateRate: 'auto'; autoUpdateRate: true;
  profiles: 1; profilePolicy: 'first-consumer'; format: 'rgba8'; error: string | null;
  formats: ('rgba8' | 'i420')[];
  nativePresentation: { available: boolean; backend: 'metal' | 'd3d11' | null };
}
interface ReaWebVideoState {
  updateRate: number | 'auto'; targetUpdateRate: number;
  resolution: 'custom' | 'fit' | 'source'; preserveAspect: boolean;
  format: 'rgba8' | 'i420'; colorMatrix: 'bt709' | null; colorRange: 'limited' | null;
  colorConversion: 'reaper-neon' | 'reaper-sse' | 'reaper-directdraw' | null;
  source: 'project'; backend: 'reaper-internal'; status: 'closed' | 'idle' | 'waiting' | 'ready';
  epoch: number; width: number; height: number; sourceWidth: number; sourceHeight: number;
  position: number | null; sourceFrameRate: number; frameAgeMs: number | null;
  videoWindowOpen: boolean; subscribers: number; stream: string; error: string | null;
}
interface ReaWebVideoDiagnostics extends ReaWebVideoState {
  timelineId: number | null; pendingReads: number; unchangedReads: number; pendingMs: number; fallbackFrames: number;
  hostConfig: {
    projvidw: number | null; projvidh: number | null; projvidflags: number | null;
    projfrbase: number | null; projfrdrop: number | null; video_colorspace: number | null;
    video_delayms: number | null; video_defimglen: number | null; video_decprio: string | null;
  };
  frameSelection: {
    timelineId: number; queryState: number; miscFlags: number; match: 'exact' | 'nearest' | 'displayed' | 'history' | 'monitor';
    alternateProject?: boolean; fxMode?: number; playbackCacheSeconds?: number;
    requestedIndex: number; selectedIndex: number; cacheOffsetMs: number;
    playRate: number; writePosition: number | null; outputLatencyMs: number | null; videoDelayMs: number | null;
  } | null;
  producedFrames: number; capturedFrames: number; clearedFrames: number; droppedFrames: number; captureFailures: number;
  actualFPS: number; captureMs: number; transportLatencyMs: number | null; transportDiagnostics: string;
}
interface ReaWebStreamInfo {
  name: string; kind: 'frame' | 'audio' | 'spectrum' | 'meter' | 'waveform' | 'binary' | 'midi';
  format: 'rgba8' | 'bgra8' | 'float32' | 'bytes' | 'i420'; capacity: number; maxBytes: number;
  colorMatrix?: 'bt709'; colorRange?: 'limited';
  colorConversion?: 'reaper-neon' | 'reaper-sse';
  /** Initial dimensions. Dynamic video packets carry the dimensions of their own pixels. */
  width: number; height: number; stride: number; channels: number; sampleRate: number;
  blockFrames: number; fftSize: number; binHz: number; updateRate: number; source: string;
  policy: 'latest' | 'drop-new';
  layoutVersion?: 2 | 3;
  /** Source/fit video can change dimensions within this connection. maxBytes is the frame capacity. */
  dynamicResolution?: boolean;
  jsfx?: Readonly<{ sessionId: string; id: string; source: string; [key: string]: unknown }>;
}
interface ReaWebStreamPacket {
  sequence: bigint; frameId: bigint; timestamp: number; producerDropped: bigint;
  data: Uint8Array | Float32Array; bytes: Uint8Array;
  /** Frame dimensions and row stride, supplied for video packets. */
  width?: number; height?: number; stride?: number;
  /** Project video invalidation clears frames queued before this packet. */
  discontinuity?: boolean;
  /** A changed project video timeline ID supersedes queued frames without clearing the display. */
  timelineId?: number;
  timing?: Readonly<{ clockEpoch: bigint; firstSample: bigint; sourceDropped: bigint;
    position: number; playState: number; discontinuity: boolean }>;
}
interface ReaWebStream {
  readonly info: Readonly<ReaWebStreamInfo>;
  readonly closed: boolean;
  readonly error: (Error & { code: string }) | null;
  readonly dropped: number;
  /** Reads the consumer's cached data without a native call. */
  latest(): ReaWebStreamPacket | null;
  /** Audio/MIDI dequeue one block. Other types return latest(). Empty queues return null. */
  read(): ReaWebStreamPacket | null;
  on(event: 'data', callback: (packet: ReaWebStreamPacket) => void): () => void;
  on(event: 'close' | 'error', callback: (error: Error & { code: string }) => void): () => void;
  /** Detaches this consumer. The native producer and other consumers remain active. */
  close(): Promise<void>;
}
/** WebView2 video connection. Pixel ownership stays in the dedicated rendering worker. */
interface ReaWebWorkerVideoStream {
  readonly info: Readonly<ReaWebStreamInfo>;
  readonly closed: boolean;
  readonly error: (Error & { code: string }) | null;
  on(event: 'data', callback: (frame: Readonly<Omit<ReaWebStreamPacket, 'bytes' | 'data' | 'timing'>>) => void): () => void;
  on(event: 'close' | 'error', callback: (error: Error & { code: string }) => void): () => void;
  /** Return worker-owned native memory before terminating or reusing the worker. */
  close(): Promise<void>;
}
interface ReaWebVideoSurfaceLayout {
  /** CSS viewport coordinates. Zero width or height hides presentation. */
  rect: { x: number; y: number; width: number; height: number };
  clip: { x: number; y: number; width: number; height: number };
  /** Defaults to true. */
  preserveAspect?: boolean;
}
interface ReaWebVideoSurfaceDiagnostics {
  closed: boolean;
  /** A detached surface returns only closed: true. */
  renderer?: 'native-metal' | 'native-d3d11'; hasFrame?: boolean;
  submittedFrames?: number; presentedFrames?: number | null; droppedFrames?: number;
  /** Shared source counters, repeated for surfaces using the same video profile. */
  sourceUploadedFrames?: number; sourceConvertedFrames?: number; sourceDroppedFrames?: number;
  sourceWidth?: number; sourceHeight?: number; sequence?: number;
  /** Windows viewport hit samples, from 0 to 9. Overlays can intercept input without hiding video. */
  exposedSamplePoints?: number | null;
  initializing?: boolean; maximumFrameLatency?: number; pendingPresents?: number; oldestPendingPresentMs?: number;
  /** Windows DXGI refresh interval and unobserved IDs between consecutive refreshes. */
  refreshPeriodMs?: number | null; singleRefreshSkips?: number;
  presentationRetries?: number; unobservedPresents?: number; statisticsFailures?: number; maxObservationGapMs?: number;
  presentationFPS?: number | null; presentationCounter?: 'dxgi-observed'; presentationAvailable?: boolean;
  maxDrawableAcquireMs?: number; errorCode?: string; error?: string;
}
/** Native video presentation beneath page content. Pixels are not exposed to JavaScript or Canvas. */
interface ReaWebVideoSurface {
  readonly info: Readonly<Omit<ReaWebStreamInfo, 'colorConversion'> & {
    renderer: 'native-metal' | 'native-d3d11'; colorConversion?: 'reaper-neon' | 'reaper-sse' | 'reaper-directdraw';
  }>;
  readonly readablePixels: false;
  readonly closed: boolean;
  readonly error: (Error & { code: string }) | null;
  setLayout(layout: ReaWebVideoSurfaceLayout): Promise<boolean>;
  getDiagnostics(): Promise<ReaWebVideoSurfaceDiagnostics>;
  on(event: 'close' | 'error', callback: (error: Error & { code: string }) => void): () => void;
  close(): Promise<void>;
}
interface ReaWebFileChange {
  id: number; type: 'ready' | 'created' | 'changed' | 'renamed' | 'deleted' | 'overflow' | 'error';
  path?: string; oldPath?: string; directory?: boolean; code?: string; message?: string;
}
interface ReaWebDevices {
  audio: Record<'MODE' | 'IDENT_IN' | 'IDENT_OUT' | 'BSIZE' | 'SRATE' | 'BPS', string | null> & {
    inputs: { id: number; name: string }[]; outputs: { id: number; name: string }[];
  };
  midiInputs: { id: number; name: string; present: boolean }[];
  midiOutputs: { id: number; name: string; present: boolean }[];
}
interface ReaWebDisplay {
  id: string; bounds: { x: number; y: number; width: number; height: number };
  workArea: ReaWebDisplay['bounds']; scaleFactor: number; dpi: number; primary: boolean; units: 'native';
}
type ReaWebHostMessage = string | number | boolean | null | ReaWebHostMessage[] | { [key: string]: ReaWebHostMessage };
interface ReaWebHostService {
  invoke<T = ReaWebHostMessage>(method: string, payload?: ReaWebHostMessage): Promise<T>;
  /** Fire-and-forget. Dispatch failures are reported to the Runtime error log. */
  send(method: string, payload?: ReaWebHostMessage): void;
  /** No replay. The reserved unloaded event carries EXTENSION_UNLOADED. */
  on<T = ReaWebHostMessage>(event: string, callback: (data: T) => void): Promise<ReaWebDispose>;
  off<T = ReaWebHostMessage>(event: string, callback: (data: T) => void): Promise<void>;
}
interface ReaWebNativeState { projectEpoch: number; revision: number; available: boolean; }
interface ReaWebNativeInvalidation extends ReaWebNativeState { count: number; invalidated: true; }
interface ReaWebRegion { id: number; start: number; end: number; name: string; color: number; }
type ReaWebPlatform = 'windows' | 'macos' | 'linux';
/** Architecture of the running extension process (including under emulation). */
type ReaWebArchitecture = 'x64' | 'arm64' | 'x86' | 'arm' | 'unknown';
interface ReaWebDropPayload {
  /** Absolute native paths; incoming directories are allowed. No file contents are read. */
  files: string[];
  text: string;
  /** Drop position in viewport CSS pixels. */
  x: number; y: number;
}
interface ReaWebBounds { x: number; y: number; width: number; height: number; mode: 'floating' | 'docked'; units: 'native'; }
interface ReaWebTheme {
  available: boolean;
  colors: { background: string; text: string; highlight: string; panel: string; border: string };
  cssVariables: Record<'--reaper-background' | '--reaper-text' | '--reaper-highlight' | '--reaper-panel' | '--reaper-border', string>;
}
interface ReaWebDialogOptions {
  title?: string;
  initialPath?: string;
  filters?: { name: string; extensions: string[] }[];
}
interface ReaWebAudioFileInfo {
  path: string; sampleRate: number; channels: number;
  /** Null when the decoder does not expose a meaningful source bit depth. */
  bitDepth: number | null;
  /** Complete source length, in seconds. */
  duration: number;
  format: string;
}
interface ReaWebAudioReadOptions {
  /** Seconds from the beginning of the file. */
  start?: number;
  /** Zero-based output frame index. Omit start when using startFrame. */
  startFrame?: number;
  /** Frames per channel. For readChunks, the total across all blocks. */
  frames?: number;
  /** Output sample rate in Hz. Defaults to the source sample rate. */
  sampleRate?: number;
  /** Output channels, 1..32. Defaults to the source channel count. */
  channels?: number;
  /** Cancels this read without closing the source. */
  signal?: AbortSignal;
}
interface ReaWebAudioBlock {
  /** First output frame in this block. */
  startFrame: number;
  /** Actual frames per channel. May be shorter at the end of the file. */
  frames: number;
  sampleRate: number;
  channels: number;
  /** True when no more frames are available. */
  eof: boolean;
  /** Interleaved Float32 samples. The caller owns the returned array. */
  samples: Float32Array;
}
interface ReaWebAudioSource extends ReaWebAudioFileInfo {
  readonly closed: boolean;
  readSamples(options?: ReaWebAudioReadOptions): Promise<ReaWebAudioBlock>;
  readChunks(options?: ReaWebAudioReadOptions & { chunkFrames?: number }): AsyncIterableIterator<ReaWebAudioBlock>;
  close(): Promise<void>;
}
interface ReaWebWaveformOptions {
  /** 1..8192 peak frames per channel; default 1024. */
  points?: number;
  /** Seconds from the beginning of the file. */
  start?: number;
  /** Seconds to cover; defaults to the remainder of the file. */
  duration?: number;
}
interface ReaWebWaveform extends ReaWebAudioFileInfo {
  start: number; rangeDuration: number; points: number; requestedPoints: number; peaksPerSecond: number;
  /** Per-channel linear-amplitude minimum and maximum envelopes. */
  data: { min: number[]; max: number[] }[];
}
interface ReaWebTrackMeter {
  channels: number; peak: number[];
  /** dBFS; null represents silence. These are instantaneous host peak readings, not RMS/LUFS. */
  peakDb: (number | null)[];
  unit: 'linear-amplitude';
}
interface ReaWebLogEntry {
  time: number; windowId: number; appId: string; documentGeneration: number;
  level: 'debug' | 'info' | 'warn' | 'error'; source: 'javascript' | 'native' | 'runtime'; message: string;
  code?: string; method?: string; requestId?: number | null;
}
interface ReaWebCleanupEvent { reason: 'close' | 'reload' | 'unload'; timeoutMs: number; }
type ReaWebRuntimeNamespace = 'window' | 'theme' | 'dialog' | 'events' | 'lifecycle' | 'debug' | 'fs' | 'audio'
  | 'clipboard' | 'dragDrop' | 'app' | 'system' | 'transaction' | 'host' | 'stream' | 'realtime' | 'video' | 'native';
interface ReaWebRuntimeCapabilities {
  contract: 2; namespaces: ReaWebRuntimeNamespace[]; cleanupTimeoutMs: number;
  /** JSFX-specific service protocol, when the optional module is registered. */
  jsfx?: { protocolVersion: 1; readonly diagnosticPerformance?: boolean };
  fs?: { mediaURLs: boolean; maxOpenMedia: number; maxMediaBytes: number;
    streamingWrite?: { maxChunkBytes: number; maxFileBytes: number; maxWriters: number;
      maxWritersPerDocument: number; idleTimeoutMs: number } };
  window?: { hiddenStart: boolean; frameless: boolean; resizable: boolean; dragRegions?: boolean; windowSystem?: 'win32' | 'appkit' | 'x11';
    overlay: ReaWebOverlayCapabilities;
    shortcutRouting?: { supported: boolean; section: 'main'; editable: 'page' };
    setFrameless?: boolean;
    cornerRadius?: { supported: boolean; framed: boolean; frameless: boolean; max: number };
    /** The creation option is accepted. Check transparency.supported for desktop Alpha. */
    transparent: boolean;
    transparency: { supported: boolean; framed: boolean; frameless: boolean; floatingOnly: boolean; backend: string; reason: string } };
  /** Reserved Runtime namespace identifiers. */
  reservedNamespaces: ReaWebRuntimeNamespace[];
  host: { maxMessageBytes: number; maxPendingMessages: number; maxQueuedBytes: number;
    serviceABI: 1; serviceTimeoutMs: 30000; builtinServices: string[] };
  dragDrop: { maxFiles: number; maxTextBytes: number; effect: 'copy' };
  audio: { maxChannels: number; maxWaveformPoints: number; maxPendingJobs: number; fileSources?: boolean; maxOpenSources?: number; maxSourceSamples?: number };
  stream: { abi: 1; transport: 'websocket-binary'; maxStreams: number; maxConsumers: number; maxBytes: number; kinds: ReaWebStreamInfo['kind'][] };
}
interface ReaWebFileWriteStatus {
  state: 'open' | 'committed' | 'aborted' | 'failed'; path: string; bytes: number; cleanupPending: boolean;
}
interface ReaWebFileWriter {
  readonly maxChunkBytes: number;
  /** Sequential writes only. Await each write before submitting another. */
  write(bytes: Uint8Array, options?: { offset?: number }): Promise<{ bytes: number; totalBytes: number }>;
  commit(): Promise<{ path: string; bytes: number }>;
  abort(): Promise<ReaWebFileWriteStatus>;
  status(): Promise<ReaWebFileWriteStatus>;
}
interface ReaWebCapabilities { runtime: ReaWebRuntimeCapabilities; }
type ReaWebWindowLayer = 'normal' | 'overlay';
type ReaWebMouseMode = 'normal' | 'passthrough' | 'regions';
interface ReaWebMouseRegion { x: number; y: number; width: number; height: number; }
interface ReaWebOverlaySupport { supported: boolean; reason: string; }
interface ReaWebOverlayCapabilities {
  layer: ReaWebOverlaySupport;
  passthrough: ReaWebOverlaySupport;
  regions: ReaWebOverlaySupport;
  combined: ReaWebOverlaySupport;
  floatingOnly: boolean;
  backend: string;
}
interface ReaWebAppInfo {
  id: string;
  name: string;
  version: string | null;
  author: string | null;
  description: string | null;
  type: 'ordinary' | 'jsfx' | 'dev';
  entry: string | null;
  rootPath: string;
  dataPath: string;
}
interface ReaWebWindowOpenOptions {
  crossOriginIsolation?: 'off' | 'required';
  dawKeyboard?: boolean;
  videoHighRefreshRate?: boolean;
  hidden?: boolean; frameless?: boolean; resizable?: boolean; transparent?: boolean;
  layer?: ReaWebWindowLayer; mouseMode?: ReaWebMouseMode; mouseRegions?: ReaWebMouseRegion[];
}
interface ReaWebDevToolsState {
  mode: 'embedded' | 'floating';
  /** Embedded panel share of available width: 0.2–0.8, default 0.4. */
  widthRatio: number;
  embeddedSupported: boolean;
  /** Visibility of the inspector managed by this backend. */
  visible?: boolean;
  pending?: boolean;
  /** Whether this backend can open/hide the native inspector programmatically. */
  nativeToggleSupported?: boolean;
  fallbackReason?: string;
  lastError?: string;
}
interface ReaWebDiagnostics {
  /** Native requests made while performance diagnostics were enabled. Only terminal replies count as responses. */
  nativeBridge?: { requests: number; responses: number; calls: number; queueMs: number; mainMs: number; initMs: number };
  system: { processCpuSeconds: number; logicalProcessors: number };
  streams: { allocatedBytes: number; consumers: number; streams: { name: string; published: number; dropped: number }[]; transport?: { connections: number; handshakeFailures: number; expiredTickets: number; lastHandshakeError: string } };
  audioCapture: { callbacks: number; users: number; sampleRate: number; published: number; dropped: number; unavailable: number; blockFrames: number; channels: number; bufferAvailable: boolean }[];
  lifecycleAction: string; audioJobs: number; audioSources?: number; recentLogs: ReaWebLogEntry[]; devtools: ReaWebDevToolsState;
  /** Frame channel. `pushed` keeps rising while the page is idle; `luaFrameAgeMs` says how stale Lua's content is. */
  frames?: { pushed: number; intervalMs: number; luaWrites: number; luaFrameAgeMs: number | null };
  realtime?: ReaWebRealtimeDiagnostics; }
interface ReaWebEvents {
  /** Pushed by the extension from the REAPER timer, independent of how often Lua runs.
   * `lua` is the nonempty UTF-8 text Lua last wrote with ReaWeb_SetFrame, unchanged. */
  frame: { sequence: number; playing?: number; position?: number; tempo?: number; cursor?: number;
    lua?: string; luaAgeMs?: number };
  'devices-changed': ReaWebDevices;
  /** @deprecated Use `devices-changed`. */
  devicesChanged: ReaWebEvents['devices-changed'];
  'file-change': ReaWebFileChange;
  'native-timer': { id: number };
  /** @deprecated Use `track-selection-changed` for new subscriptions. This name retains the Native Monitor payload in WebUI. */
  trackSelectionChanged: ReaWebNativeInvalidation;
  'track-state-changed': ReaWebNativeInvalidation;
  /** @deprecated Use `track-state-changed`. */
  trackStateChanged: ReaWebEvents['track-state-changed'];
  'marker-list-changed': ReaWebNativeInvalidation;
  /** @deprecated Use `marker-list-changed`. */
  markersChanged: ReaWebEvents['marker-list-changed'];
  'region-list-changed': ReaWebNativeInvalidation;
  /** @deprecated Use `region-list-changed`. */
  regionsChanged: ReaWebEvents['region-list-changed'];
  'transport-state-changed': ReaWebNativeState & { state?: number; playing?: boolean; paused?: boolean; recording?: boolean;
    position?: number; cursor?: number; tempo?: number; rate?: number; loop?: boolean };
  /** @deprecated Use `transport-state-changed`. */
  transportChanged: Omit<ReaWebEvents['transport-state-changed'], 'tempo'>;
  'projects-state-changed': ReaWebNativeState & { activeProject?: string; projects?: { id: string; path: string; dirty: boolean }[];
    changeCount?: number; generation?: number };
  /** @deprecated Use `projects-state-changed`. */
  projectChanged: ReaWebEvents['projects-state-changed'];
  'current-region-changed': ReaWebNativeState & { region?: ReaWebRegion | null };
  /** @deprecated Use `current-region-changed`. */
  currentRegionChanged: ReaWebEvents['current-region-changed'];
  'loop-points-changed': ReaWebNativeState & { start?: number; end?: number };
  /** @deprecated Use `loop-points-changed`. */
  loopPointsChanged: ReaWebEvents['loop-points-changed'];
  'time-selection-changed': ReaWebEvents['loop-points-changed'];
  /** @deprecated Use `time-selection-changed`. */
  timeSelectionChanged: ReaWebEvents['time-selection-changed'];
  /** Original Lua text, FIFO within this document. No snapshot or replay. */
  message: string;
  /** Discrete native drops; no initial snapshot or replay. */
  'native-drop': ReaWebDropPayload;
  'track-added': { projectEpoch: number; revision: number; guids: string[] };
  'track-deleted': { projectEpoch: number; revision: number; guids: string[] };
  /** @deprecated Use `track-selection-changed`. */
  'track-selected': ReaWebEvents['track-selection-changed'];
  'playback-state-changed': { projectEpoch: number; available: boolean; state?: number };
  'tempo-changed': { projectEpoch: number; available: boolean; tempo?: number };
  'marker-changed': { projectEpoch: number; revision: number; invalidated: true };
  'fx-changed': ReaWebEvents['marker-changed'];
  'project-loaded': { projectEpoch: number };
  /** Observed current-project save; excludes Undo serialization and autosave backups. */
  'project-saved': { projectEpoch: number; path: string; observation: 'file-updated-and-project-clean' };
  'theme-changed': ReaWebTheme;
}
/** Identifies a track within one project epoch. The index is only a lookup hint. */
interface ReaWebTrackRef {
  readonly projectEpoch: number;
  readonly guid: string;
  readonly index?: number;
}
type ReaWebFxTarget = ({chain: 'take'; take: string} | {chain?: 'main' | 'input' | 'monitoring'; take?: never}) & {track: string; fx: string};
type ReaWebFxRef = Readonly<ReaWebFxTarget & {projectEpoch: number; chain: 'main' | 'input' | 'monitoring' | 'take'}>;
interface ReaWebNativeDescription {
  name: string;
  available: boolean;
  runAvailable: boolean;
  reason: string | null;
  constraint?: string;
  extraGrant?: number;
  hostInteraction?: boolean;
  sdkLine?: number;
  returnEncoding?: string;
  exclusionCode?: string;
  exclusionDetail?: string;
  signature?: string;
  returnType?: string;
  parameters?: { name: string; type: string; direction: 'in' | 'out' | 'inout'; capacity?: string; fixedCapacity?: number; bounds?: [number, number]; values?: (string | number)[]; encoding?: string; constant?: boolean; nullOnly?: boolean; nullable?: boolean; omitOutput?: boolean }[];
  write?: boolean;
  writeWhen?: number;
  ranges?: Record<string, [number, number]>;
}

interface ReaWebAPI {
  readonly native: {
    read<T = unknown>(handle: {handle: string}): Promise<T>;
    release(handle: {handle: string}): Promise<null>;
    has(name: string): Promise<boolean>;
    describe(name: string): Promise<ReaWebNativeDescription>;
    run<T = unknown>(source: string, input?: unknown): Promise<T>;
  };
  readonly video: {
    getSourceInfo(): Promise<ReaWebVideoSourceInfo>;
    getCapabilities(): Promise<ReaWebVideoCapabilities>;
    openStream(options?: ReaWebVideoOptions): Promise<ReaWebStream>;
    /** Requires the video worker protocol used by the bundled video preview. */
    openWorkerStream(worker: Worker, options?: ReaWebVideoOptions): Promise<ReaWebWorkerVideoStream>;
    /** Requires nativePresentation.available. One native surface per window. */
    openSurface(options?: ReaWebVideoOptions): Promise<ReaWebVideoSurface>;
    getState(): Promise<ReaWebVideoState>;
    getDiagnostics(): Promise<ReaWebVideoDiagnostics>;
  };
  readonly realtime: {
    getCapabilities(): Promise<ReaWebRealtimeCapabilities>;
    getDiagnostics(): Promise<ReaWebRealtimeDiagnostics>;
    subscribe(source: 'transport', options?: { updateRate?: number;
      onData?: (state: Readonly<ReaWebTransportSnapshot>) => void;
      onError?: (error: Error & { code?: string }) => void;
      onClose?: (reason: Error & { code?: string }) => void;
    }): Promise<ReaWebRealtimeSubscription>;
    subscribe(source: 'fx-parameters', options: ReaWebFxTarget & { parameters: readonly number[];
      updateRate?: number; onData?: (state: Readonly<ReaWebFxParametersSnapshot>) => void;
      onError?: (error: Error & { code?: string }) => void;
      onClose?: (reason: Error & { code?: string }) => void;
    }): Promise<ReaWebRealtimeSubscription<ReaWebFxParametersSnapshot>>;
    subscribe(source: 'track-controls', options: { tracks: readonly string[]; properties?: readonly ReaWebTrackProperty[];
      updateRate?: number; onData?: (state: Readonly<ReaWebTrackControlsSnapshot>) => void;
      onError?: (error: Error & { code?: string }) => void;
      onClose?: (reason: Error & { code?: string }) => void;
    }): Promise<ReaWebRealtimeSubscription<ReaWebTrackControlsSnapshot>>;
  };
  readonly stream: {
    open(name: string): Promise<ReaWebStream>;
    getDiagnostics(): Promise<{ allocatedBytes: number; consumers: number; streams: { name: string; published: number; dropped: number }[]; transport?: { connections: number; handshakeFailures: number; expiredTickets: number; lastHandshakeError: string } }>;
  };
  readonly host: {
    service(name: string): ReaWebHostService;
    /** Queue text for Lua ReaWeb_Receive. Other JSON values are serialized. Resolves true on acceptance.
     * Limit 1 MiB UTF-8, no raw NUL. Invalid values and queue overflow reject. */
    send(message: ReaWebHostMessage): Promise<boolean>;
  };
  readonly fs: {
    /** Existing absolute user directory, or null when unavailable. Never creates a directory. */
    getKnownFolder(name: ReaWebKnownFolder): Promise<string | null>;
    /** One worker request for all 11 directories, or only the specified keys. */
    getKnownFolders(): Promise<Record<ReaWebKnownFolder, string | null>>;
    getKnownFolders<K extends ReaWebKnownFolder>(names: readonly K[]): Promise<Record<K, string | null>>;
    /** Document-bound transactional writer. Parent must exist. Overwrite defaults to false. */
    openWrite(path: string, options?: { overwrite?: boolean; expectedBytes?: number }): Promise<ReaWebFileWriter>;
    /** Document-scoped read-only media URL. Release when unused. Reload/close revokes it. */
    openMedia(path: string): Promise<Readonly<{ url: string; size: number; type: string; close(): Promise<boolean> }>>;
    /** Resolves after the native baseline scan. Changes are coalesced at 250 ms. */
    watch(path: string, callback: (event: ReaWebFileChange) => void | Promise<void>, options?: { recursive?: boolean }): Promise<ReaWebDispose>;
    /** Encoding-specific helpers use the same worker and 16 MiB limit as readFile/writeFile. */
    readText(path: string): Promise<string>;
    /** Up to 128 direct filenames, 4 MiB total. Returns UTF-8 text or an error code per input, in order. */
    readTextBatch(directory: string, names: readonly string[]): Promise<ReaWebTextResult[]>;
    writeText(path: string, text: string, options?: { overwrite?: boolean }): Promise<{ path: string; bytes: number }>;
    readBinary(path: string): Promise<Uint8Array>;
    writeBinary(path: string, bytes: Uint8Array, options?: { overwrite?: boolean }): Promise<{ path: string; bytes: number }>;
    /** Files run on the worker, relative to the entry directory. Absolute local paths are allowed. */
    readFile(path: string, options?: { encoding?: 'utf8' }): Promise<string>;
    readFile(path: string, options: { encoding: 'binary' }): Promise<Uint8Array>;
    /** Atomic replacement; overwrite defaults to false. Parent directory must exist. Limit 16 MiB. */
    writeFile(path: string, data: string, options?: { encoding?: 'utf8'; overwrite?: boolean }): Promise<{ path: string; bytes: number }>;
    writeFile(path: string, data: Uint8Array, options: { encoding: 'binary'; overwrite?: boolean }): Promise<{ path: string; bytes: number }>;
    stat(path: string): Promise<ReaWebFileInfo>;
    /** Optional opaque change tokens for regular files. Missing tokens require a fresh read. */
    readDirectory(path: string, options?: { versions?: boolean }): Promise<ReaWebDirectoryEntry[]>;
    makeDirectory(path: string, options?: { recursive?: boolean }): Promise<boolean>;
    /** Worker operation. Both paths are entry-relative or absolute filenames. Parent must exist.
     * No overwrite by default. Regular files only, no final symlinks. Cross-volume moves copy then delete.
     * FILE_MOVE_PARTIAL means the complete destination exists but removing the source failed. */
    moveFile(source: string, destination: string, options?: { overwrite?: boolean }): Promise<{ source: string; path: string; bytes: number }>;
  };
  readonly clipboard: {
    /** Custom ReaWebAPI MIME format. Limit 16 MiB. */
    readBinary(format: string): Promise<Uint8Array>;
    writeBinary(format: string, bytes: Uint8Array): Promise<boolean>;
    readText(): Promise<string>;
    writeText(text: string): Promise<boolean>;
  };
  readonly system: {
    getDevices(): Promise<ReaWebDevices>;
    getDisplays(): Promise<ReaWebDisplay[]>;
    openMIDIInput(device?: number): Promise<ReaWebStream>;
    /** Milliseconds. Repeats skip missed periods. This is not a frame clock. */
    schedule(callback: (event: { id: number }) => void | Promise<void>, options?: { delay?: number; interval?: number }): Promise<ReaWebDispose>;
    getCapabilities(): Promise<ReaWebCapabilities>;
    getPlatform(): Promise<ReaWebPlatform>;
    getArchitecture(): Promise<ReaWebArchitecture>;
    /** Selects an existing local path in the OS file manager. Linux may open its parent instead. */
    revealInFileManager(path: string): Promise<boolean>;
    /** Opens http/https/mailto using the operating system; never navigates the privileged page. */
    openExternal(url: string): Promise<boolean>;
  };
  readonly dragDrop: {
    /** Native copy drag of 1..256 existing regular files. Hold the left mouse button.
     * Relative paths resolve from the entry directory. False means cancelled/rejected. */
    startFiles(paths: string[]): Promise<boolean>;
    /** Native copy drag of nonempty text (at most 16 MiB UTF-8). Requires the same mouse gesture. */
    startText(text: string): Promise<boolean>;
  };
  readonly app: {
    getInfo(): Promise<ReaWebAppInfo>;
    /** Runtime-managed installation ID, derived from the FX identifier for JSFX and the URL in development. */
    getId(): Promise<string>;
    /** Main HTML application-name or title, or the JSFX desc, falling back to the directory name. */
    getName(): Promise<string>;
    /** Version from the reawebapi-version meta tag, or null. */
    getVersion(): Promise<string | null>;
    getRootPath(): Promise<string>;
    /** App-specific writable directory under REAPER's resource directory. */
    getDataPath(): Promise<string>;
  };
  readonly events: {
    on<K extends keyof ReaWebEvents>(name: K, callback: (state: ReaWebEvents[K]) => void | Promise<void>): Promise<ReaWebDispose>;
    /** Removes all registrations of this callback for this name; absent callbacks are a no-op. */
    off<K extends keyof ReaWebEvents>(name: K, callback: (state: ReaWebEvents[K]) => void | Promise<void>): Promise<void>;
  };
  readonly window: {
    /** Opens local HTML; relative paths resolve from the calling page's directory. */
    open(path: string, options?: ReaWebWindowOpenOptions): Promise<number>;
    setDocked(docked: boolean): Promise<boolean>;
    isDocked(): Promise<boolean>;
    /** Default true. False allows REAPER's normal global shortcut policy for this window. */
    setKeyboardCapture(capture: boolean): Promise<boolean>;
    /** Opt-in Main-section shortcut routing outside editable fields. Standalone Apps only.
     * Defaults off, resets on reload. OS-reserved shortcuts remain with the OS. */
    setShortcutRouting(enabled: boolean): Promise<boolean>;
    /** Route unmodified Space outside editable fields to REAPER for this App or JSFX page.
     * Overrides the initial setting until navigation/reload, without writing configuration or changing keyboard capture. */
    setDawKeyboard(enabled: boolean): Promise<boolean>;
    /** Explicitly trust a loopback HTTP server; regular window.open stays local-file only. */
    openDev(url: string): Promise<number>;

    getSize(): Promise<Pick<ReaWebBounds, 'width' | 'height' | 'mode' | 'units'>>;
    /** Floating windows only. Values are outer dimensions in native desktop units, not CSS pixels. */
    setSize(width: number, height: number): Promise<ReaWebBounds>;
    getPosition(): Promise<Pick<ReaWebBounds, 'x' | 'y' | 'mode' | 'units'>>;
    setPosition(x: number, y: number): Promise<ReaWebBounds>;
    show(): Promise<ReaWebWindowState>; hide(): Promise<ReaWebWindowState>;
    getState(): Promise<ReaWebWindowState>;
    getMaxRefreshRate(): Promise<number | null>;
    /** Changes the current window without navigation. Docker retains the preference until undocking. */
    /** Native client-area input policy. A pending pointer gesture retains its current target. */
    setMouseMode(mode: ReaWebMouseMode): Promise<boolean>;
    /** Atomically replace the union of viewport CSS-pixel rectangles. */
    setMouseRegions(regions: ReaWebMouseRegion[]): Promise<boolean>;
    setFrameless(frameless: boolean): Promise<ReaWebWindowState>;
    /** Finite radius 0..64 in logical desktop units. Zero removes custom clipping.
     * Suspended while docked/maximized. macOS/Linux use system corners when framed. */
    setCornerRadius(radius: number): Promise<ReaWebWindowState>;
    /** Override the HTML title for this window, including reloads. Requires 1–256 UTF-8 bytes without NUL. */
    setTitle(title: string): Promise<boolean>;
    /** Overrides automatic HTML favicon synchronization for this window session, including reloads. PNG, ICO or SVG from an App-root-relative or absolute local path. */
    setIcon(path: string): Promise<boolean>;
    /** Shows/hides the title-bar icon and its space, retaining the icon. Defaults to true and survives reloads. Linux decorations depend on the window manager. Resolves to true on success. */
    setIconVisible(visible: boolean): Promise<boolean>;
    focus(): Promise<boolean>;
    close(): Promise<boolean>; reload(): Promise<boolean>;
  };
  readonly dialog: {
    /** Null is cancellation, not an error. */
    openFile(options?: ReaWebDialogOptions): Promise<string | null>;
    /** Chooses a destination; does not write the file. */
    saveFile(options?: ReaWebDialogOptions): Promise<string | null>;
    selectFolder(options?: ReaWebDialogOptions): Promise<string | null>;
  };
  readonly theme: {
    getColors(): Promise<ReaWebTheme>;
    /** Applies variables and follows changes; disposal restores previous inline values. */
    apply(element?: HTMLElement): Promise<ReaWebDispose>;
  };
  readonly debug: {
    log(...values: unknown[]): Promise<boolean>;
    warn(...values: unknown[]): Promise<boolean>; error(...values: unknown[]): Promise<boolean>;
    inspect(value: unknown): Promise<boolean>; getLogs(): Promise<ReaWebLogEntry[]>;
    getDiagnostics(): Promise<ReaWebDiagnostics>; openDevTools(): Promise<boolean>;
  };
  readonly lifecycle: {
    /** Resolves after the native protocol handshake. API calls wait for this automatically. */
    readonly ready: Promise<Readonly<ReaWebCapabilities & { windowId: number; projectEpoch: number }>>;
    /** Callbacks run before document destruction and may return a Promise.
     * Native cleanup still runs after a 2000 ms deadline. */
    on(name: 'before-close' | 'before-reload' | 'cleanup', callback: (event: ReaWebCleanupEvent) => void | Promise<void>): Promise<ReaWebDispose>;
  };
  readonly transaction: {
    beginUndo(label: string): Promise<string>;
    endUndo(token: string): Promise<boolean>;
    withUndo<T>(label: string, callback: () => T | Promise<T>): Promise<T>;

  };
  readonly audio: {
    /** Built-in meter Float32 prefix (7*C+14): samplePeak[C], truePeak[C], channelRms[C], sampleClipCount[C],
     * truePeakClipCount[C], channelMaxSamplePeak[C], channelMaxTruePeak[C],
     * rmsMomentary, rmsIntegrated, maxRmsMomentary, lufsMomentary, lufsShortTerm, lufsIntegrated,
     * loudnessRange, maxLufsMomentary, maxLufsShortTerm, maxSamplePeak, maxTruePeak, processedSeconds,
     * loudnessRangeLow, loudnessRangeHigh. Global peak maxima reduce the channel maxima.
     * A 6*C Float32 suffix preserves uint64 counters as 24/24/16-bit limbs.
     * Use decodeMeter for exact bigint counts. Prefix counter slots are approximate compatibility values.
     * True Peak, RMS-I, LUFS-M/S/I and LRA follow Cockos loudness_meter.
     * Peaks/channel RMS are linear amplitude. Global RMS is dBFS, loudness is LUFS, LRA is LU.
     * Clip counts and maxima accumulate until reset. Channel RMS covers the publication interval.
     * All meter history shares one reset lifecycle. processedSeconds counts processed PCM frames / sample rate. */
    openStream(kind: 'audio' | 'spectrum' | 'meter' | 'waveform', options?: {
      source?: 'master' | 'input' | 'selected-track' | `track:${string}`; fftSize?: number; updateRate?: number;
      /** Track sources only. post-fx reads the parent mix input before fader gain and can include track pan. post-fader includes that gain. */
      tap?: 'pre-fx' | 'post-fx' | 'post-fader';
      /** Sum routed pre-FX track source PCM. Track sources only, defaults to false. */
      aggregate?: boolean;
      /** Meter only. Cockos mono calibration: subtract 3 dB from global RMS/LUFS, without downmixing PCM. */
      forceMono?: boolean;
      /** Meter only. Defaults to playback-only. Controls RMS-I, LUFS-I and LRA history only. */
      integratedMode?: 'continuous' | 'playback-only';
      /** Meter only, defaults to true. Hardware sources still analyze while stopped. */
      resetOnPlaybackStart?: boolean;
    }): Promise<ReaWebStream>;
    /** Reset a built-in meter opened by this window. Resolves when the worker reset is queued. */
    resetMeter(name: string): Promise<boolean>;
    /** Decode the built-in Meter's 13*C+14 Float32 payload without modifying it. */
    decodeMeter(data: Float32Array, channels: number): {
      samplePeak: Float32Array; truePeak: Float32Array; channelRms: Float32Array;
      sampleClipCount: bigint[]; truePeakClipCount: bigint[];
      channelMaxSamplePeak: Float32Array; channelMaxTruePeak: Float32Array;
      rmsMomentary: number; rmsIntegrated: number; maxRmsMomentary: number;
      lufsMomentary: number; lufsShortTerm: number; lufsIntegrated: number;
      loudnessRange: number; loudnessRangeLow: number; loudnessRangeHigh: number;
      maxLufsMomentary: number; maxLufsShortTerm: number;
      maxSamplePeak: number; maxTruePeak: number; processedSeconds: number;
    };
    /** Explicit coalescing: one in-flight write and the latest waiting value per track/key.
     * Superseded values settle without being sent. Does not create an Undo gesture.
     */
    setTrackValueLatest(track: ReaWebTrackRef, key: ReaWebContinuousTrackKey, value: number): Promise<{ applied: boolean; superseded: boolean }>;
    getFxRef(target: ReaWebFxTarget): Promise<ReaWebFxRef>;
    setFxParameterLatest(ref: ReaWebFxRef, index: number, normalized: number): Promise<{applied: boolean; superseded: boolean}>;

    openSource(path: string): Promise<ReaWebAudioSource>;
    getFileInfo(path: string): Promise<ReaWebAudioFileInfo>;
    getWaveform(path: string, options?: ReaWebWaveformOptions): Promise<ReaWebWaveform>;
    /** Returns the first selected track in the current project, or null for an empty selection. */
    getSelectedTrackRef(): Promise<ReaWebTrackRef | null>;
    getTrackMix(track: ReaWebTrackRef): Promise<{ name: string; volume: number }>;
    applyTrackGain(track: ReaWebTrackRef, volume: number, undoLabel: string): Promise<{ name: string; volume: number }>;
    controlTransport(action: 'play' | 'pause' | 'stop'): Promise<null>;
    getTrackMeter(track: ReaWebTrackRef): Promise<ReaWebTrackMeter>;
  };
}

/** Native host snapshot, not audio-block timing. No interpolation is applied. */
interface ReaWebTransportSnapshot {
  source: 'transport'; position: number; playState: number;
  /** Playback rate multiplier at position. */
  playRate: number;
  /** Tempo-map BPM at position, without the playback rate multiplier. */
  tempo: number;
  timeSignature: Readonly<{ numerator: number; denominator: number }>;
  /** Cumulative project quarter-note position, including fractional QN. */
  beatPosition: number;
  /** Host monotonic seconds; not directly comparable with performance.now(). */
  sampledAt: number;
  sampleDurationMs: number;
  projectEpoch: bigint; projectChanged: boolean;
  sourceSequence: bigint; sequence: bigint; producerDropped: bigint;
}
type ReaWebTrackProperty = 'volume' | 'pan' | 'mute' | 'solo';
interface ReaWebTrackControlsSnapshot {
  source: 'track-controls';
  tracks: readonly Readonly<{ guid: string; volume?: number; pan?: number; mute?: boolean; solo?: number }>[];
  sampledAt: number; sampleDurationMs: number;
  projectEpoch: bigint; sourceSequence: bigint; sequence: bigint; producerDropped: bigint;
}
interface ReaWebFxParametersSnapshot {
  source: 'fx-parameters'; track: string; fx: string;
  values: readonly Readonly<{ index: number; normalized: number }>[];
  sampledAt: number; sampleDurationMs: number;
  projectEpoch: bigint; sourceSequence: bigint; sequence: bigint; producerDropped: bigint;
}
interface ReaWebRealtimeSubscription<T extends ReaWebTransportSnapshot | ReaWebTrackControlsSnapshot | ReaWebFxParametersSnapshot = ReaWebTransportSnapshot> {
  readonly source: T['source']; readonly updateRate: number;
  readonly closed: boolean; readonly error: (Error & { code?: string }) | null;
  latest(): Readonly<T> | null;
  close(): Promise<void>;
}
interface ReaWebRealtimeCapabilities {
  version: 1; supported: boolean; hardRealtime: false; maxSubscriptions: number;
  clock: 'host-monotonic-seconds';
  sources: Record<string, { available: boolean; schema: string; minRate: number; maxRate: number;
    defaultRate: number; policy: 'latest'; sampling: 'native-thread' | 'main-thread'; chains?: ('main' | 'input' | 'monitoring' | 'take')[]; containers?: boolean; maxParameters?: number }>;
}
interface ReaWebRealtimeDiagnostics {
  schedulerRate: number; skippedBusy: number;
  subscriptions: { id: number; source: string; updateRate: number; published: number; publishDropped: number;
    received?: number; receiveHz?: number; sequenceGaps?: number;
    sampled?: number; unchanged?: number; skippedPeriods?: number; sampleHz?: number; publishHz?: number;
    sampleDurationMs?: number; lastPublishedAt?: number; sampleToPublishMs?: number;
    lastTrigger?: 'initial' | 'control-surface' | 'periodic' }[];
  sources: Record<string, { sampled: number; errors: number; maxSampleIntervalMs: number; lastSampleAt: number;
    callbackTriggered?: number; periodicSnapshots?: number }>;
}
