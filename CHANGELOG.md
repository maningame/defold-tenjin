# Changelog

## 1.1.1 — 2026-12-25

The manifest of the extension now names the SDK versions of the game. Without them Android added `READ_PHONE_STATE`,
`READ_EXTERNAL_STORAGE` and `WRITE_EXTERNAL_STORAGE` to every game with the extension; it needs none of them. A game that
removed them in its own manifest can drop that.

## 1.1.0 — 2026-12-25

S2S purchases follow the player's consent and no longer go out twice on their own. The Lua API and the queue file stay
compatible; see "Upgrading from 1.0" in the README.

**Changed**

- An S2S purchase with an unknown outcome (5xx, no answer) is no longer sent again at the next launch: Tenjin cannot
  tell a repeat from a new purchase. `[tenjin] s2s_retry_unknown = 1` brings the one automatic resend back,
  `tenjin.flush_s2s(true)` works as before.
- Without consent nothing goes to the S2S endpoint. `consent = false`, or `"cmp"` with a refusal, stopped only the SDK
  before. `purchase_s2s` then returns `nil`; purchases taken with consent wait for it to come back.
- `purchase_s2s` returns `nil` and the reason when the purchase could not be written to disk, instead of an id.
- `flush_s2s` accepts only a boolean or nothing: `"false"` and `0` used to force a resend.
- A full queue gives up its oldest unknown purchase for a new one. New event `s2s_dropped`.

**Fixed**

- Android: the advertising id is read only after an opt-in and forgotten on an opt-out, also when the request for it
  ends later.
- `flush_s2s(true)` covers the purchases unknown at the call, each once. A purchase made later could be sent twice.
- A queue file that cannot be read for the moment is no longer taken for an empty one and overwritten.
- `s2s_send` is reported only for a request that really leaves.
- Closing the app no longer waits up to 10 s for a connection, and a request that had not left stays pending.
- A server that sends its answer byte by byte cannot hold the queue past the 15 s limit; a complete answer is taken at
  once, without waiting for the server to close.
- The body of an answer goes to the log and the listener without the SDK key and the player's ids.
- iOS: S2S requests carry `developer_device_id`, which Tenjin requires there.
- Prices stay right when a library switches the C locale to a decimal comma.
- A warning in the log when `network.ssl_certificates` is empty: Defold then does not check the server certificate.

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
