// The toolbar popup: fdl's downloads at a glance, one click to open a finished one.
// It paints from a small cache first (title, thumbnail, progress, status), then asks the engine.
const api = globalThis.browser ?? globalThis.chrome;
const $ = (id) => document.getElementById(id);

// ---- small helpers ------------------------------------------------------------------------

const ICON = {
  download: '<path d="M12 4v11M7 10.5l5 5 5-5M5 19.5h14"/>',
  play: '<path d="M8 5l11 7-11 7z" fill="currentColor"/>',
  pause: '<rect x="6.5" y="5" width="3.8" height="14" rx="1.2" fill="currentColor"/><rect x="13.7" y="5" width="3.8" height="14" rx="1.2" fill="currentColor"/>',
  folder: '<path d="M3 7v11a1.5 1.5 0 0 0 1.5 1.5h15A1.5 1.5 0 0 0 21 18V9.5A1.5 1.5 0 0 0 19.5 8H11L9 5H4.5A1.5 1.5 0 0 0 3 6.5z"/>',
  x: '<path d="M6 6l12 12M18 6L6 18"/>',
  check: '<path d="M5 12.5l5 5L19 7"/>',
  alert: '<path d="M12 5.5v8"/><circle cx="12" cy="18" r="1.2" fill="currentColor"/>',
  clock: '<circle cx="12" cy="12" r="8.5"/><path d="M12 7v5l3.5 2"/>',
  bolt: '<path d="M13 3L5 13.5h6L10 21l8-10.5h-6z"/>',
  magnet: '<path d="M6 4v9a6 6 0 0 0 12 0V4h-4v9a2 2 0 0 1-4 0V4zM6 8h4M14 8h4"/>',
  film: '<rect x="3.5" y="5" width="17" height="14" rx="2.5"/><path d="M10 9.5l5 2.5-5 2.5z" fill="currentColor"/>',
  alert: '<path d="M12 3.5L2.8 19.5h18.4z"/><path d="M12 10v4.2"/><circle cx="12" cy="17" r=".6" fill="currentColor"/>',
  retry: '<path d="M4 12a8 8 0 1 0 2.6-5.9"/><path d="M4 4v4.5h4.5"/>',
  window: '<rect x="3.5" y="5" width="17" height="14" rx="2.5"/><path d="M3.5 9.5h17"/>',
};
const svg = (name) => `<svg viewBox="0 0 24 24" aria-hidden="true">${ICON[name]}</svg>`;

function human(n) {
  if (!(n >= 0)) return "?";
  const u = ["B", "KiB", "MiB", "GiB", "TiB"];
  let i = 0;
  while (n >= 1024 && i < u.length - 1) { n /= 1024; i++; }
  return `${n.toFixed(i && n < 100 ? 1 : 0)} ${u[i]}`;
}

// Calm durations: seconds only while short, then minutes, never a ticking "3 min 17 s".
function duration(sec) {
  if (!(sec >= 0)) return "";
  if (sec < 60) return `${Math.max(1, Math.round(sec / 5) * 5)} s left`;
  if (sec < 5400) return `${Math.round(sec / 60)} min left`;
  return `${Math.floor(sec / 3600)} h ${Math.round((sec % 3600) / 60)} min left`;
}

const KINDS = [
  [/\.(mp4|mkv|webm|avi|mov|m4v|flv|wmv|ts|mpg|mpeg)$/i, "#8b5cf6"],
  [/\.(mp3|m4a|flac|ogg|opus|wav|aac|wma)$/i, "#ec4899"],
  [/\.(zip|rar|7z|tar|gz|xz|bz2|zst|iso|tgz)$/i, "#f59e0b"],
  [/\.(pdf|docx?|xlsx?|pptx?|odt|ods|txt|epub)$/i, "#3b82f6"],
  [/\.(exe|msi|dmg|pkg|deb|rpm|appimage|apk|sh)$/i, "#10b981"],
];
function kindOf(name) {
  const ext = (name.match(/\.([A-Za-z0-9]{1,5})$/) || [])[1];
  const color = (KINDS.find(([re]) => re.test(name)) || [null, "#64748b"])[1];
  return { label: (ext || "file").slice(0, 4).toUpperCase(), color };
}

