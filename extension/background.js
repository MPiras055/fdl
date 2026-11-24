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

// handler "media": `url` is a web page with a streaming player (YouTube etc.). fdl asks
// yt-dlp for the stream URLs of the chosen `format` and downloads/merges them itself.
// The extension never asks for a quality or tracks: fdl decides (by itself when its smart mode
// knows what you want, else in its own dialog). `pageUrl`: the page the video is on.
async function sendToFdl(url, { referrer = "", fileName = "", handler = "", format = "", title = "", cookies = null, pageUrl = "" } = {}) {
  const reply = await api.runtime.sendNativeMessage(HOST, {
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
  });
  if (!reply || !reply.ok) throw new Error((reply && reply.error) || "fdl did not accept the download");
}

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
  if (settings.minSize > 0 && item.totalBytes > 0 && item.totalBytes < settings.minSize) return;

  try {
    await api.downloads.cancel(item.id);
    await api.downloads.erase({ id: item.id });
  } catch (e) {
    console.debug("fdl: cancel failed", e);
  }
  try {
    await sendToFdl(url, { referrer: item.referrer || "" });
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
  const n = (media.get(tabId) || []).length;
  api.action.setBadgeText({ tabId, text: n ? String(n) : "" }).catch(() => {});
}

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
  const meta = await pageMeta(tabId);
  await sendToFdl(f.resolvedUrl, {
    handler: "media", format: "auto", referrer: f.referrer, title: meta?.title || title || f.title || "",
    pageUrl: tabUrl || pageUrl, cookies: await cookieList([f.resolvedUrl, f.referrer, tabUrl]),
  });
}

// Asks fdl for the formats of the first candidate that works.
// All candidates are looked up at once; the first that works, in preference order, wins
// (a failing first candidate no longer delays the second by a whole lookup).
async function lookupFormats(tabId, pageUrl, tabUrl) {
  const attempts = (await mediaCandidates(tabId, pageUrl, tabUrl)).map((c) =>
    api.runtime
      .sendNativeMessage(HOST, { type: "formats", url: c.url, referrer: c.referrer, cookies: c.cookies, userAgent: navigator.userAgent })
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
    api.runtime
      .sendNativeMessage(HOST, { type: "prefetch", url: c.url, referrer: c.referrer, cookies: c.cookies, userAgent: navigator.userAgent })
      .catch(() => {});
  }
}

// ---- messages from popup / content script -------------------------------------------

api.runtime.onMessage.addListener((msg, sender, sendResponse) => {
  (async () => {
    switch (msg.type) {
      case "getMedia":
        await ready;
        return { media: media.get(msg.tabId) || [], intercept: settings.intercept };
      case "download":
        await sendToFdl(msg.url, { referrer: msg.referrer || "", handler: msg.handler || "" });
        return { ok: true };
      case "page": {
        // The popup's big button: the video on the tab's page (or its detected stream).
        const tab = await api.tabs.get(msg.tabId);
        await sendBestMedia(msg.tabId, tab.url, tab.url, tab.title || "");
        return { ok: true };
      }
      case "status": {
        // fdl's downloads, for the popup's panel. Never starts the engine.
        const reply = await api.runtime.sendNativeMessage(HOST, { type: "status" }).catch(() => null);
        return reply && reply.ok ? reply : { ok: false, error: "fdl is not running" };
      }
      case "control": {
        // pause / resume / remove / open / show, from the popup's panel.
        const m = { type: msg.action, ids: msg.id != null ? [msg.id] : [], id: msg.id, folder: !!msg.folder };
        if (!["pause", "resume", "remove", "open", "show"].includes(m.type)) return { ok: false, error: "unknown action" };
        const reply = await api.runtime.sendNativeMessage(HOST, m).catch((e) => ({ ok: false, error: String(e.message || e) }));
        return reply || { ok: false, error: "no reply" };
      }
      case "getSmart":
      case "setSmart": {
        // fdl's own switch (smart downloads); only reachable while fdl is running.
        const m = { type: "smart" };
        if (msg.type === "setSmart") m.value = !!msg.value;
        const reply = await api.runtime.sendNativeMessage(HOST, m).catch(() => null);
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
