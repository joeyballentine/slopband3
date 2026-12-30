// The singer's page (sing.html) apart from the screen, the microphone and the
// network: the song's clock, what to sing, and the pitch heard.
// tools/test_sing_model.js tests it.
"use strict";

var SingModel = (function () {
  // The device's time in ms, the same on the page and in its worker. Not
  // performance.timeOrigin + performance.now(): that stands still while a phone
  // sleeps, so a worker started later would be ahead of the page.
  const now = () => Date.now();

  // A clock this far out has jumped (a restart, a seek); nearer, it eases over
  const JUMP_MS = 150;
  const CLOCK_WINDOW_MS = 2000;
  const EASE = 0.1;

  // The song's time, from replies that each say where it was. A reply is as old
  // as its trip back, taken as half of the trip there and back, so the quickest
  // of the last few seconds is the one to go by.
  class SongClock {
    constructor() { this.reset(); }
    reset() {
      this.replies = [];
      this.offset = null;  // the song's time less this device's
      this.held = null;    // where it's paused
    }
    // songMs as the reply sent at sentAt and received at receivedAt has it
    update(songMs, sentAt, receivedAt, paused) {
      if (paused) {
        this.reset();
        this.held = songMs;
        return;
      }
      this.held = null;
      const trip = receivedAt - sentAt;
      const reply = {offset: songMs + trip / 2 - receivedAt, trip, at: receivedAt};
      if (this.offset !== null && Math.abs(reply.offset - this.offset) > JUMP_MS + trip / 2) {
        this.replies = [];
        this.offset = null;
      }
      this.replies = this.replies.filter((r) => receivedAt - r.at < CLOCK_WINDOW_MS);
      this.replies.push(reply);
      const best = this.replies.reduce((a, b) => b.trip < a.trip ? b : a);
      this.offset = this.offset === null ? best.offset : this.offset + (best.offset - this.offset) * EASE;
    }
    at(time) {
      if (this.held !== null) return this.held;
      return this.offset === null ? null : this.offset + time;
    }
  }

  // What a singer of `part` ("lead", "harm2", "harm3") sings of a song's `notes`
  // (/sing/notes), with `vocals` ("none", "lead", "harmonies") as the game has
  // it: {phrases}, or {problem}: "nobody" without vocals in the band, "solo"
  // for a harmony where only the lead counts, "missing" when the song hasn't it.
  function toSing(notes, part, vocals) {
    if (vocals === "none") return {problem: "nobody"};
    const of = (name) => notes.parts.find((p) => p.part === name);
    if (part !== "lead" && vocals === "lead") return {problem: "solo"};
    const found = part !== "lead" ? of(part)
                : vocals === "harmonies" ? of("harm1") || of("lead")
                : of("lead") || of("harm1");
    return found ? {phrases: found.phrases} : {problem: "missing"};
  }

  // the index of the phrase being sung at `ms`, else of the next to come;
  // phrases.length after the last
  function phraseAt(phrases, ms) {
    const at = phrases.findIndex((p) => ms < p.end_ms);
    return at < 0 ? phrases.length : at;
  }

  // a phrase's words, each to the end of the slides that carry it on
  function words(phrase) {
    const out = [];
    for (const n of phrase.notes) {
      if (n.slide && out.length) out[out.length - 1].end_ms = n.end_ms;
      else if (n.text) out.push({text: n.text, join: n.join, start_ms: n.start_ms, end_ms: n.end_ms});
    }
    return out;
  }

  // the phrase's notes as tubes: each a line through {ms, pitch}, which slides bend
  function tubes(phrase) {
    const out = [];
    for (const n of phrase.notes) {
      const points = [{ms: n.start_ms, pitch: n.pitch}, {ms: n.end_ms, pitch: n.pitch}];
      if (n.slide && out.length) out[out.length - 1].points.push(...points);
      else out.push({spoken: n.spoken, points});
    }
    return out;
  }

  // The words of all the phrases in one row, each under its note as the game has
  // them: {text, x, size, start_ms, end_ms}, x in px from the song's start.
  // `width(text)` is a text's at size 1. One that would run into the last is
  // moved along, and a phrase too quick for its words has them smaller.
  function wordRow(phrases, pxPerMs, width) {
    const SMALLEST = 0.6;
    const space = width(" ");
    const rows = phrases.map((p) => words(p).map((w) => {
      const text = w.join ? w.text + "-" : w.text;
      return {text, wide: width(text) + space, start_ms: w.start_ms, end_ms: w.end_ms};
    })).filter((row) => row.length);
    const out = [];
    let free = -Infinity;
    rows.forEach((row, i) => {
      const next = rows[i + 1];
      const room = next ? (next[0].start_ms - row[0].start_ms) * pxPerMs : Infinity;
      const size = Math.max(SMALLEST, Math.min(1, room / row.reduce((sum, w) => sum + w.wide, 0)));
      for (const w of row) {
        const x = Math.max(free, w.start_ms * pxPerMs);
        free = x + w.wide * size;
        out.push({text: w.text, x, size, start_ms: w.start_ms, end_ms: w.end_ms});
      }
    });
    return out;
  }

  // the pitch asked for at `ms`; null between notes and where it's spoken
  function pitchAt(phrases, ms) {
    const phrase = phrases[phraseAt(phrases, ms)];
    const note = phrase && phrase.notes.find((n) => n.start_ms <= ms && ms < n.end_ms);
    return note && !note.spoken ? note.pitch : null;
  }

  // `sung` in the octave nearest `target`: the game scores any octave
  function fold(sung, target) { return sung - 12 * Math.round((sung - target) / 12); }

  // the lowest and highest pitch from `from` to `to`; null without notes there
  function range(phrases, from, to) {
    let low = Infinity, high = -Infinity;
    for (const p of phrases) {
      for (const n of p.notes) {
        if (n.spoken || n.end_ms < from || n.start_ms > to) continue;
        low = Math.min(low, n.pitch);
        high = Math.max(high, n.pitch);
      }
    }
    return low <= high ? {low, high} : null;
  }

  // Pitch by YIN (de Cheveigne and Kawahara, 2002), on the voice brought down
  // to about 12 kHz
  const LOWEST_HZ = 70, HIGHEST_HZ = 1100;
  const WINDOW_S = 0.035;
  const HOP_S = 0.02;
  // how unlike itself a period later a sung note may be
  const APERIODIC = 0.25;
  const QUIET = 0.004;

  class PitchDetector {
    constructor(rate) {
      this.step = Math.max(1, Math.round(rate / 12000));
      this.rate = rate / this.step;
      this.window = Math.round(WINDOW_S * this.rate);
      this.longest = Math.ceil(this.rate / LOWEST_HZ);
      this.shortest = Math.floor(this.rate / HIGHEST_HZ);
      this.kept = new Float32Array(this.window + this.longest + 1);
      this.sum = 0;
      this.summed = 0;
      this.since = 0;
    }
    // Takes samples of -1 to 1. {pitch, level} every HOP_S, else null; pitch as
    // MIDI numbers it, null for silence and noise. It's of WINDOW_S ago at most.
    push(samples) {
      let heard = null;
      for (const s of samples) {
        this.sum += s;
        if (++this.summed < this.step) continue;
        this.kept.copyWithin(0, 1);
        this.kept[this.kept.length - 1] = this.sum / this.step;
        this.sum = this.summed = 0;
        if (++this.since < HOP_S * this.rate) continue;
        this.since = 0;
        heard = this.detect();
      }
      return heard;
    }
    detect() {
      const x = this.kept;
      let energy = 0;
      for (const s of x) energy += s * s;
      const level = Math.sqrt(energy / x.length);
      if (level < QUIET) return {pitch: null, level};
      const unlike = new Float32Array(this.longest + 2);
      let total = 0;
      let lag = 1;
      for (; lag <= this.longest; lag++) {
        let sum = 0;
        for (let i = 0; i < this.window; i++) {
          const d = x[i] - x[i + lag];
          sum += d * d;
        }
        total += sum;
        unlike[lag] = total > 0 ? sum * lag / total : 1;
      }
      // the first dip deep enough, at its bottom
      let best = 0;
      for (lag = this.shortest; lag < this.longest; lag++) {
        if (unlike[lag] < APERIODIC && unlike[lag] <= unlike[lag + 1]) { best = lag; break; }
      }
      if (!best) return {pitch: null, level};
      const a = unlike[best - 1], b = unlike[best], c = unlike[best + 1];
      const bend = a - 2 * b + c;
      const period = best + (bend > 0 ? (a - c) / (2 * bend) : 0);
      return {pitch: 69 + 12 * Math.log2(this.rate / period / 440), level};
    }
  }

  return {now, wordRow, SongClock, toSing, phraseAt, words, tubes, pitchAt, fold, range, PitchDetector};
})();

if (typeof module !== "undefined") module.exports = SingModel;
