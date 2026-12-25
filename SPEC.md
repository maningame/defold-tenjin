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
| minimum | API 21 | the SDK 12.0; Defold 1.14.2 builds apps for iOS 15 |

`ads-identifier` 18.3.0 needs minSdk 23, which is why 18.2.0. The SDK finds both Google libraries by
reflection: without them sessions go out with no device ids.

## Settings (`game.project`, section `[tenjin]`)

| Key | Default | Meaning |
|---|---|---|
| `sdk_key` | empty | SDK key of the Tenjin organization. `tenjin.init` fails while it is empty |
| `app_store` | `googleplay` | Android: where the build is installed from, `googleplay`, `amazon` or `other`. Goes both to the `TENJIN_APP_STORE` manifest meta-data and to `setAppStore` before every `connect`, so a broken manifest merge cannot silently turn it into `unspecified` |
| `cache_events` | `1` | Keep events made without network and send them later (`setCacheEventSetting`). The SDK stores the value on the device, so it is applied on every launch, also when off |
| `s2s_retry_unknown` | `0` | Send an unknown S2S purchase once more at the next launch, see "S2S queue" |

`network.ssl_certificates` belongs to the engine, see "TLS".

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
- What the SDK answers to `"cmp"` is the consent (purpose 1 of the TCF string; under GDPR a missing string is a
  refusal). After the consent platform closes the game calls `set_consent("cmp")`.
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
replaces one set earlier; after `init` all three apply at once. A `set_consent(false)` counts for S2S purchases at once,
also before `init`.

### Consent

The same consent rules the SDK, the S2S queue and the advertising id. After `optOut` the SDK sends nothing and clears the
events it has cached.

| Consent | `purchase_s2s` | Queue | Advertising id |
|---|---|---|---|
| not asked yet (before `init`) | taken | waits for `init` | `""` |
| given | taken | sent | read in the background |
| refused or withdrawn | `nil`, reported `no_consent`, nothing is written | nothing is sent, `flush_s2s(true)` included | forgotten |

- Consent is checked before every request. A request already on its way cannot be called back: its answer still counts.
- Each saved purchase remembers whether it was taken with consent. When consent is withdrawn, those stay on the device
  and are sent only if it is given again within 7 days. Purchases taken before the player was asked are dropped by a
  refusal (`s2s_dropped`, `no_consent`) and sent after a "yes". So nothing collected during a refusal is ever sent.
