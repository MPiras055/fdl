// fdl browser integration (Chrome + Firefox, Manifest V3).
const api = globalThis.browser ?? globalThis.chrome;
const HOST = "com.fdl.host";

const settings = { intercept: true, minSize: 0 };
api.storage.local.get(settings).then((s) => Object.assign(settings, s));
api.storage.onChanged.addListener((changes) => {
  for (const [k, v] of Object.entries(changes)) settings[k] = v.newValue;
});

// ---- native host --------------------------------------------------------------------

async function cookiesFor(url) {
  try {
    const list = await api.cookies.getAll({ url });
    return list.map((c) => `${c.name}=${c.value}`).join("; ");
  } catch {
    return "";
  }
}

// Long-lived connections to the native host. `sendNativeMessage` starts a new host process
// for every message, which (through the Flatpak wrapper) costs a noticeable fraction of a
// second each time: that was the lag between a click and "Sent to fdl", and in the popup.
// The host answers one message at a time, in order, so a connection carries one request at
// a time; `call` takes an idle connection or opens another, so slow requests (a format
// lookup takes seconds) never hold up quick ones.
class Channel {
  constructor() { this.port = null; this.pending = null; }
  call(msg, timeout) {
    return new Promise((resolve, reject) => {
      const fail = (err) => {
        const p = this.pending; this.pending = null;
        const port = this.port; this.port = null;
        try { port && port.disconnect(); } catch { /* already gone */ }
        if (p) { clearTimeout(p.timer); p.reject(err); }
      };
      try {
        if (!this.port) {
          const port = api.runtime.connectNative(HOST);
          port.onMessage.addListener((reply) => {
            const p = this.pending; this.pending = null;
            if (p) { clearTimeout(p.timer); p.resolve(reply); }
          });
          port.onDisconnect.addListener(() => {
            if (this.port === port) fail(new Error((api.runtime.lastError && api.runtime.lastError.message) || "native host closed"));
          });
          this.port = port;
        }
        const timer = setTimeout(() => fail(new Error("no reply from fdl")), timeout);
        this.pending = { resolve, reject, timer };
        this.port.postMessage(msg);
      } catch (e) {
        fail(e);
      }
    });
  }
}
const channels = [];
function native(msg, timeout = 10000) {
  let ch = channels.find((c) => !c.pending);
  if (!ch) { ch = new Channel(); channels.push(ch); }
  return ch.call(msg, timeout);
}
// Falls back to a one-shot host process if a connection can't be made at all.
const quick = (msg, timeout) => native(msg, timeout).catch((e) => (/no reply/.test(String(e.message)) ? Promise.reject(e) : api.runtime.sendNativeMessage(HOST, msg)));

// handler "media": `url` is a web page with a streaming player (YouTube etc.). fdl asks
// yt-dlp for the stream URLs of the chosen `format` and downloads/merges them itself.
// The extension never asks for a quality or tracks: fdl decides (by itself when its smart mode
// knows what you want, else in its own dialog). `pageUrl`: the page the video is on.
async function sendToFdl(url, { referrer = "", fileName = "", handler = "", format = "", title = "", cookies = null, pageUrl = "" } = {}) {
  const reply = await quick({
    type: "add",
    url,
    referrer,
    fileName,
    handler,
    format,
    title,
    cookies: cookies ?? (await cookiesFor(url)),
    userAgent: navigator.userAgent,
    pageUrl,
    source: "browser",  // a click: fdl needn't ask (smart downloads)
  }, 20000);  // the host may have to start the app first
  if (!reply || !reply.ok) throw new Error((reply && reply.error) || "fdl did not accept the download");
  setTimeout(() => watchDownloads(true), 500);  // the toolbar icon follows it from here
}

// ---- the toolbar icon -----------------------------------------------------------------
// Idle: fdl's round logo. While something downloads: a circle that fills clockwise with the
// progress of the fastest active download, like the browser's own download icon. It is drawn
// here (no image files) at each size the toolbar asks for. While downloads run, fdl is asked
// for their state every 2 s; when none run the polling stops (an alarm looks again each minute
// for downloads started elsewhere, e.g. from the fdl window).
const ACCENT = "#3f7cf0";

function canvasOf(size) {
  return typeof OffscreenCanvas !== "undefined" ? new OffscreenCanvas(size, size) : Object.assign(document.createElement("canvas"), { width: size, height: size });
}

