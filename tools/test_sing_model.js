// Checks the singer's page's logic, web/sing_model.js.
//   node --test tools/test_sing_model.js
'use strict';
const test = require('node:test');
const assert = require('node:assert');
const M = require('../web/sing_model.js');

const note = (start_ms, end_ms, pitch, text = '', extra = {}) =>
  ({ start_ms, end_ms, pitch, text, join: false, spoken: false, slide: false, ...extra });
const phrase = (start_ms, end_ms, notes) => ({ start_ms, end_ms, overdrive: false, notes });
const near = (got, want, by) => assert.ok(Math.abs(got - want) <= by, `${got} is not within ${by} of ${want}`);

test('the clock runs on between replies, from the middle of the trip', () => {
  const c = new M.SongClock();
  assert.strictEqual(c.at(0), null);
  // band3 answered 10 ms after it was asked, so 10 ms before the answer came
  c.update(5000, 100, 120, false);
  assert.strictEqual(c.at(120), 5010);
  assert.strictEqual(c.at(1120), 6010);
});

test('a slow reply does not move the clock a quick one set', () => {
  const c = new M.SongClock();
  c.update(1000, 0, 10, false);           // the song is 995 ahead of this clock
  // 10 ms there and 90 back: half of the trip puts it 40 too far on
  c.update(1000 + 105, 100, 200, false);
  near(c.at(200), 1195, 1);
});

test('the clock follows the song when it drifts, and jumps with it when it seeks', () => {
  const c = new M.SongClock();
  for (let t = 0; t < 3000; t += 50) c.update(t, t, t, false);
  for (let t = 3000; t < 9000; t += 50) c.update(t + 30, t, t, false);
  near(c.at(9000), 9030, 1);
  c.update(60000, 9050, 9050, false);
  assert.strictEqual(c.at(9050), 60000);
  c.update(0, 9100, 9100, false);         // restarted
  assert.strictEqual(c.at(9100), 0);
});

test('a paused song holds still, and goes on from where it was', () => {
  const c = new M.SongClock();
  c.update(1000, 0, 0, false);
  c.update(1500, 500, 500, true);
  assert.strictEqual(c.at(9000), 1500);
  c.update(1500, 9000, 9000, false);
  assert.strictEqual(c.at(9100), 1600);
});

const phrases = [phrase(0, 1000, [note(0, 500, 60, 'a')])];
const song = (...names) => ({ parts: names.map((part) => ({ part, phrases: [part] })) });

test('each singer gets their own part', () => {
  const all = song('lead', 'harm1', 'harm2', 'harm3');
  assert.deepStrictEqual(M.toSing(all, 'lead', 'lead'), { phrases: ['lead'] });
  // the lead of the harmonies is their first part
  assert.deepStrictEqual(M.toSing(all, 'lead', 'harmonies'), { phrases: ['harm1'] });
  assert.deepStrictEqual(M.toSing(all, 'harm2', 'harmonies'), { phrases: ['harm2'] });
  assert.deepStrictEqual(M.toSing(all, 'harm3', 'harmonies'), { phrases: ['harm3'] });
});

test('a singer with nothing to sing is told why', () => {
  assert.deepStrictEqual(M.toSing(song('lead'), 'lead', 'none'), { problem: 'nobody' });
  assert.deepStrictEqual(M.toSing(song('lead', 'harm1', 'harm2'), 'harm2', 'lead'), { problem: 'solo' });
  assert.deepStrictEqual(M.toSing(song('lead', 'harm1', 'harm2'), 'harm3', 'harmonies'), { problem: 'missing' });
  assert.deepStrictEqual(M.toSing(song(), 'lead', 'lead'), { problem: 'missing' });
});

test('the phrase up is the one sung, or the next to come', () => {
  const list = [phrase(1000, 2000, []), phrase(3000, 4000, [])];
  assert.strictEqual(M.phraseAt(list, 0), 0);
  assert.strictEqual(M.phraseAt(list, 1999), 0);
  assert.strictEqual(M.phraseAt(list, 2000), 1);
  assert.strictEqual(M.phraseAt(list, 4000), 2);
});

const sliding = phrase(0, 2000, [
  note(0, 300, 60, 'Hel', { join: true }), note(300, 600, 62, 'lo'),
  note(600, 900, 64, '', { slide: true }), note(900, 1200, 65, '', { slide: true }), note(1500, 1800, 60, 'you')]);