- Consent is not saved: every launch starts as "not asked yet" and `init` brings the answer. `sys.reboot` keeps it.
- Android: the request for the advertising id runs on a thread of its own. Every opt-in and opt-out makes the earlier
  requests out of date, so a late answer cannot bring the id back.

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
tenjin.get_advertising_id()   -- Android: GAID after an opt-in, fetched in the background; otherwise ""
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
tenjin.flush_s2s(force)       -- try now; force (boolean) also sends the unknown ones
```

For purchases that never reach Google Play or the App Store (RuStore Pay, web shop): there is no receipt, so the
SDK path cannot verify them. `purchase_s2s` returns the purchase id once the purchase is on disk. Otherwise it returns
`nil` and the reason, and the purchase is not in the queue, so the call may be repeated: no consent, the file could not
be written, the saved queue could not be read, the queue is full. Invalid fields are a Lua error.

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
- `advertising_id` is empty until the background request for it is done, and on iOS.
- iOS adds `developer_device_id` (identifier for vendor) after `advertising_id`: Tenjin requires it there.
- The api key, the installation, advertising and vendor ids and the customer user id never reach the log or the
  listener: they are masked in the body of the answer too, which may repeat the request.
- Tenjin has **no idempotency key**: every accepted request is a separate row in the raw data, so a repeated
  request doubles the revenue. Everything below follows from this. (`purchase_state` 5, "Duplicate", is a result of
  checking a store receipt; these purchases have none.) Checked against Tenjin's documentation on 2026-12-25.
- The DMA fields of the S2S API (`ad_user_data`, `ad_personalization`) are not sent: their format is not
  documented and the request above is the only one checked against the live endpoint.

### TLS

The request uses the TLS socket of the engine, like `http.request`. **Defold checks the server certificate only when
`network.ssl_certificates` in `game.project` names a PEM file with root certificates**; it is empty by default. Without
it the connection is encrypted, but anyone who can redirect the traffic can read the SDK key and the ids or answer 200
for Tenjin. The extension logs a warning then.

- `/builtins/ca-certificates/cacert.pem` works on 1.14.2. Bob 1.14.1 does not find a file in `/builtins`: copy it into
  the project.
- The setting is for the whole game: `http.request` starts checking certificates too.
- The engine must log `SSL verification enabled` at launch. Up to 1.14.3-beta it passes the file to mbedtls without the
  closing zero byte mbedtls needs, so a small file (a few certificates) may fail with `mbedtls_x509_crt_parse: -0x2180`,
  and then nothing is checked. The full `cacert.pem` loads.
- A certificate that does not pass is "no connection": the purchase stays pending.

## S2S queue

The queue is a file next to the game saves (`sys.get_save_file(<project title>, "tenjin_s2s")`). Each purchase
has a status:

- **pending** — never left the device in a way that could have been recorded; safe to send again.
- **unknown** — a request went out and its fate is unknown: Tenjin may have the purchase. It stays in the queue until it
  expires and is sent again only by `flush_s2s(true)`, a human decision after checking the raw data. With
  `s2s_retry_unknown = 1` it also gets exactly one automatic resend, at the next launch.

The endpoint gives no way to deliver a purchase exactly once. The choice is between losing and doubling revenue, and the
default loses: a lost purchase is in the queue and the listener, a doubled one looks like real money. By the setting:

| What happened | `0` (default) | `1` |
|---|---|---|
| Tenjin recorded the purchase, the answer was lost | right | doubled |
| Tenjin did not record it (5xx) | lost, unless forced | delivered by the resend, if that one gets through |
| 200, but the file could not be updated and the app died | right | doubled |
| the app was killed after the mark, before the request left | lost, unless forced | delivered |

Rules:

1. `purchase_s2s` writes the purchase to the file before returning; when it cannot, the purchase is not taken.
2. Before a request leaves, the purchase is marked unknown and the file is written. If the write fails, the
   request does not leave and `s2s_send` is not reported. A crash during the request therefore leaves an unknown
   purchase, never a pending one. An app that closes normally cuts the request without waiting and saves what became of
   it: pending when nothing was written to the socket.
3. One request at a time, oldest first. Sending waits for `init`, for consent and for the installation id.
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
6. At launch: purchases older than 7 days are dropped and reported. With `s2s_retry_unknown = 1` an unknown purchase
   that has not used its resend becomes pending and is reported `s2s_resend`.
7. At most 50 purchases. For one more the oldest unknown purchase is dropped and reported; without unknown ones the new
   purchase is refused and reported.
8. A purchase has no identity on the Tenjin side, so `flush_s2s(true)` may double a purchase that was recorded. The call
   takes the purchases unknown at that moment, without the one in flight, and sends each once. Later ones need a new call.

### The file

- A write goes to `<file>.tmp`, is synced and renamed over the file. A write cut off midway leaves the old queue. Every
  step is checked. Each purchase takes up to three writes on the game thread: when taken, before the request, after the
  answer. A full queue is 13 KB: 0.7 ms on a desktop SSD, a phone may take several times longer.
- The rename itself is not synced. After a power loss within seconds of a purchase the file may be the previous one: a
  purchase that was already sent may be pending again.
- A file that is there but cannot be opened or read is never written over. Until it can be read (tried every 15 s and at
  every purchase) `purchase_s2s` returns `nil`.
- A file of another format or an empty one is left as it is until the next purchase overwrites it; broken lines are
  dropped. All of it is reported `load_failed`.
- The format is that of 1.0 with one more field, `consent`, which 1.0 skips: going back works too.

Timeouts: 10 s to connect, 15 s to write the request and 15 s for the whole answer. Interim 1xx answers are skipped.
Only the status and up to 300 bytes of the body are kept.

Tenjin marks purchases that arrive more than 3 days late as `Stale` in the raw data (`purchase_state = 6`). They
are kept for 7 days anyway: the raw data still has them.

## Listener events

`listener(self, event, data)`, on the engine thread, from the extension update. Purchase ids are local to the
device.

| Event | Data |
|---|---|
| `s2s_queued` | `id`, `product_id`, `currency`, `quantity`, `price`, `queue` |
| `s2s_restored` | `queue` — purchases left from earlier launches |
| `s2s_resend` | `id`, `product_id`, `attempts`, `error` — an unknown purchase gets its one resend (`s2s_retry_unknown = 1`) |
| `s2s_expired` | `id`, `product_id`, `status`, `attempts` |
| `s2s_dropped` | `id`, `product_id`, `status`, `attempts`, `reason` (`no_consent`, `queue_overflow`) — left the queue unsent, or unknown |
| `s2s_postponed` | `id`, `reason` (`not_initialized`, `no_installation_id`, `no_consent`), `queue`; once per purchase and reason |
| `s2s_send` | `id`, `product_id`, `attempts`, `has_advertising_id`, `has_customer_user_id` |
| `s2s_result` | `id`, `product_id`, `status`, `sent`, `outcome` (`accepted`, `retry`, `rejected`, `stopped`, `unknown`), `time`, `attempts`, `body`, `error` |
| `s2s_error` | `reason` (`queue_overflow`, `no_consent`, `save_failed`, `rejected`, `stopped`, `load_failed`), `id`, `product_id`, `status`, `message` |

`status` is the HTTP status, 0 without one; `sent` tells whether the request reached the socket.
