(async () => {
  const results = { checks: [], formats: {}, seeks: [] };
  const assert = (ok, label) => { if (!ok) throw Error(label); };
  const reject = async (work, code) => {
    try { await work; } catch (e) { if (e.code === code) return; throw e; }
    throw Error('Expected ' + code);
  };
  const rmsError = (data, channels, channel, rate, hz, gain, skip = 128) => {
    let sum = 0;
    const n = data.length / channels;
    for (let i = skip; i < n - skip; i++)
      sum += (data[i * channels + channel] - gain * Math.sin(2 * Math.PI * hz * i / rate)) ** 2;
    return Math.sqrt(sum / (n - 2 * skip));
  };
  const open = path => reaper.audio.openSource(path);
  const second = location.pathname.includes('two.html');
  const output = second ? 'two.json' : 'one.json';
  const write = () => reaper.fs.writeText(output, JSON.stringify(results), { overwrite: true });
  try {
    const caps = await reaper.lifecycle.ready;
    assert(caps.runtime.audio.fileSources, 'capabilities');
    results.version = caps.version;
    const count = async () => (await reaper.debug.getDiagnostics()).audioSources;
    if (!sessionStorage.getItem('reloaded')) {
      await open('source.wav');
      assert(await count() === 1, 'opened source count');
      sessionStorage.setItem('reloaded', 'yes');
      location.reload();
      return;
    }
    assert(await count() === 0, 'leaked decoder after reload');
    results.checks.push('automatic release on reload');
    const sources = [];
    for (let i = 0; i < 4; i++) sources.push(await open('source.wav'));
    await reject(open('source.wav'), 'AUDIO_SOURCE_LIMIT');
    const together = await Promise.all(sources.map((s,i) => s.readSamples({start:i, frames:2048})));
    assert(together.every(b => b.frames === 2048 && Math.abs(b.samples[2] - .0216) < .0002), 'independent reads');
    await Promise.all(sources.map(s => s.close()));
    for (let i = 0; i < 12; i++) {
      const src = await open('source.wav');
      const signal = new AbortController();
      const reading = src.readSamples({frames: 65536, signal: signal.signal});
      signal.abort();
      await reject(reading, 'AUDIO_ABORTED');
      const probe = await src.readSamples({ startFrame: 48000, frames: 8 });
      assert(probe.frames === 8, 'reuse after cancellation');
      await Promise.all([src.close(), src.close()]);
      await reject(src.readSamples(), 'AUDIO_CLOSED');
    }
    results.checks.push('quota, concurrent readers, 12 abort/reuse/close cycles');
    const long = await open('long.wav');
    assert(long.duration === 12600 && long.channels === 2, 'duration above 2 GiB: ' + long.duration);
    const marks = [0,19,1503,9000,11999,12599];
    for (const k of [5,1,4,0,2,3,5,4,1,0]) {
      const t = performance.now();
      const b = await long.readSamples({ start: marks[k] + .25, frames: 4096 });
      results.seeks.push(+(performance.now() - t).toFixed(2));
      assert(b.frames === 4096 && b.samples.every((x,i) => x === (i%2 ? -1 : 1)*(k+1)/32), 'seek at ' + marks[k]);
    }
    const tail = await long.readSamples({startFrame:12600*48000-17, frames: 512});
    const end = await long.readSamples({start:12600,frames:100});
    assert(tail.frames === 17 && tail.eof && end.frames === 0 && end.eof, 'partial block / EOF');
    await long.close();
    results.checks.push('3.5 h WAV random access and EOF');
    const quad = await open('quad.wav');
    const q = await quad.readSamples({frames:512});
    assert(q.channels === 4 && q.samples[2] === .0625 && q.samples[3] === -.125, 'quad');
    await quad.close();
    const mono = await open('mono.wav');
    const m = await mono.readSamples({frames:512});
    assert(m.samples.length === 512 && m.channels === 1, 'mono');
    await mono.close();
    results.checks.push('mono and quad');
    for (const ext of JSON.parse(await reaper.fs.readText('formats.json'))) {
      const entry = results.formats[ext] = {};
      let src;
      try {
        src = await open('source.' + ext);
        entry.duration = src.duration;
        const t = performance.now();
        let total = 0, checksum = 0, chunks = 0;
        for await (const block of src.readChunks({start:1, frames:48000*8+37, chunkFrames:65536})) {
          assert(block.startFrame === 48000 + total && block.samples.length === block.frames*2, ext + ' chunk layout');
          for (let i=0;i<block.samples.length;i+=2) checksum += block.samples[i]**2;
          total += block.frames;
          ++chunks;
        }
        entry.ms = +(performance.now()-t).toFixed(1);
        entry.frames = total;
        entry.speed = +(total / 48 / entry.ms).toFixed(1);
        entry.rms = +Math.sqrt(checksum/total).toFixed(5);
        assert(total === 384037 && chunks === 6 && Math.abs(entry.rms-.26516)<.035, ext+' length or RMS');
        for (const sampleRate of [44100, 96000, 48000]) {
          const block = await src.readSamples({start:4, sampleRate, channels:2, frames:sampleRate / 2});
          assert(block.frames === sampleRate / 2, ext+' short sample');
          let crossings = 0;
          for (let i=2;i<block.samples.length;i+=2)
            if (block.samples[i-2]<0 && block.samples[i]>=0) ++crossings;
          const error = rmsError(block.samples, 2, 0, sampleRate, 440, .375);
          entry[sampleRate] = {hz:crossings*2, rmsError:+error.toFixed(6)};
          assert(Math.abs(crossings*2-440)<=2, ext + ' pitch at ' + sampleRate);
          if (['wav','flac','aiff','wv'].includes(ext)) assert(error < .001, ext+' resample phase');
        }
        entry.ok = true;
      } catch (error) { entry.error = String(error) + ' ' + error.code; }
      finally { if (src) await src.close(); }
    }
    assert(await count() === 0, 'leaked decoder after close');
    results.passed = Object.values(results.formats).every(r => r.ok);
  } catch (e) { results.error = String(e) + ' ' + e.code; results.stack = e.stack; }
  await write();
})();
