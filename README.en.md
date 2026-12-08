# BB-Chromium (Chromium 120 for BlackBerry 10)

Native BlackBerry 10 Cascades shell driving Chromium 120 with a built-in Shadowsocks / AnyTLS proxy sidecar and community-extensible multi-language support.

## Internationalization

- English (`en.json`, default fallback — Google search & `en-US,en;q=0.9` `Accept-Language`) and Simplified Chinese (`zh.json`) are bundled in `app/native/assets/i18n/`.
- Drop any `<lang>.json` pack into `app/native/assets/i18n/` and rebuild; it appears automatically in the in-app **Language** picker without C++/QML changes. See [TRANSLATING.md](TRANSLATING.md).

## Building & Testing

```sh
python tools/check_i18n.py
node tests/address.test.js
node tests/page.test.js
python app/native/proxy/run_host_tests.py
python app/build_app.py
```
