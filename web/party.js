// What the party queue's pages share: asking band3 (POST /party/api, whose
// calls are src/Party/party_api.h's), drawing songs and who plays them, and
// the songs' search. Text from people and songs only ever goes in as text.
"use strict";

const $ = (id) => document.getElementById(id);
const PARTS = ["guitar", "bass", "drums", "keys", "vocals", "harm2", "harm3"];
const PART_NAMES = {guitar: "Guitar", bass: "Bass", drums: "Drums", keys: "Keys", vocals: "Vocals",
                    harm2: "Harmony 2", harm3: "Harmony 3"};
const TIERS = ["Warmup", "Apprentice", "Solid", "Moderate", "Challenging", "Nightmare", "Impossible"];
const DIFFICULTIES = ["easy", "medium", "hard", "expert"];
const capital = (text) => text ? text[0].toUpperCase() + text.slice(1) : "";
const singing = (part) => part === "vocals" || part.startsWith("harm");

function el(tag, className, text) {
  const e = document.createElement(tag);
  if (className) e.className = className;
  if (text !== undefined) e.textContent = text;
  return e;
}
function button(text, className, onclick) {
  const b = el("button", className, text);
  b.type = "button";
  b.onclick = onclick;
  return b;
}

// this phone's, kept if the browser lets it
const memory = {};
const kept = {
  get(key) {
    try { return localStorage.getItem("band3.party." + key) || memory[key] || ""; } catch (e) { return memory[key] || ""; }
  },
  set(key, value) {
    memory[key] = value;
    try { localStorage.setItem("band3.party." + key, value); } catch (e) {}
  },
};

function time(ms) {
  const s = Math.max(0, Math.round(ms / 1000));
  return Math.floor(s / 60) + ":" + String(s % 60).padStart(2, "0");
}

let toastTimer = 0;
function toast(text) {
  let t = $("toast");
  if (!t) {
    t = el("div");
    t.id = "toast";
    t.setAttribute("role", "status");
  }
  // over an open sheet, which is above everything else
  (document.querySelector("dialog[open]") || document.body).append(t);
  t.textContent = text;
  t.hidden = false;
  clearTimeout(toastTimer);
  toastTimer = setTimeout(() => { t.remove(); }, 4500);
}

// ---- band3

let state = null;
let onState = () => {};
let onOffline = () => {};
let misses = 0;
let asked = 0, shown = 0;  // an answer that comes late doesn't undo a newer one

async function ask(what, args) {
  const mine = ++asked;
  let reply;
  try {
    const response = await fetch("/party/api", {
      method: "POST", headers: {"Content-Type": "application/json"},
      body: JSON.stringify({...args, do: what, me: kept.get("me"), host: kept.get("host")}),
    });
    if (response.status === 404) throw new Error("off");
    reply = await response.json();
  } catch (e) {
    misses++;
    onOffline(misses, e.message === "off");
    return {ok: false, error: "Can't reach the game. Check that you're on the same Wi-Fi."};
  }
  if (misses) onOffline(0, false);
  misses = 0;
  if (mine > shown && reply.state) {
    shown = mine;
    state = reply.state;
    onState();
  }
  return reply;
}
// for a button: says why when it couldn't
async function act(what, args, done) {
  const reply = await ask(what, args);
  if (!reply.ok) toast(reply.error || "Something went wrong. Try again.");
  else if (done) toast(done);
  // what it did in the game shows a moment later
  if (reply.ok) setTimeout(() => ask("state"), 700);
  return reply.ok ? reply : null;
}
function follow() {
  const again = async () => {
    if (!document.hidden) await ask("state");
    setTimeout(again, 2000);
  };
  document.addEventListener("visibilitychange", () => { if (!document.hidden) ask("state"); });
  again();
}

// ---- sheets

function sheet(build) {
  const d = el("dialog");
  const close = () => d.close();
  d.onclose = () => { d.remove(); stopPreview(); };
  d.onclick = (e) => { if (e.target === d) close(); };
  build(d, close);
  document.body.append(d);
  d.showModal();
  return d;
}
function confirmSheet(title, text, yes, go, danger) {
  sheet((d, close) => {
    d.append(el("h2", "", title), el("p", "muted", text));
    const actions = el("div", "actions");
    actions.append(button(yes, danger ? "danger" : "", () => { close(); go(); }), button("Cancel", "plain", close));
    d.append(actions);
  });
}

