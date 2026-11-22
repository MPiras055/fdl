// Works out what a page's video *is* - "Show - S02E05 - Episode name" or a movie title - from
// the page itself, so downloads get a readable file name instead of an id. Reads, in order of
// trust: schema.org JSON-LD (TVEpisode/Movie/VideoObject), Open Graph / Twitter meta tags,
// the <h1>, and the document title. Season/episode numbers are also recognised in text
// ("S02E05", "2x05", "Stagione 2 Episodio 5", "Season 2, Episode 5", "Episode 5", ...).
// Shared by the content script (it runs in the page) and unit-testable on its own.
(function (root) {
  const pad = (n) => String(n).padStart(2, "0");
  const clean = (s) => String(s || "").replace(/\s+/g, " ").trim();

  const PATTERNS = [
    /\bs(?:eason|tagione|aison|taffel)?\s*0*(\d{1,2})\s*[-_.,:·| ]*\s*e(?:p(?:isode|isodio|isódio)?|pisode|pisodio|pisódio|pisod)?\.?\s*0*(\d{1,3})\b/i,
    /\b(\d{1,2})\s*x\s*(\d{2,3})\b/i,
    /\b(?:season|stagione|saison|staffel|temporada)\s*0*(\d{1,2})\b[^\d]{0,24}?\b(?:episode|episodio|épisode|folge|episódio|ep\.?|e)\s*0*(\d{1,3})\b/i,
  ];
  const EPISODE_ONLY = /\b(?:episode|episodio|épisode|episódio|folge|capitolo|ep\.?)\s*0*(\d{1,4})\b/i;
  const SEASON_ONLY = /\b(?:season|stagione|saison|staffel|temporada)\s*0*(\d{1,2})\b/i;

  // {season, episode, index, length} of the first numbering found in `text`, or null.
  function findNumbering(text) {
    for (const re of PATTERNS) {
      const m = re.exec(text);
      if (m) return { season: Number(m[1]), episode: Number(m[2]), index: m.index, length: m[0].length };
    }
    const e = EPISODE_ONLY.exec(text);
    if (e) {
      const s = SEASON_ONLY.exec(text);
      return { season: s ? Number(s[1]) : 0, episode: Number(e[1]), index: e.index, length: e[0].length };
    }
    return null;
  }

  // Tails that say what the site offers, not what the video is ("Guarda", "Watch online", "Sub ITA").
  const FILLER = new Set(["guarda", "guardare", "watch", "streaming", "stream", "online", "gratis", "free", "hd", "full", "ita",
    "sub", "subita", "eng", "english", "dub", "dubbed", "download", "vedi", "film", "movie", "episode", "episodio", "completo",
    "senza", "registrazione", "in", "su", "on", "for", "now", "4k", "1080p", "720p", "altadefinizione"]);
  const isFiller = (part) => {
    const words = part.toLowerCase().split(/[^a-zà-ÿ0-9]+/).filter(Boolean);
    return words.length > 0 && words.every((w) => FILLER.has(w));
  };

  // Drops "| Site Name" / "- Site Name" tails and the site name itself.
  function stripSite(title, siteName, host) {
    let t = clean(title);
    const names = [siteName, host.replace(/^www\./, "").split(".")[0]].map(clean).filter((n) => n.length > 2);
    for (const sep of [" | ", " - ", " – ", " — ", " • ", " :: ", " | ", " - "]) {
      const parts = t.split(sep);
      if (parts.length < 2) continue;
      const last = parts[parts.length - 1].toLowerCase();
      const first = parts[0].toLowerCase();
      if (names.some((n) => last.includes(n.toLowerCase())) || isFiller(last)) t = parts.slice(0, -1).join(sep);
      else if (names.some((n) => first === n.toLowerCase())) t = parts.slice(1).join(sep);
    }
    return clean(t.replace(/\s*[-–—|:]\s*$/, ""));
  }

  const trimSeps = (s) => clean(s).replace(/^[-–—|:·,.\s]+|[-–—|:·,.\s]+$/g, "");

  // `src`: {ld: [objects], og, twitter, h1, docTitle, siteName, host}. Returns {title, series, season, episode, name}.
  function compose(src) {
    const host = src.host || "";
    const eps = (src.ld || []).filter((o) => /Episode/i.test([].concat(o["@type"] || []).join(" ")));
    const ep = eps[0];
    let series = clean(ep?.partOfSeries?.name || ep?.partOfSeason?.partOfSeries?.name || src.ogSeries || "");
    let season = Number(ep?.partOfSeason?.seasonNumber || ep?.seasonNumber || 0) || 0;
    let episode = Number(ep?.episodeNumber || 0) || 0;
    let name = clean(ep?.name || "");

    const candidates = [ep?.name, ...(src.ld || []).map((o) => o.name), src.og, src.twitter, src.h1, src.docTitle]
      .map((t) => stripSite(t, src.siteName, host))
      .filter(Boolean);

    if (!episode) {
      for (const t of candidates) {
        const n = findNumbering(t);
        if (!n) continue;
        season = season || n.season;
        episode = n.episode;
        if (!series) series = trimSeps(t.slice(0, n.index));
        if (!name) name = trimSeps(t.slice(n.index + n.length));
        break;
      }
    }
    if (series && name && name.toLowerCase() === series.toLowerCase()) name = "";

    const movie = candidates[0] || "";
    let title;
    if (episode) {
      const code = season ? `S${pad(season)}E${pad(episode)}` : `E${pad(episode)}`;
      title = [series, code, name].filter(Boolean).join(" - ");
    } else {
      title = movie;
    }
    return { title: clean(title), series, season, episode, name };
  }

  function collect(doc, loc) {
    const meta = (n) => clean(doc.querySelector(`meta[property="${n}"],meta[name="${n}"]`)?.content);
    const ld = [];
    const take = (o) => {
      if (!o || typeof o !== "object") return;
      if (Array.isArray(o)) return o.forEach(take);
      ld.push(o);
      take(o["@graph"]);
    };
    for (const s of doc.querySelectorAll('script[type="application/ld+json"]')) {
      try { take(JSON.parse(s.textContent)); } catch {}
    }
    return compose({
      ld, host: loc.hostname,
      og: meta("og:title"), twitter: meta("twitter:title"), ogSeries: meta("og:video:series"),
      siteName: meta("og:site_name"),
      h1: clean(doc.querySelector("h1")?.textContent),
      docTitle: doc.title,
    });
  }

  root.fdlMeta = { compose, collect, findNumbering };
})(typeof globalThis !== "undefined" ? globalThis : this);
