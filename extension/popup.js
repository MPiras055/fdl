const api = globalThis.browser ?? globalThis.chrome;

function human(n) {
  if (n < 0) return "?";
  const u = ["B", "KiB", "MiB", "GiB"];
  let i = 0;
  while (n >= 1024 && i < u.length - 1) { n /= 1024; i++; }
  return `${n.toFixed(i ? 1 : 0)} ${u[i]}`;
}

function duration(sec) {
  if (!(sec >= 0)) return "";
  if (sec < 60) return `${Math.ceil(sec)}s`;
  if (sec < 3600) return `${Math.floor(sec / 60)}m ${Math.floor(sec % 60)}s`;
  return `${Math.floor(sec / 3600)}h ${Math.floor((sec % 3600) / 60)}m`;
}

// fdl's downloads, live while the popup is open (the browser's own download panel is not used).
function startPanel() {
  const panel = document.getElementById("panel");
  const list = document.getElementById("dl");
  const total = document.getElementById("total");
  const act = (action, id, folder = false) =>
    api.runtime.sendMessage({ type: "control", action, id, folder }).then(refresh);
  document.getElementById("open").addEventListener("click", () => {
    api.runtime.sendMessage({ type: "control", action: "show" });
    window.close();
  });

  const button = (text, title, fn) => {
    const b = document.createElement("button");
    b.className = "ic";
    b.textContent = text;
    b.title = title;
    b.addEventListener("click", fn);
    return b;
  };

  async function refresh() {
    const r = await api.runtime.sendMessage({ type: "status" }).catch(() => null);
    if (!r || !r.ok) { panel.hidden = true; return; }
    const items = r.downloads.slice(0, 12);
    panel.hidden = items.length === 0;
    const active = r.downloads.filter((d) => d.state === "downloading").length;
    total.textContent = active ? `Downloading · ${active} · ${human(r.speed)}/s` : "Downloads";
    list.replaceChildren();
    for (const d of items) {
      const li = document.createElement("li");
      const top = document.createElement("div");
      top.className = "top";
      const name = document.createElement("b");
      name.textContent = d.name || "…";
      name.title = d.name;
      top.append(name);
      const running = ["queued", "probing", "downloading"].includes(d.state);
      if (running) top.append(button("❚❚", "Pause", () => act("pause", d.id)));
      else if (d.state === "paused" || d.state === "failed") top.append(button("▶", "Resume", () => act("resume", d.id)));
      if (d.state === "completed") {
        top.append(button("▷", "Open", () => act("open", d.id)));
        top.append(button("📂", "Show in folder", () => act("open", d.id, true)));
      }
      top.append(button("✕", "Remove from the list", () => act("remove", d.id)));
      const pct = d.size > 0 ? Math.min(100, (100 * d.downloaded) / d.size) : d.state === "completed" ? 100 : 0;
      const bar = document.createElement("div");
      bar.className = "bar" + (d.state === "completed" ? " done" : d.state === "failed" ? " fail" : "");
      const fill = document.createElement("i");
      fill.style.width = `${pct}%`;
      bar.append(fill);
      const sub = document.createElement("div");
      sub.className = "sub";
      const left = document.createElement("span");
      const right = document.createElement("span");
      if (d.state === "downloading") {
        left.textContent = `${pct.toFixed(0)}% · ${human(d.downloaded)} of ${d.size > 0 ? human(d.size) : "?"}`;
        right.textContent = `${human(d.speed)}/s ${duration(d.eta)}`;
      } else if (d.state === "failed") {
        left.textContent = d.error || "Failed";
      } else {
        left.textContent = d.state === "completed" ? `Done · ${human(d.size)}` : d.state[0].toUpperCase() + d.state.slice(1);
      }
      sub.append(left, right);
      li.append(top, bar, sub);
      list.append(li);
    }
  }
  refresh();
  setInterval(refresh, 1000);
}

(async () => {
  startPanel();
  const [tab] = await api.tabs.query({ active: true, currentWindow: true });
  const status = document.getElementById("status");
  const say = (text, err = false) => {
    status.textContent = text;
    status.className = err ? "err" : "";
  };

  // The one decision about *what* to download lives in the app (fdl asks there, or - with
  // smart downloads on and a consistent history - just starts), so this is a single button.
  const go = document.getElementById("go");
  if (!/^https?:/i.test(tab.url || "")) {
    go.disabled = true;
    say("Not a web page.");
  }
  go.addEventListener("click", async () => {
    go.disabled = true;
    say("Looking for the video…");
    const r = await api.runtime.sendMessage({ type: "page", tabId: tab.id }).catch((e) => ({ ok: false, error: String(e.message || e) }));
    say(r.ok ? "Sent to fdl ✓" : r.error || "fdl not reachable", !r.ok);
    go.disabled = false;
  });

  const state = await api.runtime.sendMessage({ type: "getMedia", tabId: tab.id });
  const intercept = document.getElementById("intercept");
  intercept.checked = state.intercept;
  intercept.addEventListener("change", () => api.runtime.sendMessage({ type: "setIntercept", value: intercept.checked }));

  const smart = document.getElementById("smart");
  const s = await api.runtime.sendMessage({ type: "getSmart" });
  if (s.ok) smart.checked = s.value;
  else smart.disabled = true; // fdl isn't running
  smart.addEventListener("change", async () => {
    const r = await api.runtime.sendMessage({ type: "setSmart", value: smart.checked });
    if (!r.ok) { smart.checked = !smart.checked; say(r.error, true); }
  });

  const ul = document.getElementById("media");
  document.getElementById("empty").hidden = state.media.length > 0;
  for (const m of state.media) {
    const li = document.createElement("li");
    const name = document.createElement("span");
    name.textContent = decodeURIComponent(new URL(m.url).pathname.split("/").pop() || m.url);
    name.title = m.url;
    const meta = document.createElement("small");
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
