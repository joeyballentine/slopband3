// The singer's page's microphone, away from the thread that draws. The page
// loads this file twice: as an audio worklet, which gathers samples, and as a
// worker, which sends them to band3 and finds their pitch.
"use strict";

if (typeof registerProcessor !== "undefined") {
  // 512 samples: 11 ms at 48 kHz
  const BLOCK = 512;
  registerProcessor("capture", class extends AudioWorkletProcessor {
    constructor() {
      super();
      this.block = new Int16Array(BLOCK);
      this.filled = 0;
      this.at = 0;
      this.out = null;
      this.port.onmessage = (e) => { this.out = e.data; };
    }
    process(inputs) {
      const channel = inputs[0][0];
      // none while the microphone is off; the count goes on, as time does
      const length = channel ? channel.length : 128;
      for (let i = 0; i < length; i++) {
        const s = channel ? Math.max(-1, Math.min(1, channel[i])) : 0;
        this.block[this.filled++] = Math.round(s * 32767);
        if (this.filled < BLOCK) continue;
        if (this.out) this.out.postMessage({at: this.at, samples: this.block}, [this.block.buffer]);
        this.at += BLOCK;
        this.block = new Int16Array(BLOCK);
        this.filled = 0;
      }
      return true;
    }
  });
} else {
  importScripts("/sing/model.js");

  // Requests waiting for their replies at once. Past this, samples gather and
  // go together, so a slow network gets fewer, larger ones.
  const MOST_WAITING = 4;
  // older samples than this are dropped: too late to be scored
  const MOST_PENDING_S = 0.15;
  const TIMEOUT_MS = 2000;
  const TELL_EVERY_MS = 50;
  // a pitch is of the middle of what the detector holds, and of its last block
  const PITCH_AGE_MS = 30;

  const now = () => performance.timeOrigin + performance.now();
  let session = null;  // {token, rate, latency}, once the page has joined
  let detector = null;
  let pending = [];
  let waiting = 0;
  let trips = [];
  let told = 0;

  // the time from the microphone to band3, in ms: what recording takes and half
  // a round trip. band3 adds the time samples wait for the rest of their block.
  function delay() {
    const trip = trips.length ? Math.min(...trips) : 0;
    return session.latency * 1000 + trip / 2;
  }

  async function send() {
    if (!session || !pending.length || waiting >= MOST_WAITING) return;
    const mine = session;
    const at = pending[0].at;
    const all = new Int16Array(pending.reduce((n, p) => n + p.samples.length, 0));
    for (const p of pending) all.set(p.samples, p.at - at);
    pending = [];
    waiting++;
    const sent = now();
    try {
      const reply = await fetch(`/sing/audio?token=${mine.token}&at=${at}&delay=${delay().toFixed(1)}`, {
        method: "POST", headers: {"Content-Type": "application/octet-stream"}, body: all,
        signal: AbortSignal.timeout(TIMEOUT_MS),
      });
      const state = await reply.json();
      const received = now();
      trips.push(received - sent);
      if (trips.length > 100) trips.shift();
      if (session === mine && (received - told > TELL_EVERY_MS || !state.ok)) {
        told = received;
        postMessage({state, sent, received});
      }
    } catch (e) {
      if (session === mine) postMessage({lost: true});
    }
    waiting--;
    send();
  }

  function take({at, samples}) {
    if (detector) {
      const heard = detector.push(Float32Array.from(samples, (s) => s / 32768));
      if (heard) postMessage({heard, at: now() - PITCH_AGE_MS - (session ? session.latency * 1000 : 0)});
    }
    if (!session) return;
    // positions run on without a gap within one request
    const last = pending[pending.length - 1];
    if (last && last.at + last.samples.length !== at) pending = [];
    pending.push({at, samples});
    while ((pending.length - 1) * samples.length > MOST_PENDING_S * session.rate) pending.shift();
    send();
  }

  onmessage = (e) => {
    if (e.data.port) {
      e.data.port.onmessage = (m) => take(m.data);
      detector = new SingModel.PitchDetector(e.data.rate);
    } else {
      session = e.data.session;
      pending = [];
      trips = [];
    }
  };
}