const RUNNING = ["queued", "probing", "downloading", "extracting"];

// What the list shows for one download, from what the engine (or the cache) knows.
function normalize(d) {
  const done = d.state === "completed";
  const progress = d.size > 0 ? Math.min(1, d.downloaded / d.size) : done ? 1 : 0;
  return { id: d.id, name: d.name || "…", state: d.state, progress, thumb: d.thumb || "", kind: d.kind || "file",
           path: d.path || "", error: d.error || "", size: d.size, speed: d.speed || 0, eta: d.eta, finished: d.finishedAt || 0, restart: !!d.restart, dead: !!d.dead };
}

function metaText(d) {
  switch (d.state) {
    case "downloading": return [d.speed > 0 ? `${human(d.speed)}/s` : "", duration(d.eta)].filter(Boolean).join(" · ");
    case "queued": return "Waiting";
    case "probing": return "Connecting…";
    case "extracting": return "Finishing…";
    case "paused": return "Paused";
    case "failed": return d.error || "Failed";
    case "completed": return d.size > 0 ? `Done · ${human(d.size)}` : "Done";
    default: return d.state;
  }
}

// ---- the list -----------------------------------------------------------------------------

let lastGood = [];
const rows = new Map(); // id -> { li, fields } (rows are updated in place, never rebuilt: no flicker)
let tab = "dl";

function button(icon, title, fn, cls = "") {
  const b = document.createElement("button");
  b.innerHTML = svg(icon);
  b.title = title;
  b.setAttribute("aria-label", title);
  if (cls) b.className = cls;
  b.addEventListener("click", (e) => { e.stopPropagation(); fn(); });
  return b;
}

// Buttons answer at once: the row changes before the engine confirms (the next refresh
// corrects it if the engine disagreed).
const NEXT = { pause: "paused", resume: "queued", restart: "queued" };
function control(action, id, folder = false, deleteFiles = false) {
  if (action === "remove") lastGood = lastGood.filter((d) => d.id !== id);
  else if (NEXT[action]) lastGood = lastGood.map((d) => (d.id === id ? { ...d, state: NEXT[action], speed: 0, error: "" } : d));
  if (action === "remove" || NEXT[action]) render(lastGood, 0);
  const sent = api.runtime.sendMessage({ type: "control", action, id, folder, deleteFiles }).catch(() => {});
  return action === "open" || action === "show" ? sent : sent.then(refresh);
}

// Retry a failed download. When the partial data is unusable, starting over deletes it, so ask.
function retry(d) {
  const status = $("status");
  if (d.dead) { status.className = "err"; status.textContent = d.error; return; }
  if (d.restart && !confirm(`${d.error}\n\nStart over? This deletes what was downloaded so far and downloads it again from the beginning.`)) return;
  control(d.restart ? "restart" : "resume", d.id);
}

// Brings fdl's window up (starting it if needed). The popup stays until the window is there.
async function openApp(id) {
  const status = $("status");
  status.className = "";
  status.textContent = "Opening fdl…";
  const r = await api.runtime.sendMessage({ type: "control", action: "show", id }).catch((e) => ({ ok: false, error: String(e.message || e) }));
  if (r && r.ok) window.close();
  else { status.className = "err"; status.textContent = (r && r.error) || "fdl could not be reached"; }
}

function buildRow(d) {
  const li = document.createElement("li");
  li.className = "item";
  const tile = document.createElement("div");
  tile.className = "tile";
  const body = document.createElement("div");
  body.className = "body";
  const title = document.createElement("div");
  title.className = "title";
  const meta = document.createElement("div");
  meta.className = "meta";
  body.append(title, meta);
  const side = document.createElement("div");
  side.className = "side";
  const pct = document.createElement("span");
  pct.className = "pct";
  const actions = document.createElement("div");
  actions.className = "actions";
  side.append(pct, actions);
  const bar = document.createElement("div");
  bar.className = "bar";
  const fill = document.createElement("i");
  bar.append(fill);
  li.append(tile, body, side, bar);
  // Anywhere on the row: a finished download shows in the file manager; one in progress
  // opens fdl's window on it; a failed one opens the window to see why.
  li.addEventListener("click", () => {
    const r = rows.get(d.id);
    if (!r) return;
    if (r.last.state === "completed") control("open", d.id, true);  // the file manager, file selected
    else openApp(d.id);
  });
  return { li, tile, title, pct, bar, fill, meta, actions, last: {}, base: null, shown: 0 };
}

