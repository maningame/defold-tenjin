-- Host cases of the tenjin module: SDK calls through a mock bridge and the S2S queue with a mock network
-- (test/host/tenjin_host.cpp). Run by test/host.lua; the rules they check are in SPEC.md.

local M = {}

local DIR
local cases = {}
local events = {}
local launched = false

local function case(name, fn)
  cases[#cases + 1] = { name = name, fn = fn }
end

local function fail(message, level)
  error(message, (level or 1) + 1)
end

local function eq(actual, expected, what)
  if actual ~= expected then
    fail(string.format("%s: expected %s, got %s", what or "value", tostring(expected), tostring(actual)), 2)
  end
end

local function ok(value, what)
  if not value then
    fail(what or "expected true", 2)
  end
end

local function raises(fn, pattern)
  local success, err = pcall(fn)

  if success then
    fail("expected an error" .. (pattern and (" with '" .. pattern .. "'") or ""), 2)
  end

  if pattern and not tostring(err):find(pattern, 1, true) then
    fail("error '" .. tostring(err) .. "' does not mention '" .. pattern .. "'", 2)
  end
end

local function queue_path()
  return DIR .. "/defold_tenjin_s2s"
end

local function listen()
  tenjin.set_listener(function(self, event, data)
    events[#events + 1] = { event = event, data = data }
  end)
end

local function launch(config)
  mock.config("tenjin.sdk_key", "KEY")

  for key, value in pairs(config or {}) do
    mock.config(key, value)
  end

  mock.launch()
  launched = true
  events = {}
  listen()
end

local function quit()
  mock.quit()
  launched = false
end

local function relaunch(config)
  quit()
  launch(config)
end

local function crash()
  mock.crash()
  launched = false
end

local function reset()
  if launched then
    quit()
  end

  -- Left by a case that failed halfway
  os.execute("chmod 700 '" .. DIR .. "'")
  os.execute("rmdir '" .. queue_path() .. ".tmp' 2>/dev/null")
  mock.break_storage(false)
  mock.locale("C")
  os.remove(queue_path())
  os.remove(queue_path() .. ".tmp")
  mock.sdk({ create_ok = true, cmp = false, installation_id = "inst-1", advertising_id = "gaid-1", transport_ok = true,
    cut_unsent = false, vendor_id = "" })

  for _, key in ipairs({ "tenjin.sdk_key", "tenjin.app_store", "tenjin.cache_events", "tenjin.test_url",
    "tenjin.s2s_retry_unknown", "network.ssl_certificates" }) do
    mock.config(key, nil)
  end

  mock.calls()
  mock.logs()
  mock.requests()

  while mock.outstanding() > 0 do
    mock.answer(200)
  end
end

-- Events with this name since the last take, in order; the rest stay
local function take(name)
  local found, rest = {}, {}

  for _, item in ipairs(events) do
    if item.event == name then
      found[#found + 1] = item.data
    else
      rest[#rest + 1] = item
    end
  end

  events = rest
  return found
end

local function frame(seconds)
  mock.update(seconds or 0)
end

local function decode(text)
  return (text:gsub("%%(%x%x)", function(hex)
    return string.char(tonumber(hex, 16))
  end))
end

-- query string → table of decoded values and the list of keys in order
local function parse(query)
  local values, keys = {}, {}

  for pair in query:gmatch("[^&]+") do
    local key, value = pair:match("^([^=]*)=(.*)$")
    values[key] = decode(value)
    keys[#keys + 1] = key
  end

  return values, keys
end

local function one_request()
  local requests = mock.requests()
  eq(#requests, 1, "requests")
  return parse(requests[1].query)
end

local function no_request()
  eq(#mock.requests(), 0, "requests")
end

local function saved()
  return mock.file(queue_path()) or ""
end

local function saved_count(status)
  local count = 0

  for _ in saved():gmatch("status=" .. status) do
    count = count + 1
  end

  return count
end

local function find_log(logs, text)
  for _, line in ipairs(logs) do
    if line:find(text, 1, true) then
      return line
    end
  end
end

local GOLD = { product_id = "gold 1", currency = "rub", price = 0.99 }

local function started(consent)
  launch()
  tenjin.init({ consent = consent == nil and true or consent })
  mock.calls()
end

-- -------------------------------------------------------------------------------------------------------------
-- SDK calls

case("module and init arguments", function()
  launch()
  eq(type(tenjin), "table", "module")
  raises(function() tenjin.init() end, "expected a table")
  raises(function() tenjin.init({}) end, "consent must be")
  raises(function() tenjin.init({ consent = "yes" }) end, "consent must be")
  eq(#mock.calls(), 0, "no SDK calls before a valid init")
end)

case("init without an SDK key fails", function()
  launch({ ["tenjin.sdk_key"] = "" })
  raises(function() tenjin.init({ consent = true }) end, "sdk_key is empty")
end)

case("init creates, applies stored values, consents and connects", function()
  launch({ ["tenjin.app_store"] = "other", ["tenjin.cache_events"] = "0" })
  tenjin.set_customer_user_id(42)
  tenjin.set_google_dma(true, false)
  eq(#mock.calls(), 0, "stored, not applied before init")
  eq(tenjin.init({ consent = "cmp" }), true, "init result")
  local calls = mock.calls()
  eq(table.concat(calls, " | "), "create KEY other 0 | customer_user_id 42 | google_dma 1 0 | consent cmp | connect")
end)

case("calls before init wait and go in order after it", function()
  launch()
  tenjin.event("a")
  tenjin.event("b", 7)
  tenjin.purchase({ product_id = "p", currency = "usd", price = 1.5, receipt = "{}", signature = "sig" })
  eq(#mock.calls(), 0, "buffered")
  tenjin.init({ consent = true })
  local calls = mock.calls()
  eq(calls[4], "event a", "first buffered")
  eq(calls[5], "event b 7", "second buffered")
  eq(calls[6], "purchase p USD 1 1.5 receipt={} signature=sig transaction=", "third buffered")
  tenjin.event("c")
  eq(mock.calls()[1], "event c", "after init at once")
end)

case("at most 100 calls wait for init", function()
  launch()

  for i = 1, 105 do
    tenjin.event("e" .. i)
  end

  ok(find_log(mock.logs(), "this one is dropped"), "warning about dropped calls")
  tenjin.init({ consent = true })
  local calls = mock.calls()
  eq(#calls, 3 + 100, "create, consent, connect and 100 events")
  eq(calls[#calls], "event e100", "the newest kept")
end)

case("event arguments", function()
  started()
  raises(function() tenjin.event() end, "name must be a string")
  raises(function() tenjin.event("") end, "1-255 bytes")
  raises(function() tenjin.event(string.rep("x", 256)) end, "1-255 bytes")
  raises(function() tenjin.event("x", 1.5) end, "integer")
  raises(function() tenjin.event("x", "5") end, "integer")
  raises(function() tenjin.event("x", 2147483648) end, "integer")
  tenjin.event("x", -2147483648)
  tenjin.event("x", nil)
  eq(table.concat(mock.calls(), " | "), "event x -2147483648 | event x")
end)

case("purchase arguments", function()
  started()
  raises(function() tenjin.purchase() end, "expected a table")
  raises(function() tenjin.purchase({ currency = "USD", price = 1 }) end, "product_id must be a string")
  raises(function() tenjin.purchase({ product_id = "", currency = "USD", price = 1 }) end, "product_id must be")
  raises(function() tenjin.purchase({ product_id = "p", currency = "US", price = 1 }) end, "three letters")
  raises(function() tenjin.purchase({ product_id = "p", currency = "U$D", price = 1 }) end, "three letters")
  raises(function() tenjin.purchase({ product_id = "p", currency = "USD" }) end, "price must be a number")
  raises(function() tenjin.purchase({ product_id = "p", currency = "USD", price = -1 }) end, "price must be")
  raises(function() tenjin.purchase({ product_id = "p", currency = "USD", price = 0 / 0 }) end, "price must be")
  raises(function() tenjin.purchase({ product_id = "p", currency = "USD", price = 1, quantity = 0 }) end, "quantity")
  raises(function() tenjin.purchase({ product_id = "p", currency = "USD", price = 1, quantity = 1.5 }) end, "quantity")
  raises(function() tenjin.purchase({ product_id = "p", currency = "USD", price = 1, receipt = {} }) end, "receipt")
  eq(#mock.calls(), 0, "nothing reached the SDK")
  tenjin.purchase({ product_id = "p", currency = "eur", price = 2, quantity = 3, receipt = "r\0b", transaction_id = "t" })
  eq(mock.calls()[1], "purchase p EUR 3 2 receipt=r\0b signature= transaction=t", "binary receipt kept whole")
end)

case("connect again on every activation, only after init", function()
  launch()
  mock.event("activate")
  eq(#mock.calls(), 0, "nothing before init")
  tenjin.init({ consent = true })
  mock.calls()
  mock.event("activate")
  mock.event("deactivate")
  mock.event("activate")
  eq(table.concat(mock.calls(), " | "), "connect | connect")
end)

case("consent and DMA after init go at once", function()
  started()
  tenjin.set_consent(false)
  tenjin.set_google_dma(false, true)
  tenjin.set_customer_user_id("u1")
  raises(function() tenjin.set_consent(1) end, "consent must be")
  raises(function() tenjin.set_google_dma(true) end, "two booleans")
  raises(function() tenjin.set_customer_user_id({}) end, "expected a string")
  raises(function() tenjin.set_customer_user_id(string.rep("x", 256)) end, "at most 255")
  eq(table.concat(mock.calls(), " | "), "consent out | google_dma 0 1 | customer_user_id u1")
end)

case("after sys.reboot init applies consent and connects, the SDK is not created again", function()
  started()
  tenjin.set_customer_user_id("u1")
  mock.calls()
  mock.reboot()
  listen()
  tenjin.event("early")
  eq(mock.calls()[1], "event early", "the SDK is started already")
  tenjin.init({ consent = false })
  eq(table.concat(mock.calls(), " | "), "customer_user_id u1 | consent out | connect")
end)

case("an SDK that cannot be created", function()
  mock.sdk({ create_ok = false })
  launch()
  eq(tenjin.init({ consent = true }), false, "init result")
  ok(find_log(mock.logs(), "not available"), "logged")
  eq(tenjin.get_installation_id(), "", "no id")
  tenjin.event("x")
  frame()
end)

case("identifiers", function()
  launch()
  eq(tenjin.get_installation_id(), "", "before init")
  eq(tenjin.get_advertising_id(), "", "before init")
  tenjin.init({ consent = true })
  eq(tenjin.get_installation_id(), "inst-1", "after init")
  eq(tenjin.get_advertising_id(), "gaid-1", "after init")
end)

-- -------------------------------------------------------------------------------------------------------------
-- S2S

case("s2s: the request, exactly", function()
  launch()
  tenjin.set_customer_user_id("42")
  tenjin.init({ consent = true })
  frame()
  eq(mock.transport().url, "https://track.tenjin.com/v0/purchase", "endpoint")
  eq(mock.transport().user_agent, "defold-tenjin/1.1.1 (android 14; Pixel 8)", "user agent")
  local id = tenjin.purchase_s2s(GOLD)
  eq(#id, 16, "purchase id")
  local requests = mock.requests()
  eq(#requests, 1, "sent at once")
  eq(requests[1].query, "api_key=KEY&analytics_installation_id=inst-1&advertising_id=gaid-1&customer_user_id=42"
    .. "&bundle_id=com.example.game&platform=android&os_version=34&app_version=1.2.3&sdk_version=server"
    .. "&product_id=gold%201&price=0.99&quantity=1&currency=RUB&os_version_release=14&locale=ru-RU"
    .. "&device_model=Pixel%208", "query")
end)

case("s2s: written before the call returns, unknown before the request leaves", function()
  launch()
  local id = tenjin.purchase_s2s(GOLD)
  ok(saved():find("id=" .. id, 1, true), "in the file before init")
  eq(saved_count("pending"), 1, "pending")
  tenjin.init({ consent = true })
  frame()
  one_request()
  eq(saved_count("unknown"), 1, "marked unknown while in flight")
  mock.answer(204)
  frame()
  eq(saved(), "tenjin-s2s 1\n", "removed after 2xx")
end)

case("s2s: listener events of one purchase", function()
  started()
  local id = tenjin.purchase_s2s({ product_id = "p", currency = "USD", price = 2.5, quantity = 2 })
  frame()
  mock.answer(200, true, "{\"ok\":1}")
  frame(0.25)
  local queued = take("s2s_queued")[1]
  eq(queued.id, id, "queued id")
  eq(queued.currency, "USD", "queued currency")
  eq(queued.quantity, 2, "queued quantity")
  eq(queued.queue, 1, "queued size")
  local send = take("s2s_send")[1]
  eq(send.attempts, 1, "attempts")
  eq(send.has_advertising_id, true, "advertising id")
  eq(send.has_customer_user_id, false, "no customer id")
  local result = take("s2s_result")[1]
  eq(result.outcome, "accepted", "outcome")
  eq(result.status, 200, "status")
  eq(result.sent, true, "sent")
  eq(result.body, "{\"ok\":1}", "body")
  eq(result.time, 0.25, "time")
  eq(#events, 0, "nothing else")
end)

case("s2s: the customer user id of the moment of purchase", function()
  started()
  tenjin.set_customer_user_id("A")
  tenjin.purchase_s2s(GOLD)
  tenjin.set_customer_user_id("B")
  tenjin.purchase_s2s({ product_id = "x", currency = "USD", price = 1, customer_user_id = "C" })
  eq(one_request().customer_user_id, "A", "first")
  mock.answer(200)
  frame()
  eq(one_request().customer_user_id, "C", "explicit")
end)

case("s2s: advertising id follows the consent", function()
  mock.sdk({ cmp = true })
  started("cmp")
  tenjin.purchase_s2s(GOLD)
  eq(one_request().advertising_id, "gaid-1", "cmp with consent")
  eq(tenjin.get_advertising_id(), "gaid-1", "in Lua with consent")
  mock.answer(200)
  frame()
  mock.sdk({ cmp = false })
  tenjin.set_consent("cmp")
  eq(tenjin.get_advertising_id(), "", "gone with the consent")
  tenjin.set_consent(true)
  eq(tenjin.get_advertising_id(), "gaid-1", "back with it")
end)

case("s2s: waits for init, reported once", function()
  launch()
  tenjin.purchase_s2s(GOLD)
  frame()
  frame(100)
  no_request()
  local postponed = take("s2s_postponed")
  eq(#postponed, 1, "reported once")
  eq(postponed[1].reason, "not_initialized", "reason")
  tenjin.init({ consent = true })
  frame()
  one_request()
end)

case("s2s: waits for the installation id", function()
  mock.sdk({ installation_id = "" })
  started()
  tenjin.purchase_s2s(GOLD)
  frame()
  no_request()
  eq(take("s2s_postponed")[1].reason, "no_installation_id", "reason")
  mock.sdk({ installation_id = "inst-2" })
  frame(14)
  no_request()
  frame(1)
  eq(one_request().analytics_installation_id, "inst-2", "sent when it appeared")
end)

case("s2s: no connection is retried with a growing pause", function()
  started()
  tenjin.purchase_s2s(GOLD)
  one_request()
  mock.answer(0, false)
  frame()
  eq(take("s2s_result")[1].outcome, "retry", "outcome")
  eq(saved_count("pending"), 1, "pending again")
  frame(14)
  no_request()
  frame(1)
  one_request()
  mock.answer(0, false)
  frame()
  frame(29)
  no_request()
  frame(1)
  one_request()
  mock.answer(429)
  frame()
  frame(59)
  no_request()
  mock.event("activate")
  frame()
  one_request()
  mock.answer(201)
  frame()
  eq(tenjin.get_s2s_state().total, 0, "accepted")
end)

case("s2s: an answer lost after the request left is not repeated in the session", function()
  started()
  tenjin.purchase_s2s(GOLD)
  one_request()
  mock.answer(0, true)
  frame()
  local result = take("s2s_result")[1]
  eq(result.outcome, "unknown", "outcome")
  eq(result.error, "no answer", "error")
  mock.event("activate")
  frame(1000)
  tenjin.flush_s2s()
  frame()
  no_request()
  local state = tenjin.get_s2s_state()
  eq(state.unknown, 1, "unknown")
  eq(state.pending, 0, "pending")
end)

case("s2s: with s2s_retry_unknown a 5xx is resent once at the next launch, then never on its own", function()
  mock.config("tenjin.s2s_retry_unknown", "1")
  started()
  tenjin.purchase_s2s(GOLD)
  one_request()
  mock.answer(503)
  frame()
  eq(take("s2s_result")[1].outcome, "unknown", "outcome")

  relaunch()
  frame()
  local resend = take("s2s_resend")
  eq(#resend, 1, "resend reported")
  eq(resend[1].error, "http_503", "last error")
  eq(take("s2s_restored")[1].queue, 1, "restored")
  tenjin.init({ consent = true })
  frame()
  eq(one_request().product_id, "gold 1", "the one resend")
  mock.answer(500)
  frame()

  relaunch()
  tenjin.init({ consent = true })
  frame(100)
  eq(#take("s2s_resend"), 0, "no second resend")
  no_request()
  eq(tenjin.get_s2s_state().unknown, 1, "still unknown")
end)

case("s2s: the app dying during the request leaves an unknown purchase", function()
  started()
  tenjin.purchase_s2s(GOLD)
  one_request()
  quit()
  eq(saved_count("unknown"), 1, "unknown on disk")
  launch({ ["tenjin.s2s_retry_unknown"] = "1" })
  eq(#take("s2s_restored"), 0, "events wait for a frame")
  frame()
  eq(#take("s2s_resend"), 1, "resend")
  tenjin.init({ consent = true })
  frame()
  one_request()
end)

case("s2s: force sends unknown purchases, each once per call", function()
  started()
  tenjin.purchase_s2s({ product_id = "a", currency = "USD", price = 1 })
  one_request()
  mock.answer(500)
  frame()
  tenjin.purchase_s2s({ product_id = "b", currency = "USD", price = 1 })
  one_request()
  mock.answer(0, true)
  frame()
  eq(tenjin.get_s2s_state().unknown, 2, "two unknown")

  tenjin.flush_s2s(true)
  frame()
  eq(one_request().product_id, "a", "oldest first")
  mock.answer(500)
  frame()
  eq(one_request().product_id, "b", "then the next")
  mock.answer(0, false)
  frame(1000)
  no_request()
  eq(tenjin.get_s2s_state().unknown, 2, "a not connected forced send stays unknown")

  tenjin.flush_s2s(true)
  frame()
  eq(one_request().product_id, "a", "again with a new call")
  mock.answer(200)
  frame()
  eq(one_request().product_id, "b", "b")
  mock.answer(200)
  frame()
  eq(tenjin.get_s2s_state().total, 0, "both accepted")
end)

case("s2s: rejected purchases are dropped and reported", function()
  started()
  tenjin.purchase_s2s(GOLD)
  tenjin.purchase_s2s({ product_id = "next", currency = "USD", price = 1 })
  one_request()
  mock.answer(400, true, "bad currency")
  frame()
  eq(take("s2s_result")[1].outcome, "rejected", "outcome")
  local err = take("s2s_error")[1]
  eq(err.reason, "rejected", "reason")
  eq(err.status, 400, "status")
  eq(err.message, "bad currency", "body")
  eq(one_request().product_id, "next", "the queue goes on")
end)

case("s2s: 401 stops sending until flush_s2s or the next launch", function()
  started()
  tenjin.purchase_s2s(GOLD)
  one_request()
  mock.answer(401)
  frame()
  eq(take("s2s_error")[1].reason, "stopped", "reported")
  local state = tenjin.get_s2s_state()
  eq(state.paused, true, "paused")
  eq(state.pending, 1, "still pending")
  mock.event("activate")
  tenjin.purchase_s2s({ product_id = "x", currency = "USD", price = 1 })
  frame(1000)
  no_request()
  tenjin.flush_s2s()
  frame()
  eq(one_request().product_id, "gold 1", "after flush")
  mock.answer(404)
  frame()
  relaunch()
  tenjin.init({ consent = true })
  frame()
  one_request()
end)

case("s2s: one request at a time, oldest first", function()
  started()

  for i = 1, 3 do
    tenjin.purchase_s2s({ product_id = "p" .. i, currency = "USD", price = i })
  end

  frame()
  eq(one_request().product_id, "p1", "first")
  frame()
  no_request()
  mock.answer(200)
  frame()
  eq(one_request().product_id, "p2", "second")
  eq(tenjin.get_s2s_state().sending, true, "sending")
  mock.answer(200)
  frame()
  eq(one_request().product_id, "p3", "third")
end)

case("s2s: focus lost and minimized send at once, other engine events do not", function()
  started()

  for i = 1, 3 do
    tenjin.purchase_s2s({ product_id = "p" .. i, currency = "USD", price = i })
  end

  eq(one_request().product_id, "p1", "first")
  mock.answer(200)

  for _, name in ipairs({ "started", "resize", "deiconify", "activate", "deleting" }) do
    mock.event(name)
  end

  no_request()
  eq(table.concat(mock.calls(), " | "), "connect", "focus gained only connects")
  mock.event("deactivate")
  eq(one_request().product_id, "p2", "focus lost")
  mock.answer(200)
  mock.event("iconify")
  eq(one_request().product_id, "p3", "minimized")
end)

case("s2s: at most 50 purchases", function()
  launch()

  for i = 1, 50 do
    ok(tenjin.purchase_s2s({ product_id = "p" .. i, currency = "USD", price = 1 }), "accepted " .. i)
  end

  local id, err = tenjin.purchase_s2s(GOLD)
  eq(id, nil, "refused")
  eq(err, "the S2S queue is full", "reason")
  frame()
  eq(take("s2s_error")[1].reason, "queue_overflow", "reported")
end)

case("s2s: purchase arguments", function()
  launch()
  raises(function() tenjin.purchase_s2s() end, "expected a table")
  raises(function() tenjin.purchase_s2s({ product_id = "p", currency = "USD", price = 2e9 }) end, "price")
  raises(function() tenjin.purchase_s2s({ product_id = "p", currency = "USD", price = 1, customer_user_id = {} }) end,
    "customer_user_id must be a string")
  raises(function()
    tenjin.purchase_s2s({ product_id = "p", currency = "USD", price = 1, customer_user_id = string.rep("x", 256) })
  end, "customer_user_id must be")
  eq(tenjin.get_s2s_state().total, 0, "nothing queued")
end)

case("s2s: purchases older than 7 days are dropped", function()
  launch()
  tenjin.purchase_s2s(GOLD)
  quit()
  mock.advance(7 * 24 * 3600 + 1)
  launch()
  frame()
  eq(#take("s2s_expired"), 1, "at launch")
  eq(tenjin.get_s2s_state().total, 0, "gone")

  tenjin.purchase_s2s(GOLD)
  frame(7 * 24 * 3600)
  eq(tenjin.get_s2s_state().total, 1, "not yet")
  frame(1)
  eq(take("s2s_expired")[1].status, "pending", "while running")
  eq(saved(), "tenjin-s2s 1\n", "file")
end)

case("s2s: a failed write keeps the request from leaving", function()
  launch()
  ok(tenjin.purchase_s2s(GOLD), "taken before init")
  os.execute("chmod 500 '" .. DIR .. "'")
  tenjin.init({ consent = true })
  frame()
  no_request()
  local errors = take("s2s_error")
  ok(#errors >= 1 and errors[1].reason == "save_failed", "save_failed reported")
  eq(#take("s2s_send"), 0, "no s2s_send without a request")
  eq(tenjin.get_s2s_state().pending, 1, "still pending in memory")
  os.execute("chmod 700 '" .. DIR .. "'")
  frame(15)
  one_request()
  eq(#take("s2s_send"), 1, "reported once it left")
  eq(saved_count("unknown"), 1, "written once the folder works again")
end)

case("s2s: broken lines of the file are dropped, the rest stays", function()
  local wall = mock.wall()
  mock.write(queue_path(), "tenjin-s2s 1\n"
    .. "id=a&created=" .. wall .. "&product_id=good&currency=USD&quantity=1&price=1&customer_user_id=&status=pending"
    .. "&attempts=0&resent=0&error=\n"
    .. "garbage\n"
    .. "id=b&created=" .. wall .. "&product_id=bad&currency=US&quantity=1&price=1&status=pending\n")
  launch()
  frame()
  eq(take("s2s_error")[1].reason, "load_failed", "reported")
  eq(tenjin.get_s2s_state().total, 1, "one left")
  ok(not saved():find("garbage", 1, true), "rewritten without them")
end)

case("s2s: a file of another format is left alone", function()
  mock.write(queue_path(), "tenjin-s2s 2\nwhatever\n")
  launch()
  frame()
  eq(take("s2s_error")[1].reason, "load_failed", "reported")
  eq(saved(), "tenjin-s2s 2\nwhatever\n", "not overwritten by the launch")
end)

case("s2s: events before the listener are kept", function()
  launch()
  tenjin.purchase_s2s(GOLD)
  quit()
  mock.launch()
  launched = true
  events = {}
  frame()
  frame()
  listen()
  frame()
  eq(#take("s2s_restored"), 1, "delivered once a listener is there")
end)

case("s2s: the listener can be removed", function()
  started()
  tenjin.set_listener(nil)
  raises(function() tenjin.set_listener(1) end, "a function or nil")
  tenjin.purchase_s2s(GOLD)
  frame()
  eq(#events, 0, "nothing delivered")
end)

case("s2s: a listener may replace itself while it runs", function()
  started()
  local first, second = 0, 0

  tenjin.set_listener(function()
    first = first + 1
    tenjin.set_listener(function()
      second = second + 1
    end)
  end)

  tenjin.purchase_s2s(GOLD)
  frame()
  eq(first, 1, "the first listener once")
  ok(second >= 1, "the rest to the second")
  tenjin.set_listener(function()
    tenjin.set_listener(nil)
  end)
  mock.answer(200)
  frame()
  frame()
end)

case("s2s: the test url replaces the endpoint", function()
  launch({ ["tenjin.test_url"] = "http://127.0.0.1:8791/v0/purchase" })
  tenjin.init({ consent = true })
  eq(mock.transport().url, "http://127.0.0.1:8791/v0/purchase", "url")
end)

case("s2s: no transport, nothing sent, nothing lost", function()
  mock.sdk({ transport_ok = false })
  started()
  tenjin.purchase_s2s(GOLD)
  frame(100)
  no_request()
  eq(saved_count("pending"), 1, "kept")
end)

-- -------------------------------------------------------------------------------------------------------------
-- 1.1.0: consent

local function usd(product_id)
  return { product_id = product_id, currency = "USD", price = 1 }
end

for _, consent in ipairs({ false, "cmp" }) do
  case("consent " .. tostring(consent) .. " refused: no purchase is taken, no request, no advertising id", function()
    started(consent)
    tenjin.set_customer_user_id("42")
    local id, err = tenjin.purchase_s2s(GOLD)
    eq(id, nil, "refused")
    eq(err, "the player did not consent", "reason")
    frame()
    tenjin.flush_s2s(true)
    mock.event("activate")
    frame(1000)
    no_request()
    eq(tenjin.get_advertising_id(), "", "advertising id")
    eq(take("s2s_error")[1].reason, "no_consent", "reported")
    eq(tenjin.get_s2s_state().total, 0, "nothing kept")
    ok(not saved():find("gold", 1, true), "nothing on disk")
  end)
end

case("consent true, false, true: the purchase taken with consent waits, the one without is never sent", function()
  started()
  tenjin.purchase_s2s(usd("with"))
  one_request()
  mock.answer(0, false)
  frame()
  tenjin.set_consent(false)
  frame(1000)
  mock.event("activate")
  tenjin.flush_s2s(true)
  frame()
  no_request()
  eq(take("s2s_postponed")[1].reason, "no_consent", "reported")
  eq(tenjin.purchase_s2s(usd("without")), nil, "refused")
  tenjin.set_consent(true)
  frame()
  eq(one_request().product_id, "with", "sent after the consent is back")
  mock.answer(200)
  frame(1000)
  no_request()
  eq(tenjin.get_s2s_state().total, 0, "nothing left")
end)

case("consent withdrawn during a request: its answer counts, the next purchase stays", function()
  started()
  tenjin.purchase_s2s(usd("a"))
  tenjin.purchase_s2s(usd("b"))
  one_request()
  tenjin.set_consent(false)
  mock.answer(200)
  frame(1000)
  no_request()
  local state = tenjin.get_s2s_state()
  eq(state.total, 1, "b is left")
  eq(state.pending, 1, "pending")
end)

case("consent withdrawn drops the forced sends still waiting", function()
  started()
  tenjin.purchase_s2s(usd("a"))
  one_request()
  mock.answer(500)
  frame()
  tenjin.flush_s2s(true)
  tenjin.set_consent(false)
  tenjin.set_consent(true)
  frame(1000)
  no_request()
end)

case("a purchase before init is dropped when init brings a refusal", function()
  launch()
  ok(tenjin.purchase_s2s(GOLD), "taken, the player was not asked yet")
  tenjin.init({ consent = false })
  frame()
  local dropped = take("s2s_dropped")[1]
  eq(dropped.reason, "no_consent", "reason")
  eq(dropped.product_id, "gold 1", "product")
  tenjin.set_consent(true)
  frame()
  no_request()
  eq(saved(), "tenjin-s2s 1\n", "gone from the disk")
end)

case("consent over launches: a refusal holds the purchase, a later yes sends it", function()
  started()
  tenjin.purchase_s2s(GOLD)
  one_request()
  mock.answer(0, false)
  frame()
  relaunch()
  tenjin.init({ consent = false })
  frame(100)
  no_request()
  eq(tenjin.get_s2s_state().pending, 1, "kept")
  relaunch()
  tenjin.init({ consent = true })
  frame()
  one_request()
end)

case("consent survives sys.reboot", function()
  started(false)
  mock.reboot()
  listen()
  eq(tenjin.purchase_s2s(GOLD), nil, "refused before init is called again")
  tenjin.set_consent(true)
  ok(tenjin.purchase_s2s(GOLD), "taken")
  one_request()
end)

case("set_consent before init: a refusal counts at once, init decides", function()
  launch()
  tenjin.set_consent(false)
  eq(tenjin.purchase_s2s(GOLD), nil, "refused")
  tenjin.set_consent(true)
  ok(tenjin.purchase_s2s(GOLD), "taken")
  frame()
  no_request()
  tenjin.init({ consent = true })
  frame()
  one_request()
end)

case("a refusal counts even when the SDK cannot be created", function()
  mock.sdk({ create_ok = false })
  launch()
  tenjin.init({ consent = false })
  eq(tenjin.purchase_s2s(GOLD), nil, "refused")
end)

-- -------------------------------------------------------------------------------------------------------------
-- 1.1.0: a purchase that may be recorded is not sent again

case("s2s: by default an unknown purchase is never sent again on its own", function()
  for _, answer in ipairs({ { 503, true }, { 0, true } }) do
    started()
    tenjin.purchase_s2s(GOLD)
    one_request()
    mock.answer(answer[1], answer[2])
    frame()

    for _ = 1, 2 do
      relaunch()
      tenjin.init({ consent = true })
      frame(100)
      eq(#take("s2s_resend"), 0, "no resend")
      no_request()
      eq(tenjin.get_s2s_state().unknown, 1, "kept as unknown")
    end

    tenjin.flush_s2s(true)
    frame()
    one_request()
    mock.answer(200)
    frame()
    quit()
  end
end)

case("s2s: 200 and then the file cannot be written: no second request after a crash", function()
  started()
  tenjin.purchase_s2s(GOLD)
  one_request()
  mock.break_storage(true)
  mock.answer(200)
  frame()
  eq(take("s2s_error")[1].reason, "save_failed", "reported")
  eq(tenjin.get_s2s_state().total, 0, "settled in memory")
  crash()
  mock.break_storage(false)
  eq(saved_count("unknown"), 1, "the file still has it, as unknown")
  launch()
  tenjin.init({ consent = true })
  frame(100)
  no_request()
end)

case("s2s: 200 and then the file cannot be written: written later in the same session", function()
  started()
  tenjin.purchase_s2s(GOLD)
  one_request()
  mock.break_storage(true)
  mock.answer(200)
  frame()
  mock.break_storage(false)
  frame(15)
  eq(saved(), "tenjin-s2s 1\n", "removed from the file")
end)

case("s2s: the app killed at every step", function()
  -- after the purchase, before init
  launch()
  tenjin.purchase_s2s(GOLD)
  crash()
  eq(saved_count("pending"), 1, "taken")
  -- after the mark, the request may have left
  launch()
  tenjin.init({ consent = true })
  frame()
  one_request()
  crash()
  eq(saved_count("unknown"), 1, "in flight")
  launch()
  tenjin.init({ consent = true })
  frame(100)
  no_request()
  -- a forced send with no connection, then killed: still unknown
  tenjin.flush_s2s(true)
  frame()
  one_request()
  mock.answer(0, false)
  frame()
  crash()
  eq(saved_count("unknown"), 1, "after a forced send")
  -- after the answer
  launch()
  tenjin.init({ consent = true })
  tenjin.flush_s2s(true)
  frame()
  one_request()
  mock.answer(200)
  frame()
  crash()
  eq(saved(), "tenjin-s2s 1\n", "after 200")
end)

case("s2s: closing the app before the request left keeps the purchase pending", function()
  mock.sdk({ cut_unsent = true })
  started()
  tenjin.purchase_s2s(GOLD)
  one_request()
  quit()
  eq(saved_count("pending"), 1, "pending")
  launch()
  tenjin.init({ consent = true })
  frame()
  one_request()
end)

case("s2s: an answer that came in the last frame is saved on closing", function()
  started()
  tenjin.purchase_s2s(GOLD)
  one_request()
  mock.answer(200)
  quit()
  eq(saved(), "tenjin-s2s 1\n", "settled")
end)

case("s2s: every status", function()
  local outcomes = {
    [200] = "accepted", [201] = "accepted", [204] = "accepted",
    [301] = "stopped", [400] = "rejected", [401] = "stopped", [403] = "stopped", [404] = "stopped",
    [408] = "retry", [413] = "rejected", [414] = "rejected", [422] = "rejected", [429] = "retry",
    [500] = "unknown", [502] = "unknown", [503] = "unknown", [504] = "unknown",
  }
  local left = { accepted = { 0, 0 }, rejected = { 0, 0 }, retry = { 1, 0 }, stopped = { 1, 0 }, unknown = { 0, 1 } }

  for status, outcome in pairs(outcomes) do
    started()
    tenjin.purchase_s2s(GOLD)
    one_request()
    mock.answer(status)
    frame()
    eq(take("s2s_result")[1].outcome, outcome, "outcome of " .. status)
    local state = tenjin.get_s2s_state()
    eq(state.pending, left[outcome][1], "pending after " .. status)
    eq(state.unknown, left[outcome][2], "unknown after " .. status)
    eq(state.paused, outcome == "stopped", "paused after " .. status)
    quit()
    os.remove(queue_path())
  end
end)

-- -------------------------------------------------------------------------------------------------------------
-- 1.1.0: the file

for name, broken in pairs({
  open = { function() os.execute("mkdir '" .. queue_path() .. ".tmp'") end,
    function() os.execute("rmdir '" .. queue_path() .. ".tmp'") end },
  rename = { function() mock.break_storage(true) end, function() mock.break_storage(false) end },
}) do
  case("s2s: a purchase that cannot be saved is refused (" .. name .. ")", function()
    started()
    broken[1]()
    local id, err = tenjin.purchase_s2s(GOLD)
    eq(id, nil, "no id")
    ok(err:find("can't", 1, true), "reason: " .. tostring(err))
    frame()
    no_request()
    eq(tenjin.get_s2s_state().total, 0, "not in the queue")
    eq(#take("s2s_queued"), 0, "not reported as queued")
    eq(#take("s2s_send"), 0, "nor as sent")
    local errors = take("s2s_error")
    eq(#errors, 1, "one error")
    eq(errors[1].reason, "save_failed", "reason")
    eq(errors[1].product_id, "gold 1", "product")
    broken[2]()
    ok(tenjin.purchase_s2s(GOLD), "the call again takes it")
    frame()
    eq(tenjin.get_s2s_state().total, 1, "once")
    one_request()
    mock.answer(200)
    frame(100)
    no_request()
  end)
end

case("s2s: a failed purchase leaves the others as they were", function()
  launch()
  tenjin.purchase_s2s(usd("a"))
  local before = saved()
  mock.break_storage(true)
  eq(tenjin.purchase_s2s(usd("b")), nil, "refused")
  mock.break_storage(false)
  eq(saved(), before, "the file")
  eq(tenjin.get_s2s_state().total, 1, "the queue")
end)

case("s2s: a queue that cannot be read is not overwritten", function()
  launch()
  tenjin.purchase_s2s(usd("old"))
  quit()
  local before = saved()
  os.execute("chmod 000 '" .. queue_path() .. "'")
  launch()
  tenjin.init({ consent = true })
  local id, err = tenjin.purchase_s2s(usd("new"))
  eq(id, nil, "refused")
  ok(err:find("can't open", 1, true), "reason: " .. tostring(err))
  frame()
  frame(20)
  eq(#take("s2s_error"), 1, "reported once")
  no_request()
  os.execute("chmod 600 '" .. queue_path() .. "'")
  eq(saved(), before, "the file is as it was")
  frame(20)
  eq(one_request().product_id, "old", "read again after a pause")
  mock.answer(200)
  frame()
  ok(tenjin.purchase_s2s(usd("new")), "taken now")
end)

case("s2s: a directory in place of the file: a read error, not an empty queue", function()
  os.execute("mkdir '" .. queue_path() .. "'")
  launch()
  eq(tenjin.purchase_s2s(GOLD), nil, "refused")
  frame()
  eq(take("s2s_error")[1].reason, "load_failed", "reported")
  os.execute("rmdir '" .. queue_path() .. "'")
end)

case("s2s: an unfinished write does not touch the queue", function()
  launch()
  tenjin.purchase_s2s(GOLD)
  quit()
  mock.write(queue_path() .. ".tmp", "tenjin-s2s 1\nid=ha")
  launch()
  frame()
  eq(#take("s2s_error"), 0, "no error")
  eq(tenjin.get_s2s_state().total, 1, "the purchase is there")
end)

case("s2s: an empty file is reported", function()
  mock.write(queue_path(), "")
  launch()
  frame()
  eq(take("s2s_error")[1].reason, "load_failed", "reported")
  ok(tenjin.purchase_s2s(GOLD), "the queue works")
end)

case("s2s: the file of 1.0", function()
  local wall = mock.wall()
  local line = "id=%s&created=" .. wall .. "&product_id=%s&currency=RUB&quantity=1&price=99.5&customer_user_id=42"
    .. "&status=%s&attempts=%d&resent=%d&error=\n"
  local file = "tenjin-s2s 1\n" .. line:format("a", "pending", "pending", 0, 0)
    .. line:format("b", "unknown", "unknown", 1, 0) .. line:format("c", "resent", "unknown", 2, 1)

  mock.write(queue_path(), file)
  launch()
  tenjin.init({ consent = true })
  frame()
  local request = one_request()
  eq(request.product_id, "pending", "the pending one goes")
  eq(request.price, "99.5", "price")
  eq(request.customer_user_id, "42", "customer")
  mock.answer(200)
  frame(1000)
  no_request()
  eq(tenjin.get_s2s_state().unknown, 2, "the unknown ones wait for flush_s2s(true)")
  quit()

  mock.write(queue_path(), file)
  launch({ ["tenjin.s2s_retry_unknown"] = "1" })
  tenjin.init({ consent = true })
  frame()
  one_request()
  mock.answer(200)
  frame()
  eq(one_request().product_id, "unknown", "with the setting as in 1.0")
  mock.answer(200)
  frame(1000)
  no_request()
  quit()

  mock.write(queue_path(), file)
  launch({ ["tenjin.s2s_retry_unknown"] = "0" })
  tenjin.init({ consent = false })
  frame()
  eq(#take("s2s_dropped"), 3, "no consent on record: a refusal drops them")
end)

case("s2s: broken numbers in the file", function()
  local wall = mock.wall()

  for _, fields in ipairs({ "created=-9223372036854775808", "created=9223372036854775807", "created=" .. wall .. "x",
    "created=" .. wall .. "&attempts=99999999999", "created=" .. wall .. "&attempts=-1",
    "created=" .. wall .. "&price=nan", "created=" .. wall .. "&price=inf", "created=" .. wall .. "&product_id=%" }) do
    mock.write(queue_path(), "tenjin-s2s 1\nid=a&product_id=p&currency=USD&quantity=1&price=1&status=pending&" .. fields .. "\n")
    launch()
    frame()
    eq(tenjin.get_s2s_state().total, 0, fields)
    eq(take("s2s_error")[1].reason, "load_failed", fields)
    quit()
  end
end)

case("s2s: a purchase saved while the clock was ahead still expires", function()
  mock.write(queue_path(), "tenjin-s2s 1\nid=a&created=" .. mock.wall() + 400 * 86400
    .. "&product_id=p&currency=USD&quantity=1&price=1&status=pending\n")
  launch()
  frame()
  eq(tenjin.get_s2s_state().total, 1, "kept")
  frame(7 * 86400 + 1)
  eq(#take("s2s_expired"), 1, "expired in 7 days")
end)

case("s2s: a full queue gives up its oldest unknown purchase for a new one", function()
  started()

  for i = 1, 2 do
    tenjin.purchase_s2s(usd("u" .. i))
    one_request()
    mock.answer(500)
    frame()
  end

  for i = 1, 48 do
    ok(tenjin.purchase_s2s(usd("p" .. i)), "accepted " .. i)
  end

  one_request() -- p1 is in flight and marked unknown: not the one to drop
  local before = saved()
  mock.break_storage(true)
  eq(tenjin.purchase_s2s(usd("x")), nil, "not saved")
  mock.break_storage(false)
  eq(saved(), before, "nothing dropped for a purchase that was not saved")
  frame()
  eq(#take("s2s_dropped"), 0, "nor reported")

  for i = 1, 2 do
    ok(tenjin.purchase_s2s(usd("n" .. i)), "accepted")
  end

  frame()
  local dropped = take("s2s_dropped")
  eq(#dropped, 2, "dropped")
  eq(dropped[1].product_id, "u1", "oldest first")
  eq(dropped[1].reason, "queue_overflow", "reason")
  local id, err = tenjin.purchase_s2s(GOLD)
  eq(id, nil, "nothing left to drop")
  eq(err, "the S2S queue is full", "reason")
  eq(tenjin.get_s2s_state().total, 50, "size")
end)

-- -------------------------------------------------------------------------------------------------------------
-- 1.1.0: flush_s2s

case("flush_s2s takes a boolean or nothing", function()
  started()
  tenjin.purchase_s2s(GOLD)
  one_request()
  mock.answer(500)
  frame()

  for _, value in ipairs({ "false", "true", 0, 1, {}, print }) do
    raises(function() tenjin.flush_s2s(value) end, "force must be a boolean or nil")
  end

  frame()
  no_request()
  tenjin.flush_s2s()
  tenjin.flush_s2s(nil)
  tenjin.flush_s2s(false)
  frame()
  no_request()
  tenjin.flush_s2s(true)
  frame()
  one_request()
end)

case("flush_s2s(true) is for the purchases unknown at the call", function()
  started()
  tenjin.purchase_s2s(usd("A"))
  one_request()
  mock.answer(503)
  frame()
  tenjin.flush_s2s(true)
  frame()
  eq(one_request().product_id, "A", "forced")
  tenjin.purchase_s2s(usd("B"))
  mock.answer(200)
  frame()
  eq(one_request().product_id, "B", "new, first time")
  mock.answer(503)
  frame(1000)
  no_request()
  eq(tenjin.get_s2s_state().unknown, 1, "B waits for a call of its own")
end)

case("flush_s2s(true) again during a request", function()
  started()

  for _, name in ipairs({ "A", "B" }) do
    tenjin.purchase_s2s(usd(name))
    one_request()
    mock.answer(503)
    frame()
  end

  tenjin.flush_s2s(true)
  frame()
  eq(one_request().product_id, "A", "A leaves")
  tenjin.flush_s2s(true)
  tenjin.flush_s2s(true)
  no_request()
  mock.answer(503)
  frame()
  eq(one_request().product_id, "B", "B once")
  mock.answer(503)
  frame(1000)
  no_request()
end)

case("a forced send that could not be saved goes out later, once", function()
  started()
  tenjin.purchase_s2s(GOLD)
  one_request()
  mock.answer(503)
  frame()
  tenjin.flush_s2s(true)
  mock.break_storage(true)
  frame()
  no_request()
  eq(tenjin.get_s2s_state().unknown, 1, "still unknown")
  mock.break_storage(false)
  frame(15)
  one_request()
  mock.answer(503)
  frame(1000)
  no_request()
end)

-- -------------------------------------------------------------------------------------------------------------
-- 1.1.0: answers, logs, numbers

case("the SDK key and the ids of the player stay out of the log and the listener", function()
  launch({ ["tenjin.sdk_key"] = "SECRETKEY1" })
  mock.sdk({ installation_id = "inst-secret-1", advertising_id = "gaid-secret-1" })
  tenjin.set_customer_user_id("mail@example.com")
  tenjin.init({ consent = true })
  tenjin.purchase_s2s(GOLD)
  one_request()
  mock.answer(400, true, "bad request /v0/purchase?api_key=SECRETKEY1&analytics_installation_id=inst-secret-1"
    .. "&advertising_id=gaid-secret-1&customer_user_id=mail%40example.com (mail@example.com)")
  frame()
  local text = table.concat(mock.logs(), "\n")

  for _, item in ipairs(events) do
    for _, value in pairs(item.data) do
      text = text .. "\n" .. tostring(value)
    end
  end

  for _, secret in ipairs({ "SECRETKEY1", "inst-secret-1", "gaid-secret-1", "example.com" }) do
    ok(not text:find(secret, 1, true), secret .. " leaked")
  end

  ok(text:find("api_key=***", 1, true), "the rest of the answer is there")
end)

case("redact", function()
  eq(mock.redact("id 42, 1429, x42", "42"), "id ***, 1429, x42", "a short secret only as a word")
  eq(mock.redact("xSECRETKEY1y", "SECRETKEY1"), "x***y", "a long one anywhere")
  eq(mock.redact("a", ""), "a", "an empty one")
end)

case("answers of the server", function()
  local function parse_answer(data, complete, status, body)
    local got_complete, got_status, got_body = mock.parse_answer(data)
    eq(got_complete, complete, "complete: " .. data)
    eq(got_status, status, "status: " .. data)
    eq(got_body, body or "", "body: " .. data)
  end

  parse_answer("", false, 0)
  parse_answer("HTTP/1.1 20", false, 0)
  parse_answer("HTTP/1.1 200", false, 200)
  parse_answer("HTTP/1.1 200 OK\r\nContent-Length: 2\r\n", false, 200)
  parse_answer("HTTP/1.1 200 OK\r\nContent-Length: 2\r\n\r\no", false, 200, "o")
  parse_answer("HTTP/1.1 200 OK\r\ncontent-LENGTH:2\r\n\r\nok", true, 200, "ok")
  parse_answer("HTTP/1.1 200 OK\r\nX-Content-Length: 2\r\n\r\nok", false, 200, "ok")
  parse_answer("HTTP/1.1 200 OK\r\nContent-Length: x\r\n\r\nok", false, 200, "ok")
  parse_answer("HTTP/1.1 204 No Content\r\n\r\n", true, 204)
  parse_answer("HTTP/1.1 100 Continue\r\n\r\n", false, 0)
  parse_answer("HTTP/1.1 100 Continue\r\n\r\nHTTP/1.1 503 No\r\nContent-Length: 0\r\n\r\n", true, 503)
  parse_answer("<html>200</html>", false, 0)
  parse_answer("HTTP/1.1 2x0 OK\r\n\r\n", false, 0)
end)

case("s2s: prices", function()
  started()

  for _, item in ipairs({ { 0.99, "0.99" }, { 99, "99" }, { 0.1 + 0.2, "0.3" }, { 1234567.89, "1234567.89" },
    { 0, "0" }, { 1e9, "1000000000" }, { 0.07, "0.07" } }) do
    tenjin.purchase_s2s({ product_id = "p", currency = "USD", price = item[1] })
    eq(one_request().price, item[2], "price")
    mock.answer(200)
    frame()
  end
end)

case("s2s: a locale with a decimal comma", function()
  if not mock.locale("de_DE.utf8") then
    print("  (no de_DE.utf8 locale, the decimal comma is not checked)")
    return
  end

  launch()
  tenjin.purchase_s2s(GOLD)
  ok(saved():find("price=0.98999999999999999&", 1, true), "the file")
  quit()
  launch()
  tenjin.init({ consent = true })
  frame()
  eq(one_request().price, "0.99", "the request")
end)

case("s2s: iOS sends the identifier for vendor", function()
  mock.sdk({ vendor_id = "VENDOR-1" })
  started()
  tenjin.purchase_s2s(GOLD)
  eq(one_request().developer_device_id, "VENDOR-1", "developer_device_id")
end)

case("a warning when the server certificate is not checked", function()
  launch()
  tenjin.init({ consent = true })
  ok(find_log(mock.logs(), "network.ssl_certificates is empty"), "warned")
  quit()
  launch({ ["network.ssl_certificates"] = "/builtins/ca-certificates/cacert.pem" })
  tenjin.init({ consent = true })
  ok(not find_log(mock.logs(), "ssl_certificates"), "no warning")
end)

function M.run(print, dir)
  DIR = dir
  sys = {
    get_save_file = function(title, name)
      return DIR .. "/" .. title .. "_" .. name
    end,
  }

  local passed, failed = 0, 0

  for _, item in ipairs(cases) do
    reset()
    local success, err = pcall(item.fn)

    if success then
      passed = passed + 1
    else
      failed = failed + 1
      print("FAIL " .. item.name .. ": " .. tostring(err))
    end
  end

  reset()
  return passed, failed
end

return M
