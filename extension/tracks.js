// Audio-language and subtitle pickers for a "formats" reply from fdl, shared by the toolbar
// popup and the in-page menu. fdl preselects the system language and last time's subtitles.
// value() is what to send along with the download; when it carries audio/subs, fdl doesn't
// ask again in its own window.
// eslint-disable-next-line no-unused-vars
function fdlTracksPicker(res) {
  const audio = res.audio || [];
  const subs = res.subtitles || [];
  const box = document.createElement("div");
  box.className = "tracks";
  const row = (cls, ...children) => {
    const l = document.createElement("label");
    l.className = cls;
    l.append(...children);
    box.append(l);
    return l;
  };
  let audioSel = null;
  let formatSel = null;
  const checks = [];
  if (audio.length > 1) {
    audioSel = document.createElement("select");
    for (const a of audio) audioSel.append(new Option(a.label, a.id, a.selected, a.selected));
    row("track", "Audio ", audioSel);
  }
  if (subs.length) {
    const head = document.createElement("div");
    head.className = "track";
    head.textContent = "Subtitles (saved as separate files)";
    box.append(head);
    for (const s of subs) {
      const cb = document.createElement("input");
      cb.type = "checkbox";
      cb.value = s.id;
      cb.checked = !!s.selected;
      checks.push(cb);
      row("track sub", cb, ` ${s.label}`);
    }
    formatSel = document.createElement("select");
    formatSel.append(new Option("as offered (.vtt)", "vtt"), new Option("SubRip (.srt)", "srt"));
    formatSel.value = res.subtitleFormat === "srt" ? "srt" : "vtt";
    row("track", "Format ", formatSel);
  }
  return {
    el: audioSel || subs.length ? box : null,
    value() {
      const v = {};
      if (audioSel) v.audio = audioSel.value;
      if (subs.length) {
        v.subs = checks.filter((c) => c.checked).map((c) => c.value);
        v.subFormat = formatSel.value;
      }
      return v;
    },
  };
}
