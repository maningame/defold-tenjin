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

local function reset()
  if launched then
    quit()
  end

  os.remove(queue_path())
  os.remove(queue_path() .. ".tmp")
  mock.sdk({ create_ok = true, cmp = false, installation_id = "inst-1", advertising_id = "gaid-1", transport_ok = true })

  for _, key in ipairs({ "tenjin.sdk_key", "tenjin.app_store", "tenjin.cache_events", "tenjin.test_url" }) do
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
  eq(mock.transport().user_agent, "defold-tenjin/1.0.1 (android 14; Pixel 8)", "user agent")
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
  started(false)
  tenjin.purchase_s2s(GOLD)
  eq(one_request().advertising_id, "", "opt out")
  mock.answer(200)
  frame()
  tenjin.set_consent("cmp")
  tenjin.purchase_s2s(GOLD)
  eq(one_request().advertising_id, "", "cmp without consent")
  mock.answer(200)
  frame()
  mock.sdk({ cmp = true })
  tenjin.set_consent("cmp")
  tenjin.purchase_s2s(GOLD)
  eq(one_request().advertising_id, "gaid-1", "cmp with consent")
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

case("s2s: 5xx is unknown, resent once at the next launch, then never on its own", function()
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
  launch()
  eq(#take("s2s_resend"), 0, "events wait for a frame")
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
  started()
  os.execute("chmod 500 '" .. DIR .. "'")
  tenjin.purchase_s2s(GOLD)
  frame()
  no_request()
  local errors = take("s2s_error")
  ok(#errors >= 1 and errors[1].reason == "save_failed", "save_failed reported")
  eq(tenjin.get_s2s_state().pending, 1, "still pending in memory")
  os.execute("chmod 700 '" .. DIR .. "'")
  frame(15)
  one_request()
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
