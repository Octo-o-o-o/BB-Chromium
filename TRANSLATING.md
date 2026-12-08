# Translating BB-Chromium (`bb10-browser-repair`)

BB-Chromium loads its UI translations, default start-page shortcuts, search-engine defaults, and browser `Accept-Language` header dynamically from bundled JSON files under `app/native/assets/i18n/`.

## Adding a Community Language (e.g. Vietnamese `vi.json`)

1. Copy `app/native/assets/i18n/en.json` to `app/native/assets/i18n/<code >.json` (for example `vi.json`).
2. Update `_meta`:
   ```json
   "_meta": {
     "code": "vi",
     "name": "Vietnamese",
     "native_name": "Tieng Viet",
     "direction": "ltr",
     "http_accept_language": "vi-VN,vi;q=0.9,en;q=0.8",
     "default_search_engine": "google"
   }
   ```
3. Translate any subset (or all) of `strings`. Keep numbered placeholders (`{0}`, `{1}`) intact. Any omitted key automatically falls back to `en.json`.
4. Run `python tools/check_i18n.py` and rebuild the BAR with `python app/build_app.py`.
