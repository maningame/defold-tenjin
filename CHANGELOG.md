# Changelog

## 1.0.1 — 2026-12-16

- Defold 1.14.2 no longer warns `Extension 'Tenjin' uses deprecated FExtensionOnEvent and ExtensionEvent`: on
  1.14.2 and newer the extension is declared through a register callback and listens to the generic engine events.
  Connect on window focus gained and sending the S2S queue on focus lost and minimized work as before. Defold 1.14.1
  keeps the old declaration.

## 1.0.0 — 2026-12-09

First release, written from scratch. It replaces the `maningame/defold_tenjin` fork of def_tenjin and keeps what the
fork's patches were for.

- Tenjin Android SDK 2.1.0 and iOS SDK 1.21.0 (Swift package) instead of 1.18.0 and a static library from 2020.
- Settings in `game.project`: `sdk_key`, `app_store` (manifest meta-data and `setAppStore` before every connect),
  `cache_events`.
- `connect` on every app activation by the extension itself.
- Calls before `init` wait and go after it instead of being lost.
- Store purchases with the receipt for verification; on iOS the raw receipt of extension-iap now works too.
- `tenjin.purchase_s2s`: purchases past the store go server-to-server (`sdk_version=server`, `customer_user_id`) from
  a queue saved on disk that never sends a purchase twice on its own; events for every step.
- Consent: opt in, opt out, a consent platform (IAB TCF), Google DMA.
- Event values are integers, as in the SDK.
