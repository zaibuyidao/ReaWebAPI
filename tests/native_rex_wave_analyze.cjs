const fs = require('node:fs');
const path = require('node:path');

const readWave = (directory, window) => {
  const [header, ...lines] = fs.readFileSync(path.join(directory, window.file), 'ascii').trim().split(/\r?\n/);
  const [frame, position] = header.split(' ').map(Number);
  if (frame !== window.frame || position !== window.position || lines.length !== window.frames) {
    throw Error(`Wrong PCM window ${window.file}`);
  }
  const channels = [new Float64Array(lines.length), new Float64Array(lines.length)];
  for (let index = 0; index < lines.length; ++index) {
    const [left, right] = lines[index].split(' ').map(Number);
    channels[0][index] = left;
    channels[1][index] = right;
  }
  return channels;
};

function compare(reference, actual, start, length = 896, search = 2048) {
  const score = (lag, step) => {
    let aa = 0, bb = 0, ab = 0;
    for (let i = start; i < start + length; i += step) {
      for (let channel = 0; channel < 2; ++channel) {
        const a = reference[channel][i], b = actual[channel][i + lag];
        aa += a * a; bb += b * b; ab += a * b;
      }
    }
    return aa > 0 && bb > 0 ? ab / Math.sqrt(aa * bb) : -1;
  };
  const first = Math.max(-search, -start);
  const last = Math.min(search, actual[0].length - start - length);
  const coarse = [];
  for (let lag = first; lag <= last; lag += 4) coarse.push({lag, score:score(lag, 4)});
  coarse.sort((a, b) => b.score - a.score);
  const refined = new Map();
  for (const {lag} of coarse.slice(0, 72)) {
    for (let offset = Math.max(first, lag - 3); offset <= Math.min(last, lag + 3); ++offset) {
      if (!refined.has(offset)) refined.set(offset, score(offset, 1));
    }
  }
  const ranked = [...refined].sort((a, b) => b[1] - a[1]);
  const [lag, peak] = ranked[0];
  const runnerUp = ranked.find(([offset]) => Math.abs(offset - lag) >= 16)?.[1];
  const margin = runnerUp === undefined ? null : peak - runnerUp;
  let exactFrames = 0;
  for (let i = start; i < start + length; ++i) {
    if (reference[0][i] === actual[0][i + lag] && reference[1][i] === actual[1][i + lag]) ++exactFrames;
  }
  return {lag, correlation:Number(peak.toFixed(6)), margin:margin === null ? null : Number(margin.toFixed(6)),
    exactFrames, frames:length, unique:peak >= .95 && margin !== null && margin >= .04};
}

function pair(directory, reference, actual, actualDir = directory, search = 2048) {
  const a = readWave(directory, reference), b = readWave(actualDir, actual);
  const anchor = reference.frames / 2;
  const before = [anchor - 5500, anchor - 3700, anchor - 1700].map(start => compare(a, b, start, 896, search));
  const after = [anchor + 400, anchor + 2200, anchor + 4050].map(start => compare(a, b, start, 896, search));
  const stableLag = results => {
    const valid = results.filter(row => row.unique).map(row => row.lag);
    return valid.length >= 2 && Math.max(...valid) - Math.min(...valid) <= 8 ? valid[0] : null;
  };
  return {before, after, beforeLag:stableLag(before), afterLag:stableLag(after),
    wide:compare(a,b,anchor-3000,6000,search)};
}

function landmarks(directory, rows) {
  return [...new Set(rows.map(row => row.profile))].flatMap(profile => {
    const scenarios = rows.filter(row => row.profile === profile);
    const pairs = [[0,1],[0,2],[1,2]];
    return pairs.map(([left,right]) => {
      const a = scenarios[left], b = scenarios[right];
      const result = pair(directory,a.waveform,b.waveform);
      const delta = result.beforeLag === null || result.afterLag === null ? null : result.afterLag - result.beforeLag;
      return {profile, reference:a.kind, actual:b.kind, ...result, delta};
    });
  });
}

function projectClock(directory, rows) {
  return [0,83,113].map(requested => {
    const [a,b] = rows.filter(row => row.requested === requested);
    return {requested, maps:[a.map,b.map],
      atStart:pair(directory,a.before,b.before), afterMarker:pair(directory,a.after,b.after)};
  });
}

const [profile,reportFile,referenceProfile,referenceReportFile] = process.argv.slice(2);
const report = JSON.parse(fs.readFileSync(reportFile, 'utf8'));
const directory = path.join(profile,'App');
const result = {};
for (const row of report.cases) {
  if (row.status !== 'pass') continue;
  if (/landmark-(replay|aligned|distinct|coded|wide)$/.test(row.name)) result.landmarks = landmarks(directory,row.observed.controls);
  if (row.name.endsWith('project-clock-live')) {
    const [zero,fixed] = row.observed.controls;
    result.live = {
      map:zero.map, edits:[zero.edit,fixed.edit],
      atStart:pair(directory,zero.before,fixed.before,directory,4900),
      afterMarker:pair(directory,zero.after,fixed.after,directory,4900)
    };
  }
  if (row.name.endsWith('project-clock')) {
    result.projectClock = projectClock(directory,row.observed.controls);
    if (referenceReportFile) {
      const referenceReport = JSON.parse(fs.readFileSync(referenceReportFile, 'utf8'));
      const reference = referenceReport.cases.find(row => row.name.endsWith('project-clock-reference') && row.status === 'pass');
      result.fixed120 = row.observed.controls.filter(row => row.requested === 0).map(zero => {
        const fixed = reference.observed.controls.find(row => JSON.stringify(row.map) === JSON.stringify(zero.map));
        return {map:zero.map,
          atStart:pair(directory,zero.before,fixed.before,path.join(referenceProfile,'App'),4900),
          afterMarker:pair(directory,zero.after,fixed.after,path.join(referenceProfile,'App'),4900)};
      });
    }
  }
}
console.log(JSON.stringify(result,null,2));
