# Tenjin for Defold: behaviour and protocol

This is the contract for the extension: the Lua module (`tenjin/src/tenjin.cpp`), the S2S purchase queue
(`tenjin/src/s2s.cpp`) and the SDK bridges (`bridge_android.cpp` with `TenjinBridge.java`, `bridge_ios.mm`).
The host tests (`test/cases.lua`) and the end-to-end run (`test/e2e.sh`) check it.

## Platforms

The `tenjin` module exists on Android and iOS only, as the Tenjin SDK does. Elsewhere (desktop, web, the
editor) the extension registers nothing, so games keep `if tenjin then`. A test build can add the define
`TENJIN_FAKE_SDK` through an app manifest: then the module also exists on desktop over a stand-in SDK that only
logs, and `tenjin.test_url` replaces the S2S endpoint. Games never set it.

| | Android | iOS |
|---|---|---|
| SDK | `com.tenjin:android-sdk:2.1.0` (Maven Central) | `TenjinSDK` 1.21.0, Swift package, dynamic framework |
| also | `play-services-ads-identifier:18.2.0` (minSdk 21, adds `AD_ID`), `play-services-appset:16.1.0` | |
| minimum | API 21 | iOS 12 |

`ads-identifier` 18.3.0 needs minSdk 23, which is why 18.2.0. The SDK finds both Google libraries by
reflection: without them sessions go out with no device ids.

## Settings (`game.project`, section `[tenjin]`)

| Key | Default | Meaning |
|---|---|---|
| `sdk_key` | empty | SDK key of the Tenjin organization. `tenjin.init` fails while it is empty |
| `app_store` | `googleplay` | Android: where the build is installed from, `googleplay`, `amazon` or `other`. Goes both to the `TENJIN_APP_STORE` manifest meta-data and to `setAppStore` before every `connect`, so a broken manifest merge cannot silently turn it into `unspecified` |
| `cache_events` | `1` | Keep events made without network and send them later (`setCacheEventSetting`). The SDK stores the value on the device, so it is applied on every launch, also when off |

## Lua API

All functions run on the engine thread. Arguments are checked: a wrong type or value is a Lua error, a
condition of the device (full queue) is a return value.

### Start

```lua
tenjin.init({ consent = true })   -- true, false or "cmp"
```

- The first `init` of a process creates the SDK instance (`getInstance` / `initialize`, app store, event cache).
  Then the stored customer user id and Google DMA values are applied, then the consent, then `connect`, then the
  calls buffered before `init` are replayed in order.
- `consent`: `true` → `optIn`, `false` → `optOut`, `"cmp"` → `optInOutUsingCMP` (the SDK reads the IAB TCF
  strings a consent platform left on the device). Required: the extension does not guess consent.
- Returns `true`, or `false` (logged) when the SDK could not be created.
- After `sys.reboot` the game calls `init` again; it applies the consent and connects again, the instance stays.
- `connect` is repeated by the extension on every app activation (window focus gained; `EVENT_ID_ACTIVATEAPP` on
  Defold 1.14.1), as the SDK requires on each resume. The SDK skips repeats within 30 s itself.

```lua
tenjin.set_consent(consent)                          -- same values as in init
tenjin.set_google_dma(ad_personalization, ad_user_data)  -- booleans
tenjin.set_customer_user_id(id)                      -- string; numbers are converted
```

Before `init` the DMA values and the customer user id are stored and applied at `init`, and the consent of `init`
replaces one set earlier; after `init` all three apply at once.

### Events and store purchases

```lua
tenjin.event(name)            -- name: 1..255 bytes
tenjin.event(name, value)     -- value: integer, −2^31..2^31−1
tenjin.purchase({
  product_id = "gold_1",      -- required, 1..255 bytes
  currency = "USD",           -- required, three letters, upper-cased
  price = 0.99,               -- required, unit price, finite, ≥ 0
  quantity = 1,               -- optional, integer 1..1 000 000, default 1
  receipt = t.original_json,  -- optional: Android purchase data, iOS app receipt
  signature = t.signature,    -- optional: Android only
  transaction_id = t.trans_ident, -- optional: iOS only
})
```

- `purchase` goes through the SDK and Tenjin checks the receipt with the store. Android: receipt and signature
  both present → `transaction(…, purchaseData, dataSignature)`, otherwise the unverified `transaction`. iOS:
  transaction id and receipt both present → verified call, otherwise unverified. On iOS extension-iap gives the
  raw receipt bytes: printable ASCII (base64 receipt, StoreKit 2 JWS) goes to `andBase64Receipt:`, anything else
  as `NSData` to `andReceipt:`.
- Unverified purchases show in the dashboard only with "accept unvalidated purchases" switched on in Tenjin.
- Calls before `init` are buffered, at most 100; beyond that they are dropped with a warning.

### Identifiers

```lua
tenjin.get_installation_id()  -- analytics installation id of the SDK, "" before init
tenjin.get_advertising_id()   -- Android: GAID, fetched in the background after init, "" until then; iOS: ""
```

Neither call blocks. The GAID is what Tenjin's "test devices" page asks for.

### S2S purchases