// Progress is drawn from what the engine last said plus how fast it was going, 10 times a
// second, so the bar glides; the text with speed and time left changes only when the engine
// reports (once a second), which keeps it readable.
function glide(r, now) {
  const b = r.base;
  if (!b || b.state !== "downloading" || !(b.size > 0)) return;
  const est = Math.min(b.size * 0.995, b.downloaded + b.speed * (now - b.at) / 1000);
  r.shown = Math.max(r.shown, est / b.size);  // never steps back between two reports
  r.fill.style.width = `${(r.shown * 100).toFixed(1)}%`;
  r.pct.textContent = `${Math.floor(r.shown * 100)}%`;
}

function paintRow(r, d, raw) {
  const l = r.last;
  const running = RUNNING.includes(d.state);
  const done = d.state === "completed";
  const failed = d.state === "failed";
  r.li.classList.toggle("done", done);
  r.li.classList.toggle("failed", failed);
  if (l.name !== d.name || l.thumb !== d.thumb || l.failed !== failed) {
    r.title.textContent = d.name;
    r.title.title = d.name;
    const k = kindOf(d.name);
    const st = r.tile.style;
    st.backgroundImage = !failed && d.thumb ? `url("${d.thumb.replace(/"/g, "%22")}")` : "";
    st.backgroundColor = failed ? "" : d.kind === "torrent" ? "#6d5dfc" : k.color;
    if (failed) r.tile.innerHTML = svg("alert");
    else if (d.thumb) r.tile.textContent = "";
    else if (d.kind === "video") r.tile.innerHTML = svg("film");
    else if (d.kind === "torrent") r.tile.textContent = "TOR";
    else r.tile.textContent = k.label;
  }
  const text = metaText(d);
  if (l.meta !== text) { r.meta.textContent = text; r.meta.title = text; }
  r.meta.classList.toggle("fail", failed);
  r.bar.hidden = done || failed;
  r.bar.classList.toggle("wait", d.state === "paused" || d.state === "queued");
  r.base = { state: d.state, downloaded: raw.downloaded || 0, size: d.size, speed: d.speed, at: performance.now() };
  if (l.state !== d.state) r.shown = 0;
  r.shown = d.state === "downloading" ? Math.max(r.shown, d.progress) : d.progress;
  r.fill.style.width = `${(r.shown * 100).toFixed(1)}%`;
  r.pct.className = "pct" + (done ? " ok" : "");
  r.pct.textContent = done ? "✓" : failed ? "" : running || d.state === "paused" ? `${Math.floor(r.shown * 100)}%` : "";
  if (l.state !== d.state) {
    r.actions.replaceChildren();
    if (failed) r.actions.append(button("retry", d.dead ? "Can't be retried" : d.restart ? "Start over" : "Try again", () => retry(d), "retry"));
    if (running && d.state !== "extracting") r.actions.append(button("pause", "Pause", () => control("pause", d.id)));
    if (d.state === "paused") r.actions.append(button("play", "Resume", () => control("resume", d.id)));
    if (done) r.actions.append(button("folder", "Show in folder", () => control("open", d.id, true)));
    // Cancel throws the partial download away; on a finished one the x only clears the entry.
    if (done || failed) r.actions.append(button("x", "Remove from the list", () => control("remove", d.id)));
    else r.actions.append(button("x", "Cancel and delete the partial download", () => control("remove", d.id, false, true)));
  }
  r.last = { name: d.name, thumb: d.thumb, failed, meta: text, state: d.state };
}

// In progress first, by how far along they are; then finished ones, newest first.
function order(items) {
  const active = (d) => d.state !== "completed";
  return items.slice().sort((a, b) => {
    if (active(a) !== active(b)) return active(a) ? -1 : 1;
    if (active(a)) return b.progress - a.progress || b.id - a.id;
    return b.finished - a.finished || b.id - a.id;
  });
}