// ---- instruments

// the game's own icons: [column, row] in a 4 by 4 sheet
const ICON_SHEET = "/game_asset/milo_texture?milo=ui/track/gen/track_shared.milo_xbox&name=rb3_icons.bmp";
const ICONS = {bass: [0, 0], guitar: [1, 0], drums: [2, 0], keys: [3, 0], vocals: [0, 2], harm2: [2, 2], harm3: [2, 2]};
function loadIcons() {
  const sheet = new Image();
  sheet.onload = () => document.documentElement.style.setProperty("--icons", 'url("' + ICON_SHEET + '")');
  // the game can be too busy to read it
  sheet.onerror = () => setTimeout(loadIcons, 3000);
  sheet.src = ICON_SHEET;
}
loadIcons();
function icon(part) {
  const i = el("span", "ico");
  i.setAttribute("aria-hidden", "true");
  const [column, row] = ICONS[part];
  i.style.backgroundPosition = column * 100 / 3 + "% " + row * 100 / 3 + "%";
  return i;
}

// ---- songs

function art(shortname) {
  const box = el("div", "art");
  const img = el("img");
  img.alt = "";
  img.loading = "lazy";
  const url = "/album_art?shortname=" + encodeURIComponent(shortname);
  // once more a little later: the game may only have been busy
  img.onerror = () => {
    img.onerror = () => img.remove();
    setTimeout(() => { img.src = url; }, 5000);
  };
  img.src = url;
  box.append(img);
  return box;
}
// ---- hearing a song

// one at a time: the song's clip, from /party/preview
const player = new Audio();
let hearing = null;  // {id, stop}; `loading` until it plays
// a moment of nothing. A phone only lets a page play sound from a press, and
// the clip isn't here yet then: playing this in its place lets it follow
const NOTHING = "data:audio/wav;base64,UklGRiYAAABXQVZFZm10IBAAAAABAAEAQB8AAIA+AAACABAAZGF0YQIAAAAAAA==";
player.onended = () => { if (hearing && !hearing.loading) stopPreview(); };

function stopPreview() {
  if (!hearing) return;
  hearing.stop.abort();
  hearing = null;
  player.pause();
  if (player.src.startsWith("blob:")) URL.revokeObjectURL(player.src);
  drawPreviews();
}
// `quiet` for one nobody pressed for: it only doesn't play
async function playPreview(id, quiet) {
  stopPreview();
  const mine = hearing = {id, stop: new AbortController(), loading: true};
  drawPreviews();
  player.src = NOTHING;
  player.play().catch(() => {});
  let error = "Couldn't play the preview. Try again.";
  try {
    const response = await fetch("/party/preview?shortname=" + encodeURIComponent(id), {signal: mine.stop.signal});
    if (response.status === 404) error = "This song has no preview.";
    if (response.status === 503) error = "The game is busy. Try the preview again in a moment.";
    if (!response.ok) throw new Error(response.status);
    const clip = await response.blob();
    if (hearing !== mine) return;
    player.src = URL.createObjectURL(clip);
    await player.play();
    mine.loading = false;
    drawPreviews();
  } catch (e) {
    if (hearing !== mine) return;  // stopped, or another song's now
    stopPreview();
    if (!quiet) toast(error);
  }
}
function drawPreview(b) {
  const on = hearing && hearing.id === b.dataset.hear;
  b.dataset.state = !on ? "off" : hearing.loading ? "loading" : "on";
  b.setAttribute("aria-label", (on ? "Stop the preview of " : "Preview ") + b.dataset.title);
  if (b.lastChild.className === "text") b.lastChild.textContent = !on ? "Preview" : hearing.loading ? "Loading…" : "Stop";
}
function drawPreviews() {
  document.querySelectorAll("[data-hear]").forEach(drawPreview);
}
// over a row's art, or with `text` a button of its own
function previewButton(id, title, text) {
  const b = button("", text ? "plain hear" : "hear over", () => {
    if (hearing && hearing.id === id) stopPreview();
    else playPreview(id);
  });
  b.dataset.hear = id;
  b.dataset.title = title;
  b.append(el("i"));
  if (text) b.append(el("span", "text"));
  drawPreview(b);
  return b;
}
document.addEventListener("visibilitychange", () => { if (document.hidden) stopPreview(); });
// another tab hides its stop button
document.addEventListener("click", (e) => { if (e.target.closest(".tabs button")) stopPreview(); });

