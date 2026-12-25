<p align="center">
  <img alt="Tenjin SDK for Defold" src=".github/media/banner.png" width="100%">
</p>

<p align="center">
  <a href="https://github.com/maningame/defold-tenjin/releases"><img alt="Release" src="https://img.shields.io/github/v/release/maningame/defold-tenjin?style=flat-square&label=release&color=FFD100"></a>
  <img alt="Defold 1.14.1+" src="https://img.shields.io/badge/Defold-1.14.1%2B-111314?style=flat-square">
  <img alt="Android, iOS" src="https://img.shields.io/badge/platform-Android%20%7C%20iOS-111314?style=flat-square">
  <img alt="MIT" src="https://img.shields.io/badge/license-MIT-111314?style=flat-square">
</p>

<p align="center"><a href="README.md">English</a> · <b>Русский</b></p>

Атрибуция [Tenjin](https://tenjin.com) для Defold: установки, сессии, свои события и покупки на Android и iOS.
Покупки в сторе идут через SDK вместе с чеком, и Tenjin их проверяет. Покупки мимо стора (RuStore Pay, веб-магазин)
уходят server-to-server из очереди на диске, которая по умолчанию сама не отправит покупку дважды: ключа
идемпотентности у Tenjin нет, и повторный запрос удваивает выручку.

> [!NOTE]
> Неофициальная упаковка [Tenjin SDK](https://github.com/tenjin). С Tenjin не связана.

| | |
|---|---|
| SDK | Android `com.tenjin:android-sdk:2.1.0`, iOS `TenjinSDK` 1.21.0 (Swift-пакет) |
| Defold | 1.14.1 и новее |
| Платформы | Android (API 21+), iOS (сам SDK 12+, приложения на Defold 1.14.2 — iOS 15+) · на остальных модуля `tenjin` нет |
| Зависимости | нет: SDK приносят Gradle и сборщик |

## Установка

В `game.project` → **Project → Dependencies**, затем **Project → Fetch Libraries**:

```ini
https://github.com/maningame/defold-tenjin/archive/refs/tags/1.1.1.zip
```

## Быстрый старт

```lua
if tenjin then
    tenjin.set_customer_user_id(player_id)
    tenjin.init({ consent = true })  -- или false, или "cmp"

    tenjin.event("tutorial_complete")
    tenjin.event("levelup", 5)
end
```

`init` подключается к Tenjin, а при каждом возврате в приложение расширение подключается снова, как требует SDK.
Вызовы до `init` ждут и уходят после него.

## Настройка

`game.project`, раздел `[tenjin]` (Tenjin в редакторе):

| Ключ | По умолчанию | |
|---|---|---|
| `sdk_key` | | SDK-ключ организации в Tenjin. Обязателен |
| `app_store` | `googleplay` | Android: откуда установлена сборка — `googleplay`, `amazon` или `other`. Не то, чем платят |
| `cache_events` | `1` | Копить события без сети и отправлять позже |
| `s2s_retry_unknown` | `0` | Отправить S2S-покупку, оставшуюся без ясного ответа, ещё раз при следующем запуске. Может удвоить её выручку |

S2S-покупкам нужны ещё корневые сертификаты в разделе `[network]`, иначе Defold не проверяет, кто отвечает:

```ini
[network]
ssl_certificates = /builtins/ca-certificates/cacert.pem
```

Настройка действует на все `https`-запросы игры. При запуске движок пишет в лог `SSL verification enabled` — убедитесь,
что строка есть и что S2S-покупка на
устройстве получает `s2s_result` с `accepted`: если сертификат не сойдётся, она будет ждать, как без сети. На Defold 1.14.1 файл надо скопировать в проект. Подробнее — в [SPEC.md](SPEC.md#tls).


- **Android.** Расширение добавляет разрешения `INTERNET`, `ACCESS_NETWORK_STATE` и `AD_ID`, а также библиотеки
  Google advertising id и App Set: SDK находит их рефлексией. Минимум — API 21.
- **iOS.** SDK приходит Swift-пакетом через сборщик и приносит свой privacy manifest. Расширение не запрашивает App
  Tracking Transparency и не ставит conversion value SKAdNetwork.
- **Согласие.** `consent = "cmp"` читает согласие IAB TCF, которое оставила на устройстве платформа согласия; когда её
  окно закрылось, вызовите `tenjin.set_consent("cmp")`. Отказ останавливает всё: SDK, S2S-покупки и рекламный id. Новые
  S2S-покупки тогда не принимаются, а принятые при согласии ждут на устройстве до 7 дней и уйдут, только если игрок снова
  согласится.
  Значения Google DMA для игроков из ЕЭЗ: `tenjin.set_google_dma(ad_personalization, ad_user_data)`.

## Покупки

Через стор — Tenjin проверяет их по чеку. С [extension-iap](https://github.com/defold/extension-iap) поля такие:

```lua
-- Android: данные покупки и подпись
tenjin.purchase({ product_id = t.ident, currency = "USD", price = 0.99,
    receipt = t.original_json, signature = t.signature })

-- iOS: id транзакции и чек приложения (сырые байты, как их отдаёт extension-iap, или base64)
tenjin.purchase({ product_id = t.ident, currency = "USD", price = 0.99,
    receipt = t.receipt, transaction_id = t.trans_ident })
```

Без чека покупка уходит непроверенной и видна в дашборде, только если в Tenjin включён приём непроверенных покупок.

Мимо стора — без чека, прямо в S2S-эндпоинт Tenjin:

```lua
tenjin.set_listener(function(self, event, data)
    print(event, data.product_id, data.outcome or data.reason or "")
end)

local id, err = tenjin.purchase_s2s({ product_id = "gold_1", currency = "RUB", price = 99 })
```

Есть `id` — покупка на диске. `nil` — не принята: нет согласия, файл не записался, очередь полна; вызов можно повторить.
Запросы идут по одному, старые первыми, после `init` и когда у SDK есть id установки. Покупка, чей запрос ушёл и остался
без ясного ответа (5xx, нет ответа), — **неизвестная**: она уже может быть у Tenjin, и ещё раз её отправит только
`tenjin.flush_s2s(true)`, решение человека, сверившего сырые данные Tenjin. Доставить ровно один раз этот эндпоинт не
позволяет: по умолчанию покупка может потеряться, но не удвоиться, `s2s_retry_unknown = 1` меняет одно на другое.
Ответы 400/413/414/422 выбрасывают покупку; 401/403/404 останавливают отправку до следующего запуска; без связи, 408
и 429 — повтор через 15 с, с удвоением до 5 минут. Покупки старше 7 дней выбрасываются. Всё это приходит в слушатель:
`s2s_queued`, `s2s_send`, `s2s_result`, `s2s_postponed`, `s2s_resend`, `s2s_restored`, `s2s_expired`, `s2s_dropped`,
`s2s_error`. Подробности — в [SPEC.md](SPEC.md).

## API

| Функция | Что делает |
|---|---|
| `tenjin.init({ consent })` | Запускает SDK, применяет согласие, подключается, отправляет ждущие вызовы |
| `tenjin.set_consent(consent)` | `true`, `false` или `"cmp"` после `init` |
| `tenjin.set_google_dma(ad_personalization, ad_user_data)` | Согласие Google DMA |
| `tenjin.set_customer_user_id(id)` | Ваш id игрока для Tenjin |
| `tenjin.event(name [, value])` | Своё событие, значение — целое |
| `tenjin.purchase(purchase)` | Покупка в сторе, проверяется по чеку |
| `tenjin.purchase_s2s(purchase)` | Покупка мимо стора, через очередь S2S |
| `tenjin.set_listener(fn)` | События очереди S2S |
| `tenjin.get_s2s_state()` | `total`, `pending`, `unknown`, `sending`, `paused` |
| `tenjin.flush_s2s([force])` | Попробовать сейчас; `force` (boolean) шлёт и покупки, неизвестные на этот момент |
| `tenjin.get_installation_id()` | Id установки в SDK |
| `tenjin.get_advertising_id()` | GAID на Android после согласия — его просит страница тестовых устройств Tenjin |

Подсказки редактора: `tenjin/api/tenjin.script_api`.

## Обновление с 1.0

Поменяйте тег; сохранённая очередь читается как есть. Что проверить в игре:

- Покупки с неизвестным исходом при следующем запуске больше не повторяются. Прежнее поведение —
  `s2s_retry_unknown = 1`.
- Без согласия `purchase_s2s` возвращает `nil`. У покупок, сохранённых версией 1.0, отметки о согласии нет: `init` с
  отказом их выбросит, с согласием — отправит.
- `purchase_s2s` может вернуть `nil` там, где 1.0 возвращала id и теряла покупку: проверяйте результат.
- `flush_s2s("true")` и `flush_s2s(1)` теперь ошибка.
- В слушатель приходит новое событие `s2s_dropped` и новая причина `no_consent`.
- Задайте `network.ssl_certificates`.

## Переход с def_tenjin

| def_tenjin | defold-tenjin |
|---|---|
| `tenjin.init(key, consent, app_store)` | `tenjin.init({ consent = … })`; ключ и стор — в `[tenjin]` |
| `tenjin.connect()` на фокусе | ничего: расширение подключается при каждой активации |
| `tenjin.set_cache_event_setting(true)` | `[tenjin] cache_events` |
| `tenjin.custom_event(name)` | `tenjin.event(name)` |
| `tenjin.custom_event_with_value(name, "5")` | `tenjin.event(name, 5)` |
| `tenjin.purchase_event(id, cur, qty, price, tid, receipt, sig)` | `tenjin.purchase({ … })` |
| `tenjin.purchase_event_non_validated(…)` | `tenjin.purchase_s2s({ … })` |
| `tenjin.get_analytics_installation_id()` | `tenjin.get_installation_id()` |

## Тесты

`test/host.sh` гоняет расширение как Lua-модуль, движок, SDK и сеть заменены моками (Lua 5.1, LuaJIT, ASan и
UBSan), и ещё раз на объявлении расширения и событиях приложения из Defold 1.14.1. `test/java.sh` компилирует
Java-мост против настоящего SDK, сверяет все JNI-сигнатуры и гоняет логику согласия и рекламного id на JVM.
`test/e2e.sh` добавляет сквозной прогон примера на headless Linux с подменным SDK против мок-сервера S2S, включая TLS и
закрытие приложения; `test/e2e.sh arm64-ios` собирает под телефон.

## Лицензия

MIT © Maningame. Сделано [Maningame](https://github.com/maningame) ·
[все наши расширения Defold](https://defold.com/authors/maningame/)

<sub>Робот Android на шапке воспроизведён из работы, созданной и опубликованной Google, CC BY 3.0.</sub>