// progress: null = idle logo, else 0..1.
function renderIcon(size, progress) {
  const g = canvasOf(size).getContext("2d");
  const c = size / 2;
  g.clearRect(0, 0, size, size);
  if (progress == null) {
    g.fillStyle = ACCENT;
    g.beginPath(); g.arc(c, c, c - size * 0.04, 0, Math.PI * 2); g.fill();
    g.strokeStyle = "#fff"; g.lineWidth = size * 0.11; g.lineCap = "round"; g.lineJoin = "round";
    g.beginPath();
    g.moveTo(c, size * 0.24); g.lineTo(c, size * 0.64);
    g.moveTo(size * 0.32, size * 0.50); g.lineTo(c, size * 0.67); g.lineTo(size * 0.68, size * 0.50);
    g.moveTo(size * 0.28, size * 0.78); g.lineTo(size * 0.72, size * 0.78);
    g.stroke();
  } else {
    const r = c - size * 0.06;
    g.fillStyle = "rgba(120, 130, 150, .45)";           // the empty part
    g.beginPath(); g.arc(c, c, r, 0, Math.PI * 2); g.fill();
    g.fillStyle = ACCENT;                               // the filled part, clockwise from 12 o'clock
    g.beginPath(); g.moveTo(c, c);
    g.arc(c, c, r, -Math.PI / 2, -Math.PI / 2 + Math.PI * 2 * Math.max(0.04, Math.min(1, progress)));
    g.closePath(); g.fill();
    g.strokeStyle = "#fff"; g.lineWidth = Math.max(1, size * 0.07);
    g.beginPath(); g.arc(c, c, r, 0, Math.PI * 2); g.stroke();
  }
  return g.getImageData(0, 0, size, size);
}

let shownIcon = "";
async function setToolbarIcon(progress, title) {
  const key = progress == null ? "idle" : `p${Math.round(progress * 50)}`;  // a new image every 2 %
  if (key !== shownIcon) {
    shownIcon = key;
    try {
      await api.action.setIcon({ imageData: { 16: renderIcon(16, progress), 32: renderIcon(32, progress), 48: renderIcon(48, progress) } });
    } catch (e) {
      console.debug("fdl: setIcon", e);
    }
  }
  api.action.setTitle({ title }).catch(() => {});
}

// One look at fdl's downloads. True while any is running.
async function updateToolbarIcon() {
  const reply = await quick({ type: "status" }).catch(() => null);
  const list = reply && reply.ok ? reply.downloads : [];
  const running = list.filter((d) => d.state === "downloading");
  const busy = list.some((d) => ["downloading", "probing", "queued", "extracting"].includes(d.state));
  if (!busy) {
    await setToolbarIcon(null, "fdl");
    return false;
  }
  const fastest = running.sort((a, b) => b.speed - a.speed)[0];
  const progress = fastest && fastest.size > 0 ? Math.min(1, fastest.downloaded / fastest.size) : 0;
  const pct = Math.floor(progress * 100);
  await setToolbarIcon(progress, running.length ? `fdl: ${running.length} downloading, fastest at ${pct}%` : "fdl: starting");
  return true;
}

// `grace`: keep looking for a while even if nothing is running yet (right after handing a
// download over, the engine may still be starting).
let polling = false, graceUntil = 0;
async function watchDownloads(grace = false) {
  if (grace) graceUntil = Date.now() + 30000;
  if (polling) return;
  polling = true;
  try {
    while (await updateToolbarIcon() || Date.now() < graceUntil) await new Promise((r) => setTimeout(r, 1500));
  } finally {
    polling = false;
  }
}
api.alarms?.create("fdl-look", { periodInMinutes: 0.5 });
api.alarms?.onAlarm.addListener((a) => { if (a.name === "fdl-look") watchDownloads(); });
api.runtime.onStartup?.addListener(watchDownloads);
api.runtime.onInstalled.addListener(watchDownloads);
watchDownloads();  // the right icon from the first moment (the service worker restarts often)

// ---- the browser's own download UI ----------------------------------------------------
// fdl's panel (the toolbar popup) replaces the browser's download bubble/shelf while
// downloads are being handed over. Chromium only (`downloads.ui` permission); it is switched
// back on at once if the hand-over ever fails, so a browser download is never invisible.
async function setBrowserDownloadUi(enabled) {
  try {
    await api.downloads.setUiOptions?.({ enabled });
  } catch (e) {
    console.debug("fdl: downloads.setUiOptions", e);
  }
}

