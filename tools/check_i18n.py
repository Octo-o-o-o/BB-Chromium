#!/usr/bin/env python3
"""Validate BB-Chromium i18n language packs and community drop-in compatibility."""
import json
import re
import sys
import tempfile
import shutil
from pathlib import Path

ROOT = Path(__file__).resolve().parents[1]
I18N_DIR = ROOT / "app" / "native" / "assets" / "i18n"
PLACEHOLDER_RE = re.compile(r"\{(\d+)\}")


def validate_pack(path: Path, ref_keys: set[str], ref_placeholders: dict[str, set[str]]) -> list[str]:
    errors = []
    try:
        data = json.loads(path.read_text(encoding="utf-8"))
    except Exception as exc:
        return [f"{path.name}: invalid JSON ({exc})"]
    meta = data.get("_meta")
    strings = data.get("strings")
    if not isinstance(meta, dict):
        errors.append(f"{path.name}: missing _meta object")
        return errors
    if not isinstance(strings, dict):
        errors.append(f"{path.name}: missing strings object")
        return errors
    for req in ("code", "name", "native_name", "direction", "http_accept_language", "default_search_engine"):
        val = meta.get(req)
        if not isinstance(val, str) or not val.strip():
            errors.append(f"{path.name}: _meta.{req} must be a non-empty string")
    if meta.get("code") != path.stem:
        errors.append(f"{path.name}: _meta.code ({meta.get('code')!r}) must match filename stem {path.stem!r}")

    keys = set(strings.keys())
    if path.stem == "zh":
        missing = ref_keys - keys
        extra = keys - ref_keys
        if missing:
            errors.append(f"{path.name}: missing keys vs en.json: {sorted(missing)}")
        if extra:
            errors.append(f"{path.name}: extra keys vs en.json: {sorted(extra)}")
    for k, v in strings.items():
        if not isinstance(v, str):
            errors.append(f"{path.name}: key {k!r} value must be string")
            continue
        if k in ref_placeholders:
            ph = set(PLACEHOLDER_RE.findall(v))
            if ph != ref_placeholders[k]:
                errors.append(f"{path.name}: key {k!r} placeholders {sorted(ph)} != expected {sorted(ref_placeholders[k])}")
    return errors


def main() -> int:
    en_path = I18N_DIR / "en.json"
    if not en_path.is_file():
        print(f"FAIL: missing canonical pack {en_path}")
        return 1
    en_data = json.loads(en_path.read_text(encoding="utf-8"))
    en_strings = en_data.get("strings", {})
    ref_keys = set(en_strings.keys())
    ref_placeholders = {k: set(PLACEHOLDER_RE.findall(v)) for k, v in en_strings.items() if isinstance(v, str)}

    packs = sorted(I18N_DIR.glob("*.json"))
    all_errors = []
    for p in packs:
        all_errors.extend(validate_pack(p, ref_keys, ref_placeholders))

    # Verify a partial community translation pack (e.g. vi.json) validates cleanly and falls back to en
    with tempfile.TemporaryDirectory() as tmp:
        vi_path = Path(tmp) / "vi.json"
        vi_pack = {
            "_meta": {
                "code": "vi",
                "name": "Vietnamese",
                "native_name": "Tieng Viet",
                "direction": "ltr",
                "http_accept_language": "vi-VN,vi;q=0.9,en;q=0.8",
                "default_search_engine": "google",
            },
            "strings": {
                "address_placeholder": "Tim kiem hoac nhap URL",
                "menu_title": "BB-Chromium Menu",
            },
        }
        vi_path.write_text(json.dumps(vi_pack, ensure_ascii=False), encoding="utf-8")
        vi_errors = validate_pack(vi_path, ref_keys, ref_placeholders)
        all_errors.extend(vi_errors)

    # Check source files have zero unintended non-ASCII UI literals
    for rel in (
        "app/native/proxy/yaml_subset.cc",
        "app/native/proxy/subscription.cc",
        "app/native/proxy/netcheck.cc",
        "app/native/proxy/sidecar_main.cc",
        "app/native/src/engine.cpp",
        "app/native/src/proxycontroller.cpp",
        "app/native/assets/main.qml",
    ):
        txt = (ROOT / rel).read_text(encoding="utf-8")
        for idx, line in enumerate(txt.splitlines(), 1):
            if any(ord(c) > 127 for c in line):
                # Allow benign typography symbols (bullets/stars/checkmarks/ellipsis/arrows/dots) in QML
                cleaned = re.sub(r"[✓●★☆▾·…⏱]", "", line)
                if any(ord(c) > 127 for c in cleaned):
                    all_errors.append(f"{rel}:{idx}: unexpected non-ASCII literal: {line.strip()[:100]}")

    if all_errors:
        for err in all_errors:
            print("FAIL:", err)
        return 1

    print(f"OK: bb10-browser-repair i18n validated ({len(packs)} packs, {len(ref_keys)} keys)")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
