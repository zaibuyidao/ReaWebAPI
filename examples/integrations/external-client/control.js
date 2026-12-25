'use strict';
(() => {
  let epoch, projects, regions, active, revision = 0;
  const selected = id => $(id).selectedOptions[0]?.item;
  const sdk = (name, ...args) => call('native.call', {projectEpoch: epoch, name, args});

  // Send only functions defined here. All variable data travels separately as input.
  function run(fn, input) {
    return call('native.run', {projectEpoch: epoch, source: 'return (' + fn.toString() + ')(input);', input});
  }
  async function list(fn, version, params = {}) {
    const current = socket, items = [];
    for (let offset = 0; ; offset += 32) {
      const page = await run(fn, {...params, offset});
      if (current !== socket || version !== revision) return null;
      items.push(...page.items);
      if (!page.more) return items;
    }
  }

  // Each of these functions runs entirely in one Native Bridge task.
  function readProjects({offset}) {
    const items = [];
    for (let i = offset; i < offset + 32; ++i) {
      const project = EnumProjects(i, null, 0).returnValue;
      if (!project) return {items, more: false};
      items.push({project, name: GetProjectName(project, null, 1024).out.bufOut});
    }
    return {items, more: true};
  }
  function readRegions({offset}) {
    const total = CountProjectMarkers(0, null, null).returnValue, items = [];
    for (let i = offset; i < Math.min(total, offset + 32); ++i) {
      const marker = EnumProjectMarkers3(0, i, null, null, null, null, null, null);
      if (!marker.returnValue) throw Error('Markers changed. Refresh controls.');
      const m = marker.out;
      if (m.isrgnOut) items.push({index: i, id: m.markrgnindexnumberOut, name: m.nameOut,
        start: m.posOut, end: m.rgnendOut});
    }
    return {items, more: total > offset + 32};
  }
  function readTracks({offset}) {
    const total = CountTracks(0), items = [];
    for (let i = offset; i < Math.min(total, offset + 32); ++i) {
      const track = GetTrack(0, i);
      items.push({track, name: GetTrackName(track, null, 1024).out.bufOut,
        volume: GetMediaTrackInfo_Value(track, 'D_VOL')});
    }
    return {items, more: total > offset + 32};
  }
  function readFx({track, offset}) {
    const total = TrackFX_GetCount(track), items = [];
    for (let i = offset; i < Math.min(total, offset + 32); ++i) {
      items.push({index: i, guid: TrackFX_GetFXGUID(track, i),
        name: TrackFX_GetFXName(track, i, null, 1024).out.bufOut});
    }
    return {items, more: total > offset + 32};
  }
  function readParameters({track, fx, offset}) {
    const i = fx.index;
    if (!fx.guid || i >= TrackFX_GetCount(track) || TrackFX_GetFXGUID(track, i) !== fx.guid)
      throw Error('FX changed. Refresh controls.');
    const total = TrackFX_GetNumParams(track, i), items = [];
    for (let p = offset; p < Math.min(total, offset + 32); ++p) {
      items.push({index: p, name: TrackFX_GetParamName(track, i, p, null, 1024).out.bufOut,
        value: TrackFX_GetParamNormalized(track, i, p)});
    }
    return {items, more: total > offset + 32};
  }
  function writeTrack({track, key, value}) {
    if (!SetMediaTrackInfo_Value(track, key, value)) throw Error('Track change failed.');
    UpdateArrange();
    return GetMediaTrackInfo_Value(track, key);
  }
  function writeParameter({track, fx, parameter, value}) {
    const i = fx.index, p = parameter.index;
    if (!fx.guid || i >= TrackFX_GetCount(track) || TrackFX_GetFXGUID(track, i) !== fx.guid ||
        p >= TrackFX_GetNumParams(track, i) || TrackFX_GetParamName(track, i, p, null, 1024).out.bufOut !== parameter.name)
      throw Error('FX or parameter changed. Refresh controls.');
    if (!TrackFX_SetParamNormalized(track, i, p, value)) throw Error('FX change failed.');
    TrackFX_EndParamEdit(track, i, p);
    return TrackFX_GetParamNormalized(track, i, p);
  }
  function transport(op) {
    const state = GetPlayState();
    if (op === 'play' && (!(state & 1) || (state & 2))) OnPlayButton();
    if (op === 'pause' && (state & 1) && !(state & 2)) OnPauseButton();
    if (op === 'stop' && state) OnStopButton();
    return GetPlayState();
  }
  function seekRegion(target) {
    if (GetPlayState() & 4) throw Error('Cannot switch while recording.');
    const marker = EnumProjectMarkers3(0, target.index, null, null, null, null, null, null);
    const m = marker.out;
    if (!marker.returnValue || !m.isrgnOut || m.markrgnindexnumberOut !== target.id ||
        m.posOut !== target.start || m.rgnendOut !== target.end || m.nameOut !== target.name)
      throw Error('Region changed. Refresh controls.');
    SetEditCurPos2(0, target.start, true, true);
    return target.start;
  }
  function selectProject(project) {
    const state = GetPlayState();
    if ((state | GetPlayStateEx(project)) & 4) throw Error('Cannot switch while recording.');
    if (state) OnStopButton();
    SelectProjectInstance(project);
    if ((state & 3) === 1 && !(GetPlayState() & 1)) OnPlayButton();
    return GetPlayState();
  }

  function options(id, items, label) {
    $(id).replaceChildren(...items.map((item, i) => {
      const option = new Option(label(item, i));
      option.item = item;
      return option;
    }));
    $(id).disabled = !items.length;
  }
  function bind(id, fn, event = 'onclick') {
    $(id)[event] = async () => {
      try { await fn(); } catch (error) {
        $('control-status').textContent = error.message;
        log('SDK error', error.message);
      }
    };
  }
  function number(id, max) {
    const value = $(id).valueAsNumber;
    if (!Number.isFinite(value) || value < 0 || value > max) throw Error('Enter a value from 0 to ' + max + '.');
    return value;
  }
  function showSongs() {
    const tabs = $('source').value === 'projects';
    const items = tabs ? projects : regions;
    options('song', items, (item, i) => (i + 1) + ' · ' + (item.name || 'Untitled'));
    if (tabs) $('song').selectedIndex = active;
    for (const id of ['switch', 'previous', 'next']) $(id).disabled = !items.length;
  }
  function showParameter() {
    const param = selected('parameter');
    $('value').value = param?.value ?? '';
    $('set-fx').disabled = !param;
  }
  const track = () => selected('track').track;
  async function showFx() {
    const id = ++revision;
    options('parameter', []);
    showParameter();
    if (!selected('fx')) return;
    const items = await list(readParameters, id, {track: track(), fx: selected('fx')});
    if (!items) return;
    options('parameter', items, p => p.index + ' · ' + p.name);
    showParameter();
  }
  async function showTrack() {
    const id = ++revision;
    options('fx', []);
    options('parameter', []);
    showParameter();
    const item = selected('track');
    $('volume').value = item?.volume ?? '';
    $('mixer').disabled = !item;
    if (!item) return;
    const effects = await list(readFx, id, {track: item.track});
    if (!effects) return;
    options('fx', effects, fx => fx.name);
    await showFx();
  }
  async function refresh() {
    const id = ++revision, current = socket;
    $('mixer').disabled = $('transport').disabled = true;
    $('control-status').textContent = 'Loading…';
    const info = await call('system.getInfo');
    if (current !== socket || id !== revision) return;
    epoch = info.projectEpoch;
    const [tab, tabs, cues, tracks] = await Promise.all([
      sdk('EnumProjects', -1, null, 0), list(readProjects, id), list(readRegions, id), list(readTracks, id)
    ]);
    if (current !== socket || id !== revision) return;
    projects = tabs;
    regions = cues;
    active = projects.findIndex(p => p.project.handle === tab.returnValue.handle);
    showSongs();
    $('transport').disabled = false;
    options('track', tracks, (item, i) => (i + 1) + ' · ' + item.name);
    await showTrack();
    if (current === socket) $('control-status').textContent = 'Ready';
  }
  async function change(fn, input) {
    const result = await run(fn, input);
    log('native.run · ' + fn.name, result);
    $('control-status').textContent = 'Applied';
    return result;
  }
  async function switchSong(direction) {
    if ($('source').value === 'projects') {
      const index = direction ? active + direction : $('song').selectedIndex;
      if (!projects[index]) throw Error('No project in this direction.');
      if (index !== active) await change(selectProject, projects[index].project);
      return refresh();
    }
    let target = selected('song');
    if (direction) {
      const id = revision;
      const [state, play, cursor] = await call('native.batch', {projectEpoch: epoch,
        calls: [{name: 'GetPlayState'}, {name: 'GetPlayPosition'}, {name: 'GetCursorPosition'}]});
      if (id !== revision) return;
      const position = state & 3 ? play : cursor;
      target = direction > 0 ? regions.find(r => r.start > position) :
        regions.slice().reverse().find(r => r.end <= position);
    }
    if (!target) throw Error('No region in this direction.');
    await change(seekRegion, target);
    $('song').selectedIndex = regions.indexOf(target);
  }
  bind('load-controls', refresh);
  for (const op of ['play', 'pause', 'stop']) bind(op, () => change(transport, op));
  bind('source', showSongs, 'onchange');
  bind('previous', () => switchSong(-1));
  bind('next', () => switchSong(1));
  bind('switch', () => switchSong(0));
  bind('track', showTrack, 'onchange');
  bind('fx', showFx, 'onchange');
  bind('parameter', showParameter, 'onchange');
  bind('set-volume', async () => {
    const item = selected('track');
    item.volume = await change(writeTrack, {track: item.track, key: 'D_VOL', value: number('volume', 4)});
    if (item === selected('track')) $('volume').value = item.volume;
  });
  for (const id of ['mute', 'unmute']) bind(id, () => change(writeTrack, {
    track: track(), key: 'B_MUTE', value: id === 'mute' ? 1 : 0
  }));
  bind('set-fx', async () => {
    const item = selected('parameter');
    item.value = await change(writeParameter, {track: track(), fx: selected('fx'),
      parameter: item, value: number('value', 1)});
    if (item === selected('parameter')) showParameter();
  });
})();