async function syncBrowserDownloadUi() {
  if (!settings.intercept) return setBrowserDownloadUi(true);
  const reply = await api.runtime.sendNativeMessage(HOST, { type: "ping" }).catch(() => null);
  await setBrowserDownloadUi(!(reply && reply.ok));
}
api.runtime.onStartup?.addListener(syncBrowserDownloadUi);
api.runtime.onInstalled.addListener(syncBrowserDownloadUi);
api.storage.onChanged.addListener((changes) => {
  if (changes.intercept) syncBrowserDownloadUi();
});
syncBrowserDownloadUi();

// ---- download interception ----------------------------------------------------------

const passThrough = new Set(); // URLs we hand back to the browser after fdl failed

api.downloads.onCreated.addListener(async (item) => {
  const url = item.finalUrl || item.url;
  if (!settings.intercept || !/^(https?|ftp):/i.test(url)) return; // blob:/data: stay in the browser
  if (passThrough.delete(url)) return;
  if (item.state && item.state !== "in_progress") return;
  // A .torrent file is opened by fdl as a torrent (whatever its size).
  const torrent = item.mime === "application/x-bittorrent" || /\.torrent(?:[?#]|$)/i.test(url);
  if (!torrent && settings.minSize > 0 && item.totalBytes > 0 && item.totalBytes < settings.minSize) return;

  try {
    await api.downloads.cancel(item.id);
    await api.downloads.erase({ id: item.id });
  } catch (e) {
    console.debug("fdl: cancel failed", e);
  }
  try {
    await sendToFdl(url, { referrer: item.referrer || "", handler: torrent ? "torrent" : "" });
  } catch (e) {
    console.warn("fdl unavailable, letting the browser download instead:", e);
    await setBrowserDownloadUi(true);  // the browser's own progress must be visible now
    passThrough.add(url);
    api.downloads.download({ url });
  }
});

// ---- context menu -------------------------------------------------------------------

api.runtime.onInstalled.addListener(async () => {
  // Open tabs still run the previous version of content.js, which can no longer reach us
  // ("Extension context invalidated"). Give them the current one.
  try {
    const tabs = await api.tabs.query({ url: ["http://*/*", "https://*/*"] });
    for (const tab of tabs) {
      api.scripting
        .executeScript({ target: { tabId: tab.id, allFrames: true }, files: ["content.js"] })
        .catch(() => {}); // e.g. the Web Store or other pages we may not script
    }
  } catch (e) {
    console.debug("fdl: re-injecting content scripts failed", e);
  }

  await api.contextMenus.removeAll(); // menus survive a reload; avoid duplicate ids
  api.contextMenus.create({
    id: "fdl-download",
    title: "Download with fdl",
    contexts: ["link", "video", "audio", "image"],
  });
  api.contextMenus.create({
    id: "fdl-page",
    title: "Download video on this page with fdl",
    contexts: ["page", "frame"],
  });
});

api.contextMenus.onClicked.addListener((info, tab) => {
  const page = info.frameUrl || info.pageUrl || "";
  let job = null;
  if (info.menuItemId === "fdl-page") {
    job = sendBestMedia(tab?.id, page, tab?.url || page);
  } else if (info.menuItemId === "fdl-download") {
    const url = info.linkUrl || info.srcUrl;
    if (/^(https?|ftp):/i.test(url || "")) job = sendToFdl(url, { referrer: info.pageUrl || "" });
    else if (info.mediaType === "video" || info.mediaType === "audio")
      job = sendBestMedia(tab?.id, page, tab?.url || page);
  }
  job?.catch((e) => console.warn("fdl:", e));
});

// ---- media sniffing -----------------------------------------------------------------
//
// Records, per tab, what the page's player actually fetched: direct audio/video files and
// streaming playlists (HLS .m3u8 / DASH .mpd), together with the Referer the player sent.
// Streaming sites often only answer requests that come with that context.

const MIN_MEDIA_BYTES = 256 * 1024;
const HLS_TYPES = ["application/vnd.apple.mpegurl", "application/x-mpegurl", "audio/mpegurl", "audio/x-mpegurl"];
const media = new Map(); // tabId -> [{url, type, kind: "file"|"hls"|"dash", size, pageUrl, referrer}]
const referers = new Map(); // requestId -> Referer header

// MV3 service workers are stopped when idle; keep the list in session storage.
const session = api.storage.session;
const ready = (session ? session.get("media") : Promise.resolve({}))
  .then((r) => {
    for (const [tab, list] of Object.entries(r?.media || {})) media.set(Number(tab), list);
  })
  .catch(() => {});
function saveMedia() {
  session?.set({ media: Object.fromEntries(media) }).catch(() => {});
}

function mediaKey(url) {
  // Many players fetch the same file with byte-range query params; group those.
  try {
    const u = new URL(url);
    for (const p of ["range", "rn", "rbuf"]) u.searchParams.delete(p);
    return u.toString();
  } catch {
    return url;
  }
}

function updateBadge(tabId) {
  // No number on the toolbar icon: the detected media are listed in the popup instead.
  api.action.setBadgeText({ tabId, text: "" }).catch(() => {});
}

api.action.setBadgeText({ text: "" }).catch(() => {});  // clears a number left by an older version

// Chrome only exposes Referer with "extraHeaders"; Firefox rejects that flag.
const sendHeadersFilter = { urls: ["<all_urls>"], types: ["media", "xmlhttprequest", "object", "other"] };
const rememberReferer = (d) => {
  const ref = (d.requestHeaders || []).find((h) => h.name.toLowerCase() === "referer");
  if (ref) referers.set(d.requestId, ref.value);
};
try {
  api.webRequest.onSendHeaders.addListener(rememberReferer, sendHeadersFilter, ["requestHeaders", "extraHeaders"]);
} catch {
  api.webRequest.onSendHeaders.addListener(rememberReferer, sendHeadersFilter, ["requestHeaders"]);
}
const forget = (d) => referers.delete(d.requestId);
api.webRequest.onCompleted.addListener(forget, { urls: ["<all_urls>"] });
api.webRequest.onErrorOccurred.addListener(forget, { urls: ["<all_urls>"] });

api.webRequest.onHeadersReceived.addListener(
  (d) => {
    if (d.tabId < 0) return;
    const header = (name) => (d.responseHeaders || []).find((h) => h.name.toLowerCase() === name)?.value || "";
    const type = header("content-type").split(";")[0].trim().toLowerCase();
    const path = (() => {
      try {
        return new URL(d.url).pathname.toLowerCase();
      } catch {
        return "";
      }
    })();
    let kind = null;
    if (HLS_TYPES.includes(type) || path.endsWith(".m3u8")) kind = "hls";
    else if (type === "application/dash+xml" || path.endsWith(".mpd")) kind = "dash";
    else if (/^(video|audio)\//.test(type) && type !== "video/mp2t") kind = "file"; // .ts = HLS segment
    if (!kind) return;
    let size = Number(header("content-length")) || -1;
    const range = header("content-range").match(/\/(\d+)$/);
    if (range) size = Number(range[1]);
    if (kind === "file" && size >= 0 && size < MIN_MEDIA_BYTES) return;

    const list = media.get(d.tabId) || [];
    const key = mediaKey(d.url);
    if (list.some((m) => mediaKey(m.url) === key)) return;
    const firstManifest = (kind === "hls" || kind === "dash") && !list.some((m) => m.kind === "hls" || m.kind === "dash");
    list.unshift({
      url: d.url,
      type: type || kind,
      kind,
      size,
      pageUrl: d.documentUrl || d.initiator || "",
      referrer: referers.get(d.requestId) || d.documentUrl || "",
    });
    media.set(d.tabId, list.slice(0, 30));
    saveMedia();
    updateBadge(d.tabId);
    if (firstManifest) {
      const tabId = d.tabId;
      api.tabs.get(tabId).then((tab) => prefetchFormats(tabId, d.documentUrl || tab.url, tab.url)).catch(() => {});
    }
  },
  { urls: ["<all_urls>"], types: ["media", "xmlhttprequest", "object", "other"] },
  ["responseHeaders"]
);

api.tabs.onRemoved.addListener((tabId) => {
  prefetched.delete(tabId);
  media.delete(tabId);
  saveMedia();
});
api.tabs.onUpdated.addListener((tabId, change) => {
  if (change.status === "loading" && change.url) {
    prefetched.delete(tabId);
    media.delete(tabId);
    saveMedia();
    updateBadge(tabId);
  }
});

// Browser cookies for yt-dlp (structured, so it can build a cookies.txt).
async function cookieList(urls) {
  const seen = new Map();
  for (const url of urls) {
    if (!/^https?:/i.test(url || "")) continue;
    try {
      for (const c of await api.cookies.getAll({ url }))
        seen.set(`${c.domain}|${c.path}|${c.name}`, {
          domain: c.domain, hostOnly: c.hostOnly, path: c.path, secure: c.secure,
          expirationDate: c.expirationDate || 0, name: c.name, value: c.value,
        });
    } catch {}
  }
  return [...seen.values()];
}

// What to hand to yt-dlp for a page, best guess first: the streaming playlist the player
// is actually using (the master playlist is the first one fetched), then the page itself.
async function mediaCandidates(tabId, pageUrl, tabUrl) {
  await ready;
  const list = media.get(tabId) || [];
  const manifests = list.filter((m) => m.kind === "hls" || m.kind === "dash");
  const out = [];
  const first = manifests[manifests.length - 1];
  if (first) out.push({ url: first.url, referrer: first.referrer || pageUrl, source: "stream" });
  out.push({ url: pageUrl, referrer: tabUrl && tabUrl !== pageUrl ? tabUrl : "", source: "page" });
  for (const c of out) c.cookies = await cookieList([c.url, pageUrl, tabUrl]);
  return out;
}

// What the page's video is called ("Show - S02E05 - Name", or a movie title), read from the
// page's DOM by the content script in the top frame (meta.js). null if it can't be read.
async function pageMeta(tabId) {
  if (tabId == null || tabId < 0) return null;
  try {
    const m = await api.tabs.sendMessage(tabId, { type: "fdl-meta" }, { frameId: 0 });
    return m && m.title ? m : null;
  } catch {
    return null;
  }
}

// Resolve which URL yt-dlp understands (stream or page), then hand it to fdl.
async function sendBestMedia(tabId, pageUrl, tabUrl, title = "") {
  const f = await lookupFormats(tabId, pageUrl, tabUrl);
  if (!f.ok) throw new Error(f.error || "no downloadable video found");
  const [meta, cookies] = await Promise.all([pageMeta(tabId), cookieList([f.resolvedUrl, f.referrer, tabUrl])]);
  await sendToFdl(f.resolvedUrl, {
    handler: "media", format: "auto", referrer: f.referrer, title: meta?.title || title || f.title || "",
    pageUrl: tabUrl || pageUrl, cookies,
  });
}

// Asks fdl for the formats of the first candidate that works.
// All candidates are looked up at once; the first that works, in preference order, wins
// (a failing first candidate no longer delays the second by a whole lookup).
async function lookupFormats(tabId, pageUrl, tabUrl) {
  const attempts = (await mediaCandidates(tabId, pageUrl, tabUrl)).map((c) =>
    quick({ type: "formats", url: c.url, referrer: c.referrer, cookies: c.cookies, userAgent: navigator.userAgent }, 130000)
      .then((reply) => ({ c, reply }))
      .catch((e) => ({ c, reply: { ok: false, error: String(e.message || e) } }))
  );
  let last = { ok: false, error: "nothing to download found" };
  for (const attempt of attempts) {
    const { c, reply } = await attempt;
    if (reply && reply.ok) return { ...reply, resolvedUrl: c.url, referrer: c.referrer, source: c.source };
    last = reply || last;
  }
  return last;
}

// ---- prefetching -------------------------------------------------------------------------
// A video or stream on a page: have fdl look up its formats now (yt-dlp takes 2-3 s), so
// the download starts at once. Once per candidate per page; ignored if fdl isn't running.
const prefetched = new Map(); // tabId -> Set of candidate URLs

async function prefetchFormats(tabId, pageUrl, tabUrl) {
  if (tabId == null || tabId < 0 || !/^https?:/i.test(pageUrl || "")) return;
  const done = prefetched.get(tabId) || new Set();
  prefetched.set(tabId, done);
  for (const c of await mediaCandidates(tabId, pageUrl, tabUrl)) {
    if (done.has(c.url)) continue;
    done.add(c.url);
    quick({ type: "prefetch", url: c.url, referrer: c.referrer, cookies: c.cookies, userAgent: navigator.userAgent }, 130000).catch(() => {});
  }
}

// ---- messages from popup / content script -------------------------------------------

api.runtime.onMessage.addListener((msg, sender, sendResponse) => {
  (async () => {
    switch (msg.type) {
      case "siteHost": {
        // The site a frame belongs to: the address of its tab.
        try { return { host: new URL(sender.tab?.url || "").hostname }; } catch { return { host: "" }; }
      }
      case "getMedia":
        await ready;
        return { media: media.get(msg.tabId) || [], intercept: settings.intercept };
      case "magnet": {
        // A magnet link clicked on a page. If fdl can't take it, hand it back to the browser's own handling.
        if (!/^magnet:/i.test(msg.url || "")) return { ok: false };
        try {
          if (!settings.intercept) throw new Error("takeover off");
          await sendToFdl(msg.url, { handler: "torrent", referrer: sender.tab?.url || "" });
          return { ok: true };
        } catch (e) {
          if (sender.tab?.id != null) api.tabs.update(sender.tab.id, { url: msg.url }).catch(() => {});
          return { ok: false, error: String(e.message || e) };
        }
      }
      case "download":
        await sendToFdl(msg.url, { referrer: msg.referrer || "", handler: msg.handler || "" });
        return { ok: true };
      case "playlist": {
        // A YouTube playlist: fdl lists its videos and asks which ones.
        const list = (new URL(msg.url).searchParams.get("list") || "").trim();
        if (!list) return { ok: false, error: "no playlist in this address" };
        const url = `https://www.youtube.com/playlist?list=${encodeURIComponent(list)}`;
        await sendToFdl(url, { handler: "media", format: "auto", pageUrl: url, cookies: await cookieList([url]) });
        return { ok: true };
      }
      case "page": {
        // The popup's big button: the video on the tab's page (or its detected stream).
        const tab = await api.tabs.get(msg.tabId);
        await sendBestMedia(msg.tabId, tab.url, tab.url, tab.title || "");
        return { ok: true };
      }
      case "status": {
        // fdl's downloads, for the popup's panel. Never starts the engine.
        const reply = await quick({ type: "status" }).catch(() => null);
        return reply && reply.ok ? reply : { ok: false, error: "fdl is not running" };
      }
      case "control": {
        // pause / resume / remove / open / show, from the popup's panel.
        const m = { type: msg.action, ids: msg.id != null ? [msg.id] : [], id: msg.id, folder: !!msg.folder, deleteFiles: !!msg.deleteFiles };
        if (!["pause", "resume", "restart", "remove", "open", "show"].includes(m.type)) return { ok: false, error: "unknown action" };
        const reply = await quick(m, m.type === "show" ? 30000 : m.type === "open" ? 15000 : 8000).catch((e) => ({ ok: false, error: String(e.message || e) }));
        return reply || { ok: false, error: "no reply" };
      }
      case "getSmart":
      case "setSmart": {
        // fdl's own switch (smart downloads); only reachable while fdl is running.
        const m = { type: "smart" };
        if (msg.type === "setSmart") m.value = !!msg.value;
        const reply = await quick(m).catch(() => null);
        return reply && reply.ok ? { ok: true, value: !!reply.value } : { ok: false, error: "fdl is not running" };
      }
      case "videoDetected":
        // A <video> element appeared (content script): prefetch its formats.
        await prefetchFormats(sender.tab?.id, msg.pageUrl || sender.url, sender.tab?.url);
        return { ok: true };
      case "video": {
        // From the in-page button. Direct sources are downloaded as-is. A blob: source means
        // the player assembles the stream itself (MSE); sniffed responses are then just
        // chunks, so the page goes to yt-dlp. Without any source, try sniffed media first.
        const page = msg.pageUrl || sender.url || sender.tab?.url || "";
        const src = msg.src || "";
        if (/^https?:/i.test(src)) {
          const meta = await pageMeta(sender.tab?.id);
          const ext = (new URL(src).pathname.match(/\.(mp4|mkv|webm|mov|m4v|avi|ts)$/i) || [])[1];
          await sendToFdl(src, { referrer: page, fileName: meta && ext ? `${meta.title}.${ext.toLowerCase()}` : "" });
        } else if (!src && (media.get(sender.tab?.id) || []).length) {
          await sendToFdl(media.get(sender.tab.id)[0].url, { referrer: page });
        } else {
          await sendBestMedia(sender.tab?.id, page, sender.tab?.url || page);
        }
        return { ok: true };
      }
      case "setIntercept":
        await api.storage.local.set({ intercept: !!msg.value });
        return { ok: true };
    }
    return { ok: false, error: "unknown message" };
  })()
    .then(sendResponse)
    .catch((e) => sendResponse({ ok: false, error: String(e.message || e) }));
  return true; // async response
});

// Earlier versions hid the button by the address of the frame it was in, which for embedded
// players is the video host shared by many sites. Start over so no site is left without it.
api.storage.local.get(["fdlHideV"]).then((s) => {
  if (s.fdlHideV !== 2) api.storage.local.set({ fdlHideV: 2, fdlHideOn: [] }).catch(() => {});
}).catch(() => {});
