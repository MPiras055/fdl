// "Download with fdl" button over <video> elements. One click sends the video to fdl: direct
// files as they are, streaming players (blob:/MSE, e.g. YouTube) as the page, which yt-dlp
// resolves. There is no menu here: quality, audio and subtitles are decided in the app.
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
    window.addEventListener(type, wrapped, true);  // the window sees events before the page's own capture handlers
    listeners.push([type, wrapped]);
  };
  function retire() {
    for (const [type, fn] of listeners) window.removeEventListener(type, fn, true);
    listeners.length = 0;
    if (document.documentElement.dataset.fdlToken === token) host.remove();
  }

  // Tell the background script about the first <video> on this page (or frame): it has fdl
  // look up the formats right away, so the app can start without waiting for yt-dlp.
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

  // The background script asks the top frame what this page's video is called.
  api.runtime.onMessage.addListener((msg, _sender, sendResponse) => {
    if (msg?.type !== "fdl-meta" || !alive() || window !== window.top) return;
    try {
      sendResponse(globalThis.fdlMeta ? globalThis.fdlMeta.collect(document, location) : null);
    } catch {
      sendResponse(null);
    }
  });

  // Closed shadow root: page styles can't reach (or break) our UI.
  // The button is a small round icon over the video's corner. On hover it opens into
  // "Download", and a little × hides it on this site (the toolbar popup brings it back).
  const host = document.createElement("fdl-ui");
  const root = host.attachShadow({ mode: "closed" });
  root.innerHTML = `
    <style>
      :host { all: initial; }
      .pill { position: fixed; z-index: 2147483647; display: none; align-items: center; height: 34px; padding: 0;
              font: 600 12.5px/1 system-ui, sans-serif; color: #fff; background: rgba(18, 20, 28, .72);
              -webkit-backdrop-filter: blur(10px); backdrop-filter: blur(10px);
              border: 1px solid rgba(255,255,255,.16); border-radius: 17px; overflow: hidden;
              box-shadow: 0 4px 16px rgba(0,0,0,.35); opacity: .0; transform: translateY(-4px);
              transition: opacity .15s, transform .15s, background .15s; }
      .pill.on { opacity: .96; transform: none; }
      .pill:hover { background: rgba(47, 111, 237, .95); }
      .go { all: unset; display: flex; align-items: center; gap: 0; height: 34px; padding: 0 9px; cursor: pointer; }
      .go svg { width: 16px; height: 16px; flex: none; fill: none; stroke: currentColor; stroke-width: 2; stroke-linecap: round; stroke-linejoin: round; }
      .label { max-width: 0; overflow: hidden; white-space: nowrap; transition: max-width .2s ease, margin .2s ease; }
      .pill:hover .label, .pill.msg .label { max-width: 260px; margin-left: 8px; }
      .x { all: unset; width: 0; overflow: hidden; text-align: center; cursor: pointer; opacity: .75; font-size: 14px; transition: width .2s; }
      .pill:hover .x { width: 26px; }
      .x:hover { opacity: 1; }
      .pill.ok { background: rgba(16, 150, 96, .95); } .pill.err { background: rgba(196, 47, 53, .95); }
    </style>
    <div class="pill">
      <button class="go" part="go"><svg viewBox="0 0 24 24"><path class="ic" d="M12 4v11M7 10.5l5 5 5-5M5 19.5h14"/></svg><span class="label">Download with fdl</span></button>
      <button class="x" title="Hide this button on this site">&times;</button>
    </div>`;
  const pill = root.querySelector(".pill");
  const btn = root.querySelector(".go");
  const label = root.querySelector(".label");
  const closeBtn = root.querySelector(".x");
  const LABEL = "Download with fdl";

  let current = null;
  let hideTimer = 0;
  let msgTimer = 0;
  let hiddenHere = false;
  const dismissed = new WeakSet();  // videos whose button was closed: until the page reloads

  // One global switch (the popup's film toggle, or the × on the button): hides it everywhere.
  api.storage.local.get("fdlButtonOff").then((s) => { hiddenHere = !!s.fdlButtonOff; }).catch(() => {});
  api.storage.onChanged.addListener((changes) => {
    if (!alive() || !changes.fdlButtonOff) return;
    hiddenHere = !!changes.fdlButtonOff.newValue;
    if (hiddenHere) { pill.classList.remove("on"); pill.style.display = "none"; }
  });

  // In fullscreen only the fullscreen element (and what is inside it) is drawn, so the
  // button moves in there, and back out afterwards.
  function attach() {
    const parent = document.fullscreenElement && !(document.fullscreenElement instanceof HTMLVideoElement) ? document.fullscreenElement : document.documentElement;
    if (host.parentNode !== parent) parent.appendChild(host);
  }
  document.addEventListener("fullscreenchange", () => { if (current && host.isConnected) attach(); });

  // Older orphaned copies (from before this logic existed) keep re-adding their own button
  // on hover; remove anything that isn't ours while we're the current instance.
  new MutationObserver(() => {
    if (!alive()) return;
    for (const e of document.querySelectorAll("fdl-ui")) if (e !== host) e.remove();
  }).observe(document.documentElement, { childList: true });

  function place(video) {
    if (hiddenHere || dismissed.has(video)) return;
    const r = video.getBoundingClientRect();
    if (r.width < 120 || r.height < 68) return;
    current = video;
    attach();
    pill.style.display = "flex";
    // Top-right corner of the video, in viewport coordinates (fixed): it follows the player
    // whatever the page's own positioning does.
    pill.style.left = "auto";
    pill.style.right = `${Math.max(0, document.documentElement.clientWidth - r.right + 10)}px`;
    pill.style.top = `${Math.max(0, r.top) + 10}px`;
    pill.style.transformOrigin = "right";
    requestAnimationFrame(() => pill.classList.add("on"));
  }

  function hideSoon() {
    clearTimeout(hideTimer);
    hideTimer = setTimeout(() => {
      if (pill.classList.contains("msg")) return;
      pill.classList.remove("on");
      setTimeout(() => { if (!pill.classList.contains("on")) pill.style.display = "none"; }, 180);
    }, 3500);
  }

  // The video under the pointer. Players cover their <video> with control layers, so the
  // event's target is rarely the video itself: look at everything stacked at that point,
  // and through shadow roots (composedPath).
  const visible = (v) => { const r = v.getBoundingClientRect(); return r.width >= 120 && r.height >= 68; };
  function videoAt(e) {
    for (const n of e.composedPath ? e.composedPath() : []) if (n instanceof HTMLVideoElement && visible(n)) return n;
    for (const n of document.elementsFromPoint(e.clientX, e.clientY)) {
      if (n instanceof HTMLVideoElement && visible(n)) return n;
      const inner = n.shadowRoot && n.shadowRoot.querySelector("video");
      if (inner && visible(inner)) return inner;
    }
    // Some players (e.g. JW Player) make the <video> invisible to
    // pointer hit-testing (pointer-events: none) and cover it with their own layers: then no
    // hit-test finds it, so ask the video itself where it is.
    for (const v of document.querySelectorAll("video")) {
      if (!visible(v)) continue;
      const r = v.getBoundingClientRect();
      if (e.clientX >= r.left && e.clientX <= r.right && e.clientY >= r.top && e.clientY <= r.bottom) return v;
    }
    return null;
  }

  let lastMove = 0;
  const track = (e) => {
    const now = e.timeStamp;
    if (now - lastMove < 120) return;  // plenty often, and cheap
    lastMove = now;
    if (e.target === host) return clearTimeout(hideTimer);
    const v = videoAt(e);
    if (v) {
      clearTimeout(hideTimer);
      place(v);
      hideSoon();  // fades after a moment of stillness, like a player's own controls
    } else {
      hideSoon();
    }
  };
  for (const t of ["mousemove", "pointermove", "mouseover"]) on(t, track);
  // A video that starts playing shows the button for a moment even if the page swallows mouse
  // events (some players do), and a hidden video that becomes visible is found the same way.
  const started = (e) => {
    const v = e.target;
    if (v instanceof HTMLVideoElement && visible(v)) { place(v); hideSoon(); }
  };
  for (const t of ["play", "playing", "loadeddata"]) on(t, started);
  // Keep it on the player while the page scrolls or resizes.
  // Scroll events arrive after the page has already moved, so follow the player every frame
  // while the button is showing instead (only touching the style when it actually moved).
  let lastKey = "";
  const follow = () => {
    if (alive() && current && pill.classList.contains("on") && current.isConnected) {
      const r = current.getBoundingClientRect();
      const key = `${r.top}|${r.right}|${document.documentElement.clientWidth}`;
      if (key !== lastKey) { lastKey = key; place(current); }
    }
    if (alive()) requestAnimationFrame(follow);
  };
  requestAnimationFrame(follow);

  // Magnet links: fdl takes them over (unless "take over downloads" is off in the popup), so
  // a click doesn't open a torrent app, or ask the browser what to do with the scheme.
  on("click", (e) => {
    if (e.defaultPrevented || e.button !== 0) return;
    const a = (e.composedPath ? e.composedPath() : [e.target]).find((n) => n instanceof HTMLAnchorElement && n.href);
    if (!a || !/^magnet:/i.test(a.href)) return;
    e.preventDefault();
    e.stopPropagation();
    api.runtime.sendMessage({ type: "magnet", url: a.href }).catch(() => {});
  });

  closeBtn.addEventListener("click", async (e) => {
    e.preventDefault();
    e.stopPropagation();
    if (current) dismissed.add(current);
    clearTimeout(hideTimer);
    pill.classList.remove("on");
    setTimeout(() => { if (!pill.classList.contains("on")) pill.style.display = "none"; }, 180);
  });

  function flash(text, kind) {
    clearTimeout(msgTimer);
    label.textContent = text;
    pill.title = text;
    pill.classList.add("msg");
    pill.classList.toggle("ok", kind === "ok");
    pill.classList.toggle("err", kind === "err");
    if (kind === "busy") return;
    msgTimer = setTimeout(() => {
      pill.classList.remove("msg", "ok", "err");
      label.textContent = LABEL;
      pill.title = "";
    }, kind === "ok" ? 2200 : 7000);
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

  btn.addEventListener("click", async (e) => {
    e.preventDefault();
    e.stopPropagation();
    if (!current) return;
    if (current.mediaKeys) {
      // Encrypted Media Extensions in use (Widevine/PlayReady/FairPlay): the stream is
      // DRM-encrypted and fdl does not circumvent that.
      flash("DRM-protected: can't be downloaded", "err");
      return;
    }
    const src = current.currentSrc || current.src || current.querySelector("source")?.src || "";
    // A plain video file goes as it is; a streaming player's page goes to yt-dlp. Either
    // way fdl decides what else (quality, folder) is needed.
    flash("Sending…", "busy");
    const res = await send({ type: "video", src, pageUrl: location.href });
    flash(res && res.ok ? "Sent to fdl" : res?.error || "fdl not reachable", res && res.ok ? "ok" : "err");
  });
})();