function fill(list, items, downloads, seen) {
  let previous = null;
  for (const d of items) {
    seen.add(d.id);
    let r = rows.get(d.id);
    if (!r) { r = buildRow(d); rows.set(d.id, r); }
    paintRow(r, d, downloads.find((x) => x.id === d.id) || {});
    // Keep the order without touching rows that are already in place.
    const want = previous ? previous.nextSibling : list.firstChild;
    if (r.li !== want) list.insertBefore(r.li, want);
    previous = r.li;
  }
}

function render(downloads, speed) {
  const all = downloads.map(normalize);
  const ok = order(all.filter((d) => d.state !== "failed")).slice(0, 30);
  const bad = all.filter((d) => d.state === "failed").sort((a, b) => b.id - a.id);
  const seen = new Set();
  fill($("dl"), ok, downloads, seen);
  fill($("failed"), bad, downloads, seen);
  for (const [id, r] of rows) if (!seen.has(id)) { r.li.remove(); rows.delete(id); }
  if (!bad.length && tab === "failed") showTab("dl");
  $("tab-fail").hidden = !bad.length;
  $("fail-n").textContent = String(bad.length);
  const shown = tab === "failed" ? bad : ok;
  $("empty").hidden = shown.length > 0;
  $("empty").textContent = "Nothing yet. Click a download link and fdl takes it from there.";
  $("clear").hidden = tab !== "dl" || !ok.some((d) => d.state === "completed");
  const active = all.filter((d) => d.state === "downloading").length;
  $("total").textContent = active ? `Downloading · ${active} · ${human(speed)}/s` : "Downloads";
}

function showTab(name) {
  tab = name;
  $("dl").hidden = name !== "dl";
  $("failed").hidden = name !== "failed";
  $("tab-dl").setAttribute("aria-selected", String(name === "dl"));
  $("tab-fail").setAttribute("aria-selected", String(name === "failed"));
  render(lastGood, 0);
}

setInterval(() => { const now = performance.now(); for (const r of rows.values()) glide(r, now); }, 100);

// ---- talking to the engine (with a cache for the first paint) ----------------------------------

function setEngine(on) {
  const e = $("engine");
  e.className = "dot " + (on ? "on" : "off");
  e.title = on ? "fdl's engine is running" : "fdl's engine starts by itself when you download something.";
}

async function refresh() {
  const r = await api.runtime.sendMessage({ type: "status" }).catch(() => null);
  if (!r || !r.ok) {
    setEngine(false);
    return; // the cached list stays on screen
  }
  setEngine(true);
  lastGood = r.downloads;
  render(r.downloads, r.speed);
  // Minimal state for the next first paint: title, thumbnail, progress, status.
  const cache = r.downloads.slice(0, 30).map((d) => ({ id: d.id, name: d.name, state: d.state, size: d.size, downloaded: d.downloaded,
                                                        thumb: d.thumb, kind: d.kind, path: d.path, error: d.error, finishedAt: d.finishedAt, restart: d.restart, dead: d.dead }));
  api.storage.local.set({ fdlCache: cache }).catch(() => {});
}

// ---- start ---------------------------------------------------------------------------------

function setTool(btn, icon, on, title) {
  btn.innerHTML = svg(icon);
  btn.setAttribute("aria-pressed", String(on));
  btn.title = title;
}

