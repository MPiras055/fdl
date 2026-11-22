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
    document.addEventListener(type, wrapped, true);
    listeners.push([type, wrapped]);
  };
  function retire() {
    for (const [type, fn] of listeners) document.removeEventListener(type, fn, true);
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
  const host = document.createElement("fdl-ui");
  const root = host.attachShadow({ mode: "closed" });
  root.innerHTML = `
    <style>
      :host { all: initial; }
      .btn { position: absolute; z-index: 2147483647; display: none; padding: 5px 9px;
             font: 12px/1.2 system-ui, sans-serif; color: #fff; background: rgba(20, 90, 200, .92);
             border: 0; border-radius: 4px; cursor: pointer; box-shadow: 0 1px 4px rgba(0,0,0,.4); }
    </style>
    <button class="btn">⬇ Download with fdl</button>`;
  const btn = root.querySelector(".btn");
  const LABEL = "⬇ Download with fdl";

  let current = null;
  let hideTimer = 0;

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
      btn.style.display = "none";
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

  function flash(text, ok) {
    btn.textContent = text;
    btn.title = text;
    setTimeout(() => (btn.textContent = LABEL), ok ? 2500 : 8000);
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
      flash("✗ This video is DRM-protected and can't be downloaded", false);
      return;
    }
    const src = current.currentSrc || current.src || current.querySelector("source")?.src || "";
    // A plain video file goes as it is; a streaming player's page goes to yt-dlp. Either
    // way fdl decides what else (quality, folder) is needed.
    btn.textContent = "… Sending to fdl";
    const res = await send({ type: "video", src, pageUrl: location.href });
    flash(res && res.ok ? "✓ Sent to fdl" : `✗ ${res?.error || "fdl not reachable"}`, res && res.ok);
  });
})();