function info(title, sub) {
  const i = el("div", "info");
  i.append(el("div", "title", title), el("div", "sub", sub));
  return i;
}
function meters(tiers) {
  const m = el("div", "meters");
  PARTS.forEach((part, i) => {
    if (part.startsWith("harm")) return;
    // one it hasn't got keeps its place, so the instruments line up down the list
    if (tiers[i] < 0) {
      const none = el("span", "meter none");
      none.append(icon(part));
      m.append(none);
      return;
    }
    const one = el("span", "meter");
    one.title = PART_NAMES[part] + ": " + TIERS[tiers[i]];
    one.setAttribute("role", "img");
    one.setAttribute("aria-label", one.title);
    const dots = el("span", tiers[i] === 6 ? "dots devil" : "dots");
    for (let n = 1; n <= 5; n++) dots.append(el("i", tiers[i] >= n ? "on" : ""));
    one.append(icon(part), dots);
    m.append(one);
  });
  return m;
}
// a taken or free part; `tag` "span" for one that can't be pressed
function chip(part, name, className, onclick, difficulty) {
  const c = el(onclick ? "button" : "span", "chip part " + (className || ""));
  if (onclick) {
    c.type = "button";
    c.onclick = onclick;
  }
  c.append(icon(part), el("span", "", PART_NAMES[part] + (difficulty ? " · " + difficulty : "")), el("b", "", name));
  return c;
}

// easy to expert; `pick` gets the one pressed
function difficultyPicker(now, pick) {
  const row = el("div", "levels");
  const all = DIFFICULTIES.map((d) => {
    const b = button(capital(d), "chip", () => {
      for (const o of all) o.setAttribute("aria-pressed", o === b);
      pick(d);
    });
    b.setAttribute("aria-pressed", d === now);
    return b;
  });
  row.append(...all);
  return row;
}

// how long until each song in the queue, in ms: what's left of this one, then
// each song and the minute between them
const BETWEEN = 60000;
function waits() {
  let at = 0;
  if (state.game.in_song) at = Math.max(0, state.game.length_ms - Math.max(0, state.game.position_ms)) + BETWEEN;
  return state.queue.map((e) => {
    const wait = at;
    at += (e.length_ms || 210000) + BETWEEN;
    return wait;
  });
}
function about(ms) {
  const minutes = Math.round(ms / 60000);
  if (minutes < 1) return "any moment";
  if (minutes < 60) return "about " + minutes + " min";
  return "about " + Math.floor(minutes / 60) + " h" + (minutes % 60 ? " " + (minutes % 60) + " min" : "");
}

// the songs already in the queue, or on the list in song list mode, and those played
const addedSongs = () => new Set(!state ? [] : (state.list_mode ? state.list : state.queue).map((e) => e.song));
const playedSongs = () => new Set(!state ? [] : (state.list_mode ? state.list.filter((e) => e.played) : state.history).map((e) => e.song));