```lua
local id, err = tenjin.purchase_s2s({
  product_id = "gold_1", currency = "RUB", price = 99,  -- as in purchase
  quantity = 1,
  customer_user_id = "42",    -- optional, default: the current customer user id
})
tenjin.set_listener(function(self, event, data) end)  -- nil removes it
tenjin.get_s2s_state()        -- { total, pending, unknown, sending, paused }
tenjin.flush_s2s(force)       -- try now; force also sends the ambiguous ones
```

For purchases that never reach Google Play or the App Store (RuStore Pay, web shop): there is no receipt, so the
SDK path cannot verify them. `purchase_s2s` returns the purchase id, or `nil` and the reason when the queue is
full. Invalid fields are a Lua error.

## S2S protocol

One request per purchase, the same request the games have sent since 12.08.2026:

```
POST https://track.tenjin.com/v0/purchase?api_key=<sdk_key>&analytics_installation_id=…&advertising_id=…
  &customer_user_id=…&bundle_id=…&platform=android&os_version=…&app_version=…&sdk_version=server
  &product_id=…&price=…&quantity=…&currency=…&os_version_release=…&locale=…&device_model=…
Content-Length: 0
```

- Values are percent-encoded (RFC 3986 unreserved characters stay). `sdk_version=server` is what Tenjin support
  asked for S2S purchases. `customer_user_id` is the one stored with the purchase.
- `platform` is `android` or `ios`; `os_version` is the API level on Android and the system version on iOS;
  `os_version_release` is the system version; `app_version` is `versionName` / `CFBundleShortVersionString`;
  `locale` is a BCP 47 tag (`ru-RU`); `price` is formatted with `%.14g`, as Lua prints numbers.
- `advertising_id` is empty when the consent is `false`, or `"cmp"` and the SDK reported no opt-in.
- The api key never reaches the log or the listener.
- Tenjin has **no idempotency key**: every accepted request is a separate row in the raw data, so a repeated
  request doubles the revenue. Everything below follows from this.
- The DMA fields of the S2S API (`ad_user_data`, `ad_personalization`) are not sent: their format is not
  documented and the request above is the only one checked against the live endpoint.

## S2S queue

The queue is a file next to the game saves (`sys.get_save_file(<project title>, "tenjin_s2s")`). Each purchase
has a status:

- **pending** — never left the device in a way that could have been recorded; safe to send again.
- **unknown** — a request went out and its fate is unknown. It gets exactly one automatic resend, at the next
  launch; after that only `flush_s2s(true)`, a human decision after checking the raw data.

Rules:

1. `purchase_s2s` writes the purchase to the file before returning.
2. Before a request leaves, the purchase is marked unknown and the file is written. If the write fails, the
   request does not leave. A crash during the request therefore leaves an unknown purchase, never a pending one.
3. One request at a time, oldest first. Sending waits for `init` and for the installation id.
4. Answers:

| Answer | Purchase | Next |
|---|---|---|
| 2xx | removed | next purchase at once |
| no connection (nothing written to the socket) | pending | retry after a pause |
| 408, 429 | pending | retry after a pause |
| 400, 413, 414, 422 | removed, reported `rejected` | the same request would fail again |
| other 3xx and 4xx (401, 403, 404, …) | pending | sending stops until the next launch or `flush_s2s`, reported |
| no answer after the request was written, 5xx, anything else | unknown | not in this session |

5. Pause after a failure: 15 s, doubling, at most 300 s. App activation, a new purchase, `init` and
   `flush_s2s` try at once (activation and a new purchase do not lift the stop from rule 4).
6. At launch: purchases older than 7 days are dropped and reported; an unknown purchase that has not used its
   resend becomes pending and is reported `s2s_resend`.
7. At most 50 purchases; a purchase beyond that is refused and reported.
8. A purchase has no identity on the Tenjin side, so `flush_s2s(true)` may double a purchase that was recorded.
   With `force`, each unknown purchase is sent once per call.

A file the extension cannot read (another format) is left as it is until the next purchase overwrites it; broken
lines are dropped. Both are reported `load_failed`.

Timeouts: 10 s to connect, 15 s to write the request and to read the answer. Only the status line and up to
300 bytes of the body are kept.

Tenjin marks purchases that arrive more than 3 days late as `Stale` in the raw data (`purchase_state = 6`). They
are kept for 7 days anyway: the raw data still has them.

## Listener events

`listener(self, event, data)`, on the engine thread, from the extension update. Purchase ids are local to the
device.

| Event | Data |
|---|---|
| `s2s_queued` | `id`, `product_id`, `currency`, `quantity`, `price`, `queue` |
| `s2s_restored` | `queue` — purchases left from earlier launches |
| `s2s_resend` | `id`, `product_id`, `attempts`, `error` — an unknown purchase gets its one resend |
| `s2s_expired` | `id`, `product_id`, `status`, `attempts` |
| `s2s_postponed` | `id`, `reason` (`not_initialized`, `no_installation_id`), `queue`; once per purchase and reason |
| `s2s_send` | `id`, `product_id`, `attempts`, `has_advertising_id`, `has_customer_user_id` |
| `s2s_result` | `id`, `product_id`, `status`, `sent`, `outcome` (`accepted`, `retry`, `rejected`, `stopped`, `unknown`), `time`, `attempts`, `body`, `error` |
| `s2s_error` | `reason` (`queue_overflow`, `save_failed`, `rejected`, `stopped`, `load_failed`), `id`, `product_id`, `status`, `message` |

`status` is the HTTP status, 0 without one; `sent` tells whether the request reached the socket.
