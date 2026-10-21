// "Download with fdl" button over <video> elements. Direct video files are sent as-is;
// streaming players (blob:/MSE, e.g. YouTube) open a menu with the qualities and formats
// the page offers (resolved by yt-dlp through fdl).
(() => {
  const api = globalThis.browser ?? globalThis.chrome;

  // After the extension is reloaded/updated, copies of this script already running in open
  // tabs are orphaned ("Extension context invalidated"). The background script injects a
  // fresh copy into those tabs; the newest instance takes over and older ones retire.
  const token = Math.random().toString(36).slice(2);
  document.documentElement.dataset.fdlToken = token;
  document.querySelectorAll("fdl-ui").forEach((e) => e.remove());
  const alive = () => {
    if (document.documentElement.dataset.fdlToken !== token) return false;
    try {
      return !!api.runtime?.id;
    } catch {
      return false;
    }
  };
  const listeners = [];
  const on = (type, fn) => {
    const wrapped = (e) => {
      if (alive()) return fn(e);
      retire();
    };
    document.addEventListener(type, wrapped, true);
    listeners.push([type, wrapped]);
  };
  function retire() {
    for (const [type, fn] of listeners) document.removeEventListener(type, fn, true);
    listeners.length = 0;
    if (document.documentElement.dataset.fdlToken === token) host.remove();
  }

  // Tell the background script about the first <video> on this page (or frame): it has fdl
  // look up the formats right away, so the menu opens without waiting for yt-dlp.
  let reported = false;
  const reportVideo = () => {
    if (reported || !alive() || !document.querySelector("video")) return;
    reported = true;
    api.runtime.sendMessage({ type: "videoDetected", pageUrl: location.href }).catch(() => {});
  };
  let pendingCheck = 0;
  const videoWatch = new MutationObserver(() => {
    if (reported || !alive()) return videoWatch.disconnect();  // done, or an orphaned copy
    clearTimeout(pendingCheck);
    pendingCheck = setTimeout(reportVideo, 500);  // players build their DOM in bursts
  });
  videoWatch.observe(document.documentElement, { childList: true, subtree: true });
  reportVideo();

  // Closed shadow root: page styles can't reach (or break) our UI.
  const host = document.createElement("fdl-ui");
  const root = host.attachShadow({ mode: "closed" });
  root.innerHTML = `
    <style>
      :host { all: initial; }
      .btn { position: absolute; z-index: 2147483647; display: none; padding: 5px 9px;
             font: 12px/1.2 system-ui, sans-serif; color: #fff; background: rgba(20, 90, 200, .92);
             border: 0; border-radius: 4px; cursor: pointer; box-shadow: 0 1px 4px rgba(0,0,0,.4); }
      .menu { position: absolute; z-index: 2147483647; display: none; min-width: 240px; max-width: 340px;
              max-height: 60vh; overflow: auto; padding: 4px 0; font: 13px/1.3 system-ui, sans-serif;
              color: #222; background: #fff; border-radius: 6px; box-shadow: 0 4px 16px rgba(0,0,0,.35); }
      .title { padding: 6px 12px 4px; font-weight: 600; white-space: nowrap; overflow: hidden; text-overflow: ellipsis; }
      .head { padding: 6px 12px 2px; font-size: 11px; text-transform: uppercase; color: #777; }
      .opt { display: flex; justify-content: space-between; gap: 12px; padding: 6px 12px; cursor: pointer; }
      .opt:hover { background: #e8f0fe; }
      .size { color: #777; }
      .msg { padding: 8px 12px; color: #555; }
      .err { color: #b00020; }
      .tracks { padding: 2px 12px 6px; border-bottom: 1px solid #eee; }
      .track { display: block; padding: 3px 0; color: #444; }
      .track.sub { padding-left: 8px; }
      .track select { font: inherit; max-width: 200px; }
    </style>
    <button class="btn">⬇ Download with fdl</button>
    <div class="menu"></div>`;
  const btn = root.querySelector(".btn");
  const menu = root.querySelector(".menu");
  const LABEL = "⬇ Download with fdl";

  let current = null;
  let hideTimer = 0;
  const formatsCache = new Map(); // page URL -> reply promise

  function attach() {
    if (!host.isConnected) document.documentElement.appendChild(host);
  }

  // Older orphaned copies (from before this logic existed) keep re-adding their own button
  // on hover; remove anything that isn't ours while we're the current instance.
  new MutationObserver(() => {
    if (!alive()) return;
    for (const e of document.querySelectorAll("fdl-ui")) if (e !== host) e.remove();
  }).observe(document.documentElement, { childList: true });

  function place(video) {
    const r = video.getBoundingClientRect();
    if (r.width < 160 || r.height < 90) return;
    current = video;
    attach();
    btn.style.display = "block";
    btn.style.left = `${window.scrollX + r.right - btn.offsetWidth - 8}px`;
    btn.style.top = `${window.scrollY + r.top + 8}px`;
  }

  function hideSoon() {
    clearTimeout(hideTimer);
    hideTimer = setTimeout(() => {
      if (menu.style.display !== "block") btn.style.display = "none";
    }, 1500);
  }

  on("mouseover", (e) => {
    if (e.target === host) return clearTimeout(hideTimer);
    const v = e.target.closest ? e.target.closest("video") : null;
    if (v) {
      clearTimeout(hideTimer);
      place(v);
    } else {
      hideSoon();
    }
  });

  on("mousedown", (e) => {
    if (e.target !== host) closeMenu();
  });

  function closeMenu() {
    menu.style.display = "none";
    hideSoon();
  }

  function flash(text, ok) {
    btn.textContent = text;
    btn.title = text;
    setTimeout(() => (btn.textContent = LABEL), ok ? 2500 : 8000);
  }

  function human(n) {
    if (!(n > 0)) return "";
    const u = ["B", "KB", "MB", "GB"];
    let i = 0;
    while (n >= 1024 && i < u.length - 1) { n /= 1024; i++; }
    return `~${n.toFixed(i > 1 ? 1 : 0)} ${u[i]}`;
  }

  async function send(msg) {
    try {
      return await api.runtime.sendMessage(msg);
    } catch (err) {
      const text = String(err.message || err);
      if (/context invalidated|receiving end does not exist/i.test(text))
        return { ok: false, error: "fdl extension was updated - reload this page" };
      return { ok: false, error: text };
    }
  }

  function el(tag, cls, text) {
    const e = document.createElement(tag);
    if (cls) e.className = cls;
    if (text !== undefined) e.textContent = text;
    return e;
  }

  async function openMenu() {
    const page = location.href;
    menu.replaceChildren(el("div", "msg", "Loading available formats…"));
    menu.style.display = "block";
    const r = btn.getBoundingClientRect();
    menu.style.left = `${window.scrollX + Math.max(8, r.right - 260)}px`;
    menu.style.top = `${window.scrollY + r.bottom + 4}px`;

    if (!formatsCache.has(page)) formatsCache.set(page, send({ type: "formats", url: page }));
    const res = await formatsCache.get(page);
    if (menu.style.display !== "block") return;
    if (!res || !res.ok) {
      formatsCache.delete(page);
      menu.replaceChildren(el("div", "msg err", res?.error || "fdl not reachable"));
      return;
    }
    const items = [el("div", "title", res.title || document.title)];
    const tracks = fdlTracksPicker(res);
    if (tracks.el) items.push(tracks.el);
    for (const kind of ["video", "audio"]) {
      const opts = res.options.filter((o) => o.kind === kind);
      if (!opts.length) continue;
      items.push(el("div", "head", kind === "video" ? "Video" : "Audio only"));
      for (const o of opts) {
        const row = el("div", "opt");
        row.append(el("span", "", o.label), el("span", "size", human(o.size)));
        row.addEventListener("click", async () => {
          menu.replaceChildren(el("div", "msg", "Sending to fdl…"));
          const r2 = await send({
            type: "media", url: res.resolvedUrl || page, referrer: res.referrer || "", format: o.id,
            tracks: tracks.value(),
            // A stream playlist has no useful title of its own: use the page's.
            title: res.source === "stream" ? document.title || res.title || "" : res.title || document.title || "",
          });
          menu.style.display = "none";
          flash(r2 && r2.ok ? `✓ ${o.label} sent to fdl` : `✗ ${r2?.error || "fdl not reachable"}`, r2 && r2.ok);
        });
        items.push(row);
      }
    }
    menu.replaceChildren(...items);
  }

  btn.addEventListener("click", async (e) => {
    e.preventDefault();
    e.stopPropagation();
    if (menu.style.display === "block") return closeMenu();
    if (!current) return;
    if (current.mediaKeys) {
      // Encrypted Media Extensions in use (Widevine/PlayReady/FairPlay): the stream is
      // DRM-encrypted and fdl does not circumvent that.
      flash("✗ This video is DRM-protected and can't be downloaded", false);
      return;
    }
    const src = current.currentSrc || current.src || current.querySelector("source")?.src || "";
    if (/^https?:/i.test(src)) {
      // A plain video file: nothing to choose, download it directly.
      btn.textContent = "… Sending to fdl";
      const res = await send({ type: "video", src, pageUrl: location.href });
      flash(res && res.ok ? "✓ Sent to fdl" : `✗ ${res?.error || "fdl not reachable"}`, res && res.ok);
      return;
    }
    openMenu();
  });
})();