let songs = [];
let songsVersion = 0;
async function loadSongs() {
  if (!state || !state.catalog || state.catalog === songsVersion) return false;
  const version = state.catalog;
  try {
    const reply = await (await fetch("/party/songs?v=" + version)).json();
    songsVersion = reply.version;
    songs = reply.songs.map(([id, title, artist, genre, year, length, tiers]) => ({
      id, title, artist, genre, year, length, tiers, find: plain(title + " " + artist),
    }));
    songs.sort((a, b) => byName(a.title, b.title));
    return true;
  } catch (e) {
    return false;
  }
}
function plain(text) {
  return text.normalize("NFD").replace(/[\u0300-\u036f]/g, "").toLowerCase().replace(/['’.,!?()"-]/g, " ").replace(/\s+/g, " ");
}
const sortKey = (title) => title.replace(/^(the|a|an) /i, "");

const byName = (a, b) => sortKey(a).localeCompare(sortKey(b));
const decadeOf = (song) => song.year ? Math.floor(song.year / 10) * 10 + "s" : "";

// what songs can be grouped by: a song's group, "" for none, and the groups' order
const GROUPS = {
  artist: {of: (s) => s.artist, order: byName, none: "No artist"},
  genre: {of: (s) => s.genre, order: byName, none: "No genre"},
  decade: {of: decadeOf, order: (a, b) => b.localeCompare(a), none: "No year"},
};
function groupSongs(found, by) {
  const {of, order, none} = GROUPS[by];
  const groups = new Map();
  for (const s of found) {
    const name = of(s), key = plain(name);  // packs differ on capitals
    if (!groups.has(key)) groups.set(key, {name, songs: []});
    groups.get(key).songs.push(s);
  }
  return [...groups.values()].sort((a, b) => !a.name - !b.name || order(a.name, b.name))
      .map((g) => ({name: g.name || none, songs: g.songs}));
}

function shuffled(from) {
  const all = [...from];
  for (let i = all.length - 1; i > 0; i--) {
    const j = Math.floor(Math.random() * (i + 1));
    [all[i], all[j]] = [all[j], all[i]];
  }
  return all;
}

// one of `from` at a time, each once before any comes again. `pick` opens a
// sheet for the one wanted; closing it without queueing the song comes back here
function randomSheet(from, pick) {
  let left = [], song;
  const next = () => {
    if (!left.length) left = shuffled(from).filter((s) => s !== song || from.length === 1);
    song = left.pop();
  };
  const open = () => sheet((d, close) => {
    const shown = el("div", "random"), actions = el("div", "actions");
    shown.setAttribute("aria-live", "polite");
    const draw = () => shown.replaceChildren(art(song.id), el("h2", "", song.title), el("p", "", song.artist),
        el("p", "muted", [song.genre, song.year || "", time(song.length * 1000)].filter(Boolean).join(" · ")), meters(song.tiers), previewButton(song.id, song.title, true));
    const another = button("Another song", "plain", () => { stopPreview(); next(); draw(); });
    another.disabled = from.length < 2;
    actions.append(button("Pick this song", "", () => {
      close();
      pick(song).addEventListener("close", () => {
        if (!addedSongs().has(song.id)) open();
      });
    }), another, button("Close", "plain", close));
    draw();
    d.append(shown, actions);
  });
  next();
  open();
}

// the search box, the filters and the songs, in `root`; `pick` gets the one
// pressed, and returns the sheet it opens
function songSearch(root, pick) {
  const PAGE = 60;
  const search = el("input", "grow");
  search.type = "search";
  search.placeholder = "Search songs or artists";
  search.setAttribute("aria-label", "Search songs or artists");
  search.autocomplete = "off";
  const select = (label, ...options) => {
    const s = el("select");
    s.setAttribute("aria-label", label);
    s.append(...options.map(([text, value]) => new Option(text, value)));
    return s;
  };
  const part = select("Instrument", ["Any part", ""]);
  const hardest = select("Maximum difficulty", ["Any difficulty", ""],
                         ...TIERS.slice(0, 6).map((name, i) => ["Up to " + name.toLowerCase(), i]));
  const genre = select("Genre", ["Any genre", ""]);
  const decade = select("Decade", ["Any decade", ""]);
  const group = select("Group by", ["No groups", ""], ["Group by artist", "artist"], ["Group by genre", "genre"],
                       ["Group by decade", "decade"]);
  const sort = select("Sort by", ["Sort by title", "title"], ["Sort by artist", "artist"], ["Newest first", "year"]);
  let found = [];
  const random = button("Random", "plain", () => {
    const fresh = found.filter((s) => !queued.has(s.id));
    if (fresh.length) randomSheet(fresh, pick);
    else toast(state.list_mode ? "All of these songs are on the list." : "All of these songs are in the queue.");
  });
  const count = el("div", "muted");
  count.setAttribute("role", "status");
  const list = el("div");

  const row = el("div", "row"), filters = el("div", "filters");
  row.append(search, random);
  filters.append(part, hardest, genre, decade, group, sort);
  root.replaceChildren(row, filters, count, list);

  let queued = new Set(), played = new Set();
  function songRow(s) {
    const li = el("li");
    const b = button("", "song pick", () => pick(s));
    const i = info(s.title, s.artist);
    i.append(meters(s.tiers));
    b.append(art(s.id), i, el("div", "end", queued.has(s.id) ? (state.list_mode ? "On the list" : "In the queue") : played.has(s.id) ? "Played" : time(s.length * 1000)));
    li.append(b, previewButton(s.id, s.title));
    return li;
  }
  // how many songs each list shows, by its group's name, to draw it again with
  let lengths = new Map();
  function songList(name, found) {
    const box = el("div"), ul = el("ul");
    const more = button("Show more", "plain more", () => show(ul.children.length + 100));
    const show = (n) => {
      lengths.set(name, n);
      ul.append(...found.slice(ul.children.length, n).map(songRow));
      more.hidden = found.length <= n;
    };
    box.append(ul, more);
    show(lengths.get(name) || PAGE);
    return box;
  }
  function songGroup({name, songs}, open) {
    const box = el("section");
    const head = button("", "group", () => set(head.getAttribute("aria-expanded") === "false"));
    head.append(el("span", "", name), el("span", "end", songCount(songs.length)));
    const set = (on) => {
      head.setAttribute("aria-expanded", on);
      if (on) box.append(songList(name, songs));
      else {
        lengths.set(name, 0);
        if (head.nextSibling) head.nextSibling.remove();
      }
    };
    box.append(head);
    set(open);
    return box;
  }
  const songCount = (n) => n.toLocaleString() + (n === 1 ? " song" : " songs");

  function draw() {
    const words = plain(search.value).split(" ").filter(Boolean);
    const cap = hardest.value === "" ? 6 : Number(hardest.value);
    const at = PARTS.indexOf(part.value);
    hardest.disabled = at < 0;
    found = songs.filter((s) => words.every((w) => s.find.includes(w)) &&
                                (at < 0 || (s.tiers[at] >= 0 && s.tiers[at] <= cap)) &&
                                (!genre.value || s.genre === genre.value) &&
                                (!decade.value || decadeOf(s) === decade.value));
    if (sort.value === "artist") found.sort((a, b) => byName(a.artist, b.artist));
    if (sort.value === "year") found.sort((a, b) => b.year - a.year);
    queued = addedSongs();
    played = playedSongs();
    random.disabled = !found.length;
    count.textContent = songs.length ? songCount(found.length) : "Loading songs…";
    if (!group.value) {
      list.replaceChildren(songList("", found));
      return;
    }
    // closed, unless there are few enough songs to show them all
    const few = found.length <= PAGE;
    list.replaceChildren(...groupSongs(found, group.value).map((g) => songGroup(g, lengths.has(g.name) ? lengths.get(g.name) > 0 : few)));
  }
  function fill(from, options) {
    const had = from.value;
    from.replaceChildren(from.options[0], ...options.map(([text, value]) => new Option(text, value)));
    from.value = options.some(([, value]) => value === had) ? had : "";
  }
  let drawn = "";
  const restart = () => { lengths = new Map(); draw(); };
  search.oninput = restart;
  for (const s of filters.children) s.onchange = restart;
  return {
    // when the songs, the rules or the queue have changed
    update() {
      const now = JSON.stringify([songsVersion, state.rules.parts, state.list_mode, [...addedSongs()], [...playedSongs()]]);
      if (now === drawn) return;
      drawn = now;
      fill(part, state.rules.parts.filter((p) => !p.startsWith("harm")).map((p) => ["With " + p, p]));
      const has = (of) => [...new Set(songs.map(of).filter(Boolean))];
      fill(genre, has((s) => s.genre).sort(byName).map((g) => [g, g]));
      fill(decade, has(decadeOf).sort().reverse().map((d) => [d, d]));
      draw();
    },
    search,
  };
}

// chips to choose what someone plays on `tiers`' song: an instrument, a vocal
// part, or one of each. `chosen` is a Set it keeps up to date.
function partPicker(tiers, chosen, there, changed) {
  const chips = el("div", "chips"), all = [];
  PARTS.forEach((part, i) => {
    if (tiers[i] < 0 || !there.includes(part)) return;
    const c = chip(part, TIERS[tiers[i]], "", () => {
      if (chosen.has(part)) chosen.delete(part);
      else {
        for (const other of [...chosen]) if (singing(other) === singing(part)) chosen.delete(other);
        chosen.add(part);
      }
      for (const [p, e] of all) e.setAttribute("aria-pressed", chosen.has(p));
      if (changed) changed();
    });
    c.setAttribute("aria-pressed", chosen.has(part));
    all.push([part, c]);
    chips.append(c);
  });
  return chips;
}
