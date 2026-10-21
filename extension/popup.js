const api = globalThis.browser ?? globalThis.chrome;

function human(n) {
  if (n < 0) return "?";
  const u = ["B", "KiB", "MiB", "GiB"];
  let i = 0;
  while (n >= 1024 && i < u.length - 1) { n /= 1024; i++; }
  return `${n.toFixed(i ? 1 : 0)} ${u[i]}`;
}

async function loadFormats(tab) {
  const list = document.getElementById("formats");
  const status = document.getElementById("pageStatus");
  if (!/^https?:/i.test(tab.url || "")) {
    status.textContent = "Not a web page.";
    return;
  }
  status.textContent = "Looking for downloadable video (yt-dlp)…";
  let res;
  try {
    res = await api.runtime.sendMessage({ type: "formats", url: tab.url, tabId: tab.id });
  } catch (e) {
    res = { ok: false, error: String(e.message || e) };
  }
  if (!res || !res.ok) {
    status.textContent = res?.error || "fdl not reachable";
    return;
  }
  status.textContent = (res.source === "stream" ? "Detected stream · " : "") + (res.title || "");
  const tracks = fdlTracksPicker(res);
  if (tracks.el) document.getElementById("tracks").append(tracks.el);
  for (const o of res.options) {
    const li = document.createElement("li");
    li.className = "opt";
    const name = document.createElement("span");
    name.textContent = `${o.kind === "audio" ? "♪ " : "▶ "}${o.label}`;
    const meta = document.createElement("small");
    meta.className = "muted";
    meta.textContent = o.size > 0 ? `~${human(o.size)}` : "";
    li.append(name, meta);
    li.addEventListener("click", async () => {
      const r = await api.runtime.sendMessage({
        type: "media", url: res.resolvedUrl || tab.url, referrer: res.referrer || "", format: o.id,
        tracks: tracks.value(),
        title: res.source === "stream" ? tab.title || res.title || "" : res.title || tab.title || "",
      });
      status.textContent = r.ok ? `${o.label} sent to fdl ✓` : r.error;
    });
    list.append(li);
  }
}

(async () => {
  const [tab] = await api.tabs.query({ active: true, currentWindow: true });
  const state = await api.runtime.sendMessage({ type: "getMedia", tabId: tab.id });
  const box = document.getElementById("intercept");
  box.checked = state.intercept;
  box.addEventListener("change", () => api.runtime.sendMessage({ type: "setIntercept", value: box.checked }));

  loadFormats(tab);

  const ul = document.getElementById("media");
  document.getElementById("empty").hidden = state.media.length > 0;
  for (const m of state.media) {
    const li = document.createElement("li");
    const name = document.createElement("span");
    name.textContent = decodeURIComponent(new URL(m.url).pathname.split("/").pop() || m.url);
    name.title = m.url;
    const meta = document.createElement("small");
    meta.className = "muted";
    meta.textContent = `${m.type} · ${human(m.size)}`;
    const btn = document.createElement("button");
    btn.textContent = "Download";
    btn.addEventListener("click", async () => {
      const r = await api.runtime.sendMessage({ type: "download", url: m.url, referrer: tab.url });
      btn.textContent = r.ok ? "Sent ✓" : "Failed";
      if (!r.ok) btn.title = r.error;
    });
    li.append(name, meta, btn);
    ul.append(li);
  }
})();
