<p align="center">
  <img alt="Tenjin SDK for Defold" src=".github/media/banner.png" width="100%">
</p>

<p align="center">
  <a href="https://github.com/maningame/defold-tenjin/releases"><img alt="Release" src="https://img.shields.io/github/v/release/maningame/defold-tenjin?style=flat-square&label=release&color=FFD100"></a>
  <img alt="Defold 1.14.1+" src="https://img.shields.io/badge/Defold-1.14.1%2B-111314?style=flat-square">
  <img alt="Android, iOS" src="https://img.shields.io/badge/platform-Android%20%7C%20iOS-111314?style=flat-square">
  <img alt="MIT" src="https://img.shields.io/badge/license-MIT-111314?style=flat-square">
</p>

<p align="center"><b>English</b> · <a href="README.ru.md">Русский</a></p>

[Tenjin](https://tenjin.com) attribution for Defold: installs, sessions, custom events and purchases on Android and
iOS. Store purchases go through the SDK with the receipt, so Tenjin verifies them. Purchases that bypass the store
(RuStore Pay, a web shop) go server-to-server from a queue saved on disk that by default never sends a purchase twice on
its own: Tenjin has no idempotency key, and a repeated request doubles the revenue.

> [!NOTE]
> Unofficial package of the [Tenjin SDK](https://github.com/tenjin). Not affiliated with Tenjin.

| | |
|---|---|
| SDK | Android `com.tenjin:android-sdk:2.1.0`, iOS `TenjinSDK` 1.21.0 (Swift package) |
| Defold | 1.14.1 and newer |
| Platforms | Android (API 21+), iOS (the SDK 12+, apps built with Defold 1.14.2 iOS 15+) · there is no `tenjin` module elsewhere |
| Requires | nothing: Gradle and the build server bring the SDKs |

## Install

Add to `game.project` → **Project → Dependencies**, then **Project → Fetch Libraries**:

```ini
https://github.com/maningame/defold-tenjin/archive/refs/tags/1.1.1.zip
```

## Quick start

```lua
if tenjin then
    tenjin.set_customer_user_id(player_id)
    tenjin.init({ consent = true })  -- or false, or "cmp"

    tenjin.event("tutorial_complete")
    tenjin.event("levelup", 5)
end
```

`init` connects, and the extension connects again on every return to the app, as the SDK requires. Calls made
before `init` wait and go after it.

## Setup

`game.project`, section `[tenjin]` (Tenjin in the editor):

| Key | Default | |
|---|---|---|
| `sdk_key` | | SDK key of your Tenjin organization. Required |
| `app_store` | `googleplay` | Android: where the build is installed from — `googleplay`, `amazon` or `other`. Not how players pay |
| `cache_events` | `1` | Keep events made without network and send them later |
| `s2s_retry_unknown` | `0` | Send an S2S purchase left without a clear answer once more at the next launch. May double its revenue |

S2S purchases also need the root certificates in the `[network]` section, otherwise Defold does not check who answers:

```ini
[network]
ssl_certificates = /builtins/ca-certificates/cacert.pem
```

It applies to every `https` request of the game. The engine logs `SSL verification enabled` at launch; make sure it does, and
that an S2S purchase still gets `s2s_result` with `accepted` on a device: with a certificate that does not pass it waits as
if there were no network.
On Defold 1.14.1 copy the file into the project. More in [SPEC.md](SPEC.md#tls).


- **Android.** The extension adds `INTERNET`, `ACCESS_NETWORK_STATE` and `AD_ID`, and the Google advertising id and
  App Set libraries the SDK reads by reflection. Minimum API 21.
- **iOS.** The SDK comes as a Swift package through the build server and brings its privacy manifest. The extension
  does not ask for App Tracking Transparency and does not set SKAdNetwork conversion values.
- **Consent.** `consent = "cmp"` reads the IAB TCF consent a consent platform stored on the device; call
  `tenjin.set_consent("cmp")` when the platform closes. A refusal stops everything: the SDK, S2S purchases and the
  advertising id. New S2S purchases are then not taken, those taken with consent wait on the device up to 7 days and go
  only if the player agrees again. Google DMA values
  for players in the EEA: `tenjin.set_google_dma(ad_personalization, ad_user_data)`.

## Purchases

Through the store, verified by Tenjin with the receipt. With [extension-iap](https://github.com/defold/extension-iap)
the fields map like this:

```lua
-- Android: purchase data and signature
tenjin.purchase({ product_id = t.ident, currency = "USD", price = 0.99,
    receipt = t.original_json, signature = t.signature })

-- iOS: transaction id and the app receipt (raw bytes as extension-iap gives them, or base64)
tenjin.purchase({ product_id = t.ident, currency = "USD", price = 0.99,
    receipt = t.receipt, transaction_id = t.trans_ident })
```

Without a receipt a purchase is reported unverified and shows in the dashboard only if Tenjin is set to accept
unvalidated purchases.

Past the store — no receipt, straight to Tenjin's S2S endpoint:

```lua
tenjin.set_listener(function(self, event, data)
    print(event, data.product_id, data.outcome or data.reason or "")
end)

local id, err = tenjin.purchase_s2s({ product_id = "gold_1", currency = "RUB", price = 99 })
```

With an `id` the purchase is on disk. With `nil` it was not taken — no consent, the file could not be written, the queue is
full — and the call may be repeated. One request at a time, oldest first, after `init` and once the SDK has an
installation id. A purchase whose request left without a clear answer (5xx, no answer) is **unknown**: Tenjin may have it,
and only `tenjin.flush_s2s(true)` sends it again, a decision for someone who has checked Tenjin's raw data. Delivery
exactly once is not possible with this endpoint: by default a purchase may be lost but not doubled, `s2s_retry_unknown = 1`
trades one for the other. Answers 400/413/414/422 drop the purchase; 401/403/404 stop sending until the next launch;
no connection, 408 and 429 retry after 15 s, doubling to 5 minutes. Purchases older than 7 days are dropped. All of
it reaches the listener: `s2s_queued`, `s2s_send`, `s2s_result`, `s2s_postponed`, `s2s_resend`, `s2s_restored`,
`s2s_expired`, `s2s_dropped`, `s2s_error`. The details are in [SPEC.md](SPEC.md).

## API

| Function | What it does |
|---|---|
| `tenjin.init({ consent })` | Starts the SDK, applies the consent, connects, sends the waiting calls |
| `tenjin.set_consent(consent)` | `true`, `false` or `"cmp"` after `init` |
| `tenjin.set_google_dma(ad_personalization, ad_user_data)` | Google DMA consent |
| `tenjin.set_customer_user_id(id)` | Your user id for Tenjin |
| `tenjin.event(name [, value])` | Custom event, the value is an integer |
| `tenjin.purchase(purchase)` | Store purchase, verified with the receipt |
| `tenjin.purchase_s2s(purchase)` | Purchase past the store, through the S2S queue |
| `tenjin.set_listener(fn)` | S2S queue events |
| `tenjin.get_s2s_state()` | `total`, `pending`, `unknown`, `sending`, `paused` |
| `tenjin.flush_s2s([force])` | Try now; `force` (a boolean) also sends the purchases unknown at the moment |
| `tenjin.get_installation_id()` | Analytics installation id of the SDK |
| `tenjin.get_advertising_id()` | Android GAID after an opt-in, what Tenjin's test devices page asks for |

Editor hints: `tenjin/api/tenjin.script_api`.

## Upgrading from 1.0

Change the tag; the saved queue is read as it is. What to look at in the game:

- Purchases with an unknown outcome are not resent at the next launch any more. For the old behaviour set
  `s2s_retry_unknown = 1`.
- Without consent `purchase_s2s` returns `nil`. Purchases saved by 1.0 have no consent on record: `init` with a refusal
  drops them, with a consent sends them.
- `purchase_s2s` may return `nil` where 1.0 returned an id and lost the purchase: check the result.
- `flush_s2s("true")` and `flush_s2s(1)` are errors now.
- The listener gets a new event, `s2s_dropped`, and new reasons `no_consent`.
- Set `network.ssl_certificates`.

## Coming from def_tenjin

| def_tenjin | defold-tenjin |
|---|---|
| `tenjin.init(key, consent, app_store)` | `tenjin.init({ consent = … })`; key and store in `[tenjin]` |
| `tenjin.connect()` on focus | nothing: the extension connects on every activation |
| `tenjin.set_cache_event_setting(true)` | `[tenjin] cache_events` |
| `tenjin.custom_event(name)` | `tenjin.event(name)` |
| `tenjin.custom_event_with_value(name, "5")` | `tenjin.event(name, 5)` |
| `tenjin.purchase_event(id, cur, qty, price, tid, receipt, sig)` | `tenjin.purchase({ … })` |
| `tenjin.purchase_event_non_validated(…)` | `tenjin.purchase_s2s({ … })` |
| `tenjin.get_analytics_installation_id()` | `tenjin.get_installation_id()` |

## Tests

`test/host.sh` runs the extension as a Lua module with the engine, the SDK and the network replaced by mocks (Lua
5.1, LuaJIT, ASan and UBSan), and once more on the extension declaration and app events of Defold 1.14.1.
`test/java.sh` compiles the Java bridge against the real SDK, checks every JNI signature and runs the consent and
advertising id logic on a JVM. `test/e2e.sh` adds an end-to-end run of the example on headless Linux over a stand-in SDK
against a mock S2S server, TLS and closing the app included; `test/e2e.sh arm64-ios` builds for a phone.

## License

MIT © Maningame. Made by [Maningame](https://github.com/maningame) ·
[all our Defold extensions](https://defold.com/authors/maningame/)

<sub>Android robot in the banner is reproduced from work created and shared by Google, CC BY 3.0.</sub>