test('a slide holds its word and bends its tube', () => {
  assert.deepStrictEqual(M.words(sliding), [
    { text: 'Hel', join: true, start_ms: 0, end_ms: 300 },
    { text: 'lo', join: false, start_ms: 300, end_ms: 1200 },
    { text: 'you', join: false, start_ms: 1500, end_ms: 1800 }]);
  const tubes = M.tubes(sliding);
  assert.strictEqual(tubes.length, 3);
  assert.deepStrictEqual(tubes[1].points.map((p) => [p.ms, p.pitch]),
    [[300, 62], [600, 62], [600, 64], [900, 64], [900, 65], [1200, 65]]);
});

// every letter 10 px wide
const wide = (text) => text.length * 10;

test('each word stands under its note, hyphenated where it goes on', () => {
  const row = M.wordRow([sliding], 0.5, wide);
  assert.deepStrictEqual(row.map((w) => [w.text, w.x, w.size]), [['Hel-', 0, 1], ['lo', 150, 1], ['you', 750, 1]]);
  assert.deepStrictEqual([row[1].start_ms, row[1].end_ms], [300, 1200]);
});

test('no word of a quick phrase is lost or covers another', () => {
  const quick = (at) => phrase(at, at + 400, ['one', 'two', 'three', 'four'].map((t, i) => note(at + i * 100, at + i * 100 + 90, 60, t)));
  const row = M.wordRow([quick(0), quick(400), quick(2000)], 0.4, wide);
  assert.deepStrictEqual(row.map((w) => w.text).join(' '), 'one two three four one two three four one two three four');
  for (let i = 1; i < row.length; i++) {
    assert.ok(row[i].x >= row[i - 1].x + wide(row[i - 1].text) * row[i - 1].size, `${i} covers the one before`);
  }
  // with room again, they're back at their notes and full size
  assert.strictEqual(row[8].x, 800);
  assert.strictEqual(row[8].size, 1);
});

test('the pitch asked for is the note under way, none between notes or for speech', () => {
  assert.strictEqual(M.pitchAt([sliding], 100), 60);
  assert.strictEqual(M.pitchAt([sliding], 700), 64);
  assert.strictEqual(M.pitchAt([sliding], 1300), null);
  assert.strictEqual(M.pitchAt([sliding], 5000), null);
  assert.strictEqual(M.pitchAt([phrase(0, 500, [note(0, 500, 60, 'Hey', { spoken: true })])], 100), null);
});

test('a voice is shown in the octave of the note', () => {
  assert.strictEqual(M.fold(48, 60), 60);
  assert.strictEqual(M.fold(73, 60), 61);
  assert.strictEqual(M.fold(59, 60), 59);
  assert.strictEqual(M.fold(41, 60), 65);
});

test('the range covers the notes in sight and no others', () => {
  const list = [phrase(0, 500, [note(0, 500, 40)]), phrase(1000, 2000, [note(1000, 1200, 60), note(1200, 1400, 67)]),
                phrase(5000, 6000, [note(5000, 5500, 80)])];
  assert.deepStrictEqual(M.range(list, 900, 3000), { low: 60, high: 67 });
  assert.strictEqual(M.range(list, 2000, 3000), null);
  assert.deepStrictEqual(M.range(phrases, 0, 100), { low: 60, high: 60 });
});

// a second of a voice-like tone: a fundamental and weaker harmonics
function sing(hz, rate, harmonics = [1, 0.7, 0.5, 0.3], volume = 0.1) {
  return Float32Array.from({ length: rate }, (_, i) => volume *
    harmonics.reduce((sum, a, h) => sum + a * Math.sin(2 * Math.PI * hz * (h + 1) * i / rate), 0));
}
const last = (samples, rate) => new M.PitchDetector(rate).push(samples);

test('sung pitches are heard to a tenth of a semitone, at any rate a phone records at', () => {
  for (const rate of [44100, 48000, 16000]) {
    for (const midi of [40, 48, 57, 60, 64, 69, 76]) {
      const heard = last(sing(440 * 2 ** ((midi - 69) / 12), rate), rate);
      assert.ok(heard && heard.pitch !== null, `${midi} at ${rate} isn't heard`);
      near(heard.pitch, midi, 0.1);
    }
  }
});

test('a voice with a weak fundamental is not taken for its octave', () => {
  near(last(sing(220, 48000, [0.2, 1, 0.8, 0.5]), 48000).pitch, 57, 0.1);
});

test('silence and noise have no pitch', () => {
  assert.strictEqual(last(new Float32Array(48000), 48000).pitch, null);
  let seed = 1;
  const noise = Float32Array.from({ length: 48000 }, () => ((seed = seed * 48271 % 2147483647) / 2147483647 - 0.5) * 0.4);
  const heard = last(noise, 48000);
  assert.strictEqual(heard.pitch, null);
  assert.ok(heard.level > 0.01);
});
