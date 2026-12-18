#!/usr/bin/env python3
"""Packs widgets/src/<id>.json + <id>.lua into widgets/<id>.deckwidget"""
import json, os, sys
here = os.path.dirname(os.path.abspath(__file__))
for f in sorted(os.listdir(os.path.join(here, "src"))):
    if not f.endswith(".json"): continue
    wid = f[:-5]
    meta = json.load(open(os.path.join(here, "src", f), encoding="utf-8"))
    meta["deck"] = 1
    meta["script"] = open(os.path.join(here, "src", wid + ".lua"), encoding="utf-8").read()
    out = os.path.join(here, wid + ".deckapp")
    json.dump(meta, open(out, "w", encoding="utf-8"), ensure_ascii=False, indent=2)
    print("packed", out)
    ex = os.path.join(here, "..", "app", "src", "lib", "examples")
    os.makedirs(ex, exist_ok=True)
    json.dump(meta, open(os.path.join(ex, wid + ".json"), "w", encoding="utf-8"), ensure_ascii=False, indent=2)

# the AI prompt in the app embeds the widget spec
import shutil
shutil.copy(os.path.join(here, "..", "WIDGETS.md"), os.path.join(here, "..", "app", "src", "lib", "widget-spec.md"))