(async () => {
  $("logo").innerHTML = svg("download");
  $("open-app").innerHTML = svg("window");
  $("open-app").title = "Open the fdl window";
  $("open-app").addEventListener("click", () => openApp());
  $("fail-ico").innerHTML = svg("alert");
  $("tab-dl").addEventListener("click", () => showTab("dl"));
  $("tab-fail").addEventListener("click", () => showTab("failed"));
  $("clear").addEventListener("click", async () => {
    for (const d of lastGood.filter((x) => x.state === "completed")) await api.runtime.sendMessage({ type: "control", action: "remove", id: d.id }).catch(() => {});
    refresh();
  });

  // First paint: the last known list, before anything is asked of the engine.
  api.storage.local.get("fdlCache").then((s) => { if (Array.isArray(s.fdlCache) && !lastGood.length) render(s.fdlCache, 0); }).catch(() => {});
  refresh();
  setInterval(refresh, 1000);

  const status = $("status");
  const say = (text, err = false) => { status.textContent = text; status.className = err ? "err" : ""; };
  const [tab] = await api.tabs.query({ active: true, currentWindow: true });

  // A playlist page (or a video inside one): one click lists its videos in fdl.
  if (/^https?:\/\/([a-z]+\.)?youtube\.com\/(playlist|watch)\?/i.test(tab?.url || "") && /[?&]list=/.test(tab.url)) {
    const pl = $("playlist");
    $("pl-ico").innerHTML = svg("film");
    pl.hidden = false;
    pl.addEventListener("click", async () => {
      pl.disabled = true;
      const r = await api.runtime.sendMessage({ type: "playlist", url: tab.url }).catch((e) => ({ ok: false, error: String(e.message || e) }));
      if (r.ok) window.close();
      else { say(r.error || "fdl could not be reached", true); pl.disabled = false; }
    });
  }

  const state = await api.runtime.sendMessage({ type: "getMedia", tabId: tab.id }).catch(() => ({ media: [], intercept: true }));

  // Three little switches: take over browser downloads, smart mode, the button on videos.
  let intercept = !!state.intercept;
  const tIntercept = $("t-intercept");
  const paintIntercept = () => setTool(tIntercept, "magnet", intercept, intercept ? "Taking over browser downloads (click to stop)" : "Browser downloads stay in the browser (click to let fdl take over)");
  paintIntercept();
  tIntercept.addEventListener("click", () => {
    intercept = !intercept;
    paintIntercept();
    api.runtime.sendMessage({ type: "setIntercept", value: intercept });
  });

  let smart = false;
  const tSmart = $("t-smart");
  const paintSmart = () => setTool(tSmart, "bolt", smart, smart ? "Smart downloads on: repeats how you downloaded before (click to turn off)" : "Smart downloads off: fdl asks each time (click to turn on)");
  const s = await api.runtime.sendMessage({ type: "getSmart" }).catch(() => ({ ok: false }));
  if (s.ok) smart = s.value;
  else tSmart.disabled = true; // the engine isn't running yet
  paintSmart();
  tSmart.addEventListener("click", async () => {
    smart = !smart;
    paintSmart();
    const r = await api.runtime.sendMessage({ type: "setSmart", value: smart });
    if (r.ok) { smart = r.value; paintSmart(); } else { smart = !smart; paintSmart(); say(r.error, true); }
  });

  const tSite = $("t-site");
  let showBtn = !(await api.storage.local.get("fdlButtonOff")).fdlButtonOff;
  const paintSite = () => setTool(tSite, "film", showBtn, showBtn ? "The download button shows on videos (click to hide it everywhere)" : "The download button is hidden everywhere (click to show it)");
  paintSite();
  tSite.addEventListener("click", async () => {
    showBtn = !showBtn;
    await api.storage.local.set({ fdlButtonOff: !showBtn });
    paintSite();
  });

  // Media files the page loaded: tucked away until asked for.
  if (state.media && state.media.length) {
    $("page-media").hidden = false;
    $("media-count").textContent = String(state.media.length);
    const ul = $("media");
    for (const m of state.media) {
      const li = document.createElement("li");
      const name = document.createElement("span");
      let label = m.url;
      try { label = decodeURIComponent(new URL(m.url).pathname.split("/").pop() || m.url); } catch { /* keep the address */ }
      name.textContent = label;
      name.title = m.url;
      const meta = document.createElement("small");
      meta.textContent = `${m.type} · ${human(m.size)}`;
      const btn = document.createElement("button");
      btn.textContent = "Download";
      btn.addEventListener("click", async () => {
        const r = await api.runtime.sendMessage({ type: "download", url: m.url, referrer: tab.url });
        btn.textContent = r.ok ? "Sent" : "Failed";
        if (!r.ok) btn.title = r.error;
        else refresh();
      });
      li.append(name, meta, btn);
      ul.append(li);
    }
  }
})();
