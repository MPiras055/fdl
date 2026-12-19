#!/usr/bin/env python3
"""Packages the browser extension for a release.

  make-extension.py [--dir OUT_DIR | --zip FILE [--no-key] | --xpi FILE --update-url URL] SOURCE VERSION

--dir   a plain folder (what "Load unpacked" takes; the Linux/Windows installers ship one)
--zip   a zip for Chromium-family browsers (Chrome Web Store, Edge Add-ons, manual install).
        --no-key drops the manifest's fixed "key" (the stores assign their own id and refuse a key
        in some flows; a copy that keeps it has the id fdl's host already trusts: see RELEASING.md).
--xpi   a zip for Firefox (signing is done separately: AMO's `web-ext sign`); the manifest gets
        the self-hosted update address, so Firefox finds new versions by itself.

The manifest's version is set to VERSION (the one in the VERSION file), so the extension, the
app and the release tag cannot drift apart.
"""
import argparse, json, os, shutil, sys, zipfile

FILES = ["manifest.json", "background.js", "content.js", "meta.js", "popup.html", "popup.js", "popup.css"]


def manifest(source, version, *, key=True, update_url=None, firefox=False):
    m = json.load(open(os.path.join(source, "manifest.json")))
    m["version"] = version.split("-")[0]  # browsers accept 1-4 dotted integers only
    if not key:
        m.pop("key", None)
    if firefox:
        m.pop("key", None)  # not a Firefox field
        if update_url:
            m.setdefault("browser_specific_settings", {}).setdefault("gecko", {})["update_url"] = update_url
    return json.dumps(m, indent=2) + "\n"


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--dir"); ap.add_argument("--zip"); ap.add_argument("--xpi")
    ap.add_argument("--no-key", action="store_true"); ap.add_argument("--update-url")
    ap.add_argument("source"); ap.add_argument("version")
    a = ap.parse_args()
    for f in FILES:
        if not os.path.exists(os.path.join(a.source, f)):
            sys.exit(f"missing {f} in {a.source}")
    if a.dir:
        shutil.rmtree(a.dir, ignore_errors=True)
        os.makedirs(a.dir)
        for f in FILES[1:]:
            shutil.copy(os.path.join(a.source, f), a.dir)
        open(os.path.join(a.dir, "manifest.json"), "w").write(manifest(a.source, a.version))
    for path, firefox in ((a.zip, False), (a.xpi, True)):
        if not path:
            continue
        # Fixed timestamps: the same sources give the same bytes.
        with zipfile.ZipFile(path, "w", zipfile.ZIP_DEFLATED) as z:
            def put(name, data):
                zi = zipfile.ZipInfo(name, (2020, 1, 1, 0, 0, 0)); zi.compress_type = zipfile.ZIP_DEFLATED; zi.external_attr = 0o644 << 16
                z.writestr(zi, data)
            put("manifest.json", manifest(a.source, a.version, key=not a.no_key, update_url=a.update_url, firefox=firefox))
            for f in FILES[1:]:
                put(f, open(os.path.join(a.source, f), "rb").read())


main()
