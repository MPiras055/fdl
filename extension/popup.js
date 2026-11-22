const api = globalThis.browser ?? globalThis.chrome;

function human(n) {
  if (n < 0) return "?";
  const u = ["B", "KiB", "MiB", "GiB"];
  let i = 0;
  while (n >= 1024 && i < u.length - 1) { n /= 1024; i++; }
  return `${n.toFixed(i ? 1 : 0)} ${u[i]}`;
}

(async () => {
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
