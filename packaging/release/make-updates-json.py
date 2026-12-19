#!/usr/bin/env python3
"""Writes updates.json, the file Firefox polls (the add-on's `update_url`) to find new versions
of the self-hosted, signed add-on.

  make-updates-json.py VERSION XPI_FILE DOWNLOAD_URL > updates.json
"""
import hashlib, json, sys

version, xpi, url = sys.argv[1:4]
digest = hashlib.sha256(open(xpi, "rb").read()).hexdigest()
print(json.dumps({"addons": {"fdl@fdl.local": {"updates": [
    {"version": version.split("-")[0], "update_link": url, "update_hash": "sha256:" + digest}]}}}, indent=2))
