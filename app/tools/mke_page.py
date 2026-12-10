# SPDX-License-Identifier: MPL-2.0
# Copyright (C) 2026 pourover
"""The MKE-P37 install page: fm1-base's web installer (base/web/installer.html) for TOMBA-1's MKE-P37 package.

  python3 app/tools/mke_page.py app/build/mke/tomba-mke-X.Y.fwsc X.Y SITE_DIR

writes SITE_DIR/mke/index.html and SITE_DIR/firmware/tomba-X.Y-smk37-mke.fwsc. The page is the FM-1's installer
with the keyboard's words, its stock port name (MKE-P37-Private) among the ones asked, no m-bootloader (an FM-1 boot
loader), no backup page and no stock section (M-VAVE's own firmware for the MKE-P37 goes back with M-UPGRADE)."""
import json
import re
import sys
from pathlib import Path

BASE = Path(__file__).resolve().parents[2] / "base"
sys.path.insert(0, str(BASE / "tools"))
from make_site import product_of, strip_module  # noqa: E402

TEXT_EN = {
    "brick": "If the keyboard no longer starts:",
    "bricklink": "TOMBA-1 on the MKE-P37: the way back",
    "back": "To go back to M-VAVE's own firmware, use M-VAVE's updater, M-UPGRADE, with the MKE-P37's firmware, from:",
}
TEXT_JA = {
    "brick": "キーボードが起動しなくなった場合:",
    "bricklink": "MKE-P37 版 TOMBA-1 の戻し方（英語）",
    "back": "M-VAVE の純正ファームウェアに戻すには、M-VAVE のアップデーター M-UPGRADE で MKE-P37 用ファームウェアを書き込みます。ダウンロード:",
}
GUIDE = "https://github.com/pour-over/tomba-fm1/blob/main/docs/MKE-P37.md"


def main(pkg, version, out):
    pkg, out = Path(pkg), Path(out)
    raw = pkg.read_bytes()
    product = product_of(raw)
    if not re.fullmatch(r"MKE-P37_71\d{6}", product):
        raise SystemExit(f"{pkg}: identity {product!r}: make a release build (./build.sh --release X.Y --board mke)")
    if b"FELUCCA-LOADER-1" not in raw:
        raise SystemExit(f"{pkg}: no update loader in it")
    name = f"tomba-{version}-smk37-mke.fwsc"
    (out / "mke").mkdir(parents=True, exist_ok=True)
    (out / "firmware").mkdir(parents=True, exist_ok=True)
    (out / "firmware" / name).write_bytes(raw)

    html = (BASE / "web" / "installer.html").read_text(encoding="utf-8")
    lines = html.split("\n")
    script_at = next(i for i, l in enumerate(lines) if l.startswith("const TEXT = {"))
    text_end = next(i for i in range(script_at, len(lines)) if lines[i] == "};")
    for i, l in enumerate(lines):                   # the words: the page and its text tables, not its code
        if i < script_at and "<script" not in l or script_at <= i <= text_end:
            if "stocklink" in l or "trademarks" in l:
                continue
            l = l.replace("the FM-1's", "the keyboard's").replace("The FM-1's", "The keyboard's")
            l = l.replace("the FM-1", "the keyboard").replace("The FM-1", "The keyboard")
            l = l.replace("an FM-1", "a keyboard").replace("FM-1", "MKE-P37")
            lines[i] = l
    html = "\n".join(lines)
    for table, words in (("ja", TEXT_JA), ("en", TEXT_EN)):
        start = html.index(f"\n  {table}: {{")
        for key, val in words.items():
            m = re.compile(r"\n    " + key + r': "(?:[^"\\]|\\.)*",').search(html, start)
            if not m:
                raise SystemExit(f"installer.html: no {table}.{key}")
            html = html[:m.start()] + f"\n    {key}: {json.dumps(val, ensure_ascii=False)}," + html[m.end():]
    html = html.replace('href="https://github.com/hugelton/felucca-bsp/tree/main/tools" data-t="bricklink"',
                        f'href="{GUIDE}#back-to-m-vaves-firmware" data-t="bricklink"')
    html = html.replace('<h2 data-t="stockh">', '<div hidden>\n  <h2 data-t="stockh">', 1)
    stockgo = html.index('id="stockgo"')
    html = html[:html.index("</p>", stockgo) + 4] + "\n  </div>" + html[html.index("</p>", stockgo) + 4:]
    html = html.replace("M-VAVE and FM-1 are trademarks", "M-VAVE, SMK-37, EROK and MKE-P37 are trademarks")

    lib = "\n".join(strip_module((BASE / "web" / f).read_text(encoding="utf-8"))
                    for f in ("fm1ports.js", "fm1pkg.js", "fm1ota.js"))
    if lib.count("PORT_NAMES = [") != 1:
        raise SystemExit("fm1ports.js: PORT_NAMES not found once")
    lib = lib.replace("PORT_NAMES = [", 'PORT_NAMES = ["mke-p37-private", ', 1)
    meta = json.dumps({"version": version, "product": product, "pkg": "../firmware/" + name,
                       "backup": False, "res": None, "boot": None})
    repo = "https://github.com/pour-over/tomba-fm1"
    for key, val in (("RES", "TOMBA's data"), ("RES_JA", "TOMBA のデータ"), ("NAME", "TOMBA-1"), ("REPO", repo),
                     ("REPO_SHORT", repo.split("://")[1]), ("LICENSE", "GPL-3.0 (this package)"),
                     ("CREDITS", " The keyboard's input driver and screen wiring come from DUELL, OberVave and "
                                 "genkigenki's SMK-37 port of Felucca (GPL-3.0).")):
        html = html.replace("{{" + key + "}}", val)
    html = html.replace("<h1>Install TOMBA-1</h1>", "<h1>Install TOMBA-1 on the MKE-P37</h1>")
    html = html.replace("/*LIB*/", lib).replace("/*META*/", meta).replace("/*APP*/", "null")
    (out / "mke" / "index.html").write_text(html, encoding="utf-8")
    print(f"mke page: {out / 'mke' / 'index.html'} ({product}), firmware/{name} ({len(raw)} B)")


if __name__ == "__main__":
    if len(sys.argv) != 4:
        sys.exit(__doc__)
    main(*sys.argv[1:4])
