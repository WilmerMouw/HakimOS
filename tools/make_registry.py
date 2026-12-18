"""Builds the extension registry from extensions/*: registry/index.json, registry/zips/*.zip and registry/<id>.md.
Run after changing an extension (bump its "version" in manifest.json first), then commit the registry folder.
"""
import hashlib, json, pathlib, zipfile

ROOT = pathlib.Path(__file__).resolve().parent.parent
RAW = "https://raw.githubusercontent.com/WilmerMouw/HakimOS/main/registry/"
SKIP = {"settings.json", "state.json", "stats.json", "cover.rgb565"}

reg = ROOT / "registry"
(reg / "zips").mkdir(parents=True, exist_ok=True)
index = []
for d in sorted((ROOT / "extensions").iterdir()):
    mf = d / "manifest.json"
    if not mf.exists():
        continue
    m = json.loads(mf.read_text(encoding="utf8"))
    zp = reg / "zips" / f"{m['id']}-{m['version']}.zip"
    for old in (reg / "zips").glob(f"{m['id']}-*.zip"):
        if old != zp:
            old.unlink()
    with zipfile.ZipFile(zp, "w", zipfile.ZIP_DEFLATED) as z:
        for f in sorted(d.rglob("*")):
            if f.is_file() and f.name not in SKIP:
                z.write(f, f"{m['id']}/{f.relative_to(d).as_posix()}" if False else f.relative_to(d).as_posix())
    data = zp.read_bytes()
    shots = [s for s in m.get("screenshots", []) if (reg / "screenshots" / s).exists()]
    index.append({
        "id": m["id"], "name": m["name"], "version": m["version"], "author": m.get("author", ""),
        "description": m.get("description", ""), "compat": m.get("compat", ""),
        "requires": m.get("requires", ""), "installguide": m.get("installguide", ""),
        "settings": [s.get("label", s.get("key")) for s in m.get("settings", [])],
        "changelog": m.get("changelog", []), "screenshots": [RAW + "screenshots/" + s for s in shots],
        "zip": RAW + "zips/" + zp.name, "sha256": hashlib.sha256(data).hexdigest(), "size": len(data),
    })
    md = [f"# {m['name']}  (v{m['version']})", "", m.get("description", ""), "",
          "## Installeren", "", "Open Studio, kies **Extensie-winkel** en klik op Installeren.", "",
          "## Instellen", "", m.get("installguide", "-"), "",
          "## Vereist", "", m.get("requires", "-"), "",
          "## Compatibel met", "", f"HakimOS {m.get('compat', '')}", ""]
    if m.get("settings"):
        md += ["## Instellingen", ""] + [f"- {s.get('label', s['key'])} (standaard: {s.get('default', '')})" for s in m["settings"]] + [""]
    if shots:
        md += ["## Schermafbeeldingen", ""] + [f"![{m['name']}](screenshots/{s})" for s in shots] + [""]
    md += ["## Wijzigingen", ""] + [f"- **{c['version']}**: {c['notes']}" for c in m.get("changelog", [])] + [""]
    (reg / f"{m['id']}.md").write_text("\n".join(md), encoding="utf8")

(reg / "index.json").write_text(json.dumps({"version": 1, "extensions": index}, indent=1, ensure_ascii=False), encoding="utf8")
rows = ["# HakimOS extensies", "", "Installeer ze via Studio > Extensie-winkel.", "", "| Extensie | Versie | Omschrijving |", "|---|---|---|"]
rows += [f"| [{e['name']}]({e['id']}.md) | {e['version']} | {e['description'][:110]} |" for e in index]
(reg / "README.md").write_text("\n".join(rows) + "\n", encoding="utf8")
print(len(index), "extensies in registry/")
