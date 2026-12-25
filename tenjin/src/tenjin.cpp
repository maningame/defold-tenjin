// Tenjin for Defold (maningame/defold-tenjin): the tenjin Lua module.
//
// SDK calls go to the platform bridge (platform.h); calls made before tenjin.init wait in a buffer. S2S purchases
// live in the queue (s2s.cpp): this file feeds it engine time and device ids, runs it every frame from the
// extension update, sends and saves through the platform and calls the game listener. Rules: SPEC.md.

#define EXTENSION_NAME Tenjin
#define LIB_NAME "Tenjin"
#define MODULE_NAME "tenjin"
#undef DLIB_LOG_DOMAIN // the build defines it from ext.manifest as "TENJIN"
#define DLIB_LOG_DOMAIN LIB_NAME

#if defined(TENJIN_HOST)
#include "host_sdk.h"
#else
#include <dmsdk/sdk.h>
#endif

// Defold 1.14.2 declares extensions through a register callback and sends generic engine events; 1.14.1 has
// neither, and 1.14.2 warns about the legacy event callback. DM_DECLARE_EXTENSION_3 tells them apart.
#if defined(DM_DECLARE_EXTENSION_3)
#define TENJIN_ENGINE_EVENTS
#endif

#include "platform.h"

#if defined(TENJIN_SUPPORTED)

#if !defined(TENJIN_HOST)
#include <dmsdk/dlib/log.h>
#include <dmsdk/dlib/time.h>
#if defined(TENJIN_ENGINE_EVENTS)
#include <dmsdk/engine/engine_event_gen.hpp>
#endif
#endif

#include <assert.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <deque>
#include <vector>

#include "s2s.h"

namespace dmTenjin
{

static const char* VERSION = "1.1.0";
static const char* S2S_URL = "https://track.tenjin.com/v0/purchase";
static const size_t MAX_BUFFERED_CALLS = 100;
static const size_t MAX_KEPT_REPORTS = 100;

struct Call
{
    enum Type
    {
        TYPE_EVENT,
        TYPE_EVENT_WITH_VALUE,
        TYPE_PURCHASE,
    };

    Type type;
    std::string name;
    int value;
    StorePurchase purchase;
};

struct Context
{
    SdkSettings settings;
    std::string s2s_url;
    std::string title;
    DeviceInfo device;
    Queue queue;
    dmScript::LuaCallbackInfo* listener;
    // Listeners replaced while one of them runs: destroyed once it returns
    std::vector<dmScript::LuaCallbackInfo*> retired;
    bool dispatching;
    std::deque<Report> reports;
    std::vector<Call> calls;

    bool created;
    bool initialized;
    bool transport_ready;
    bool queue_loaded;
    double load_after;
    bool load_reported;
    bool retry_unknown;
    bool check_certificates;
    // What the answer must not carry into the log and the listener
    std::vector<std::string> secrets;

    bool has_dma;
    bool dma_personalization;
    bool dma_user_data;
    bool has_customer;
    std::string customer_user_id;

    Context()
        : listener(0)
        , dispatching(false)
        , created(false)
        , initialized(false)
        , transport_ready(false)
        , queue_loaded(false)
        , load_after(0)
        , load_reported(false)
        , retry_unknown(false)
        , check_certificates(false)
        , has_dma(false)
        , dma_personalization(false)
        , dma_user_data(false)
        , has_customer(false)
    {
    }
};

static Context* g_Context = 0;

#if defined(TENJIN_FAKE_SDK) && !defined(TENJIN_HOST)
void BridgeSetInstallationIdForTest(const std::string& id); // bridge_fake.cpp
#endif

static double Now()
{
    return (double)dmTime::GetMonotonicTime() / 1000000.0;
}

static int64_t WallTime()
{
    return (int64_t)(dmTime::GetTime() / 1000000);
}

// ---------------------------------------------------------------------------------------------------------------
// S2S pump and listener

// The saved queue, once per process: after sys.reboot the queue in memory is the newest. While the file cannot be
// read nothing is written over it and no purchase is taken; the next try comes after a pause, or now
static bool LoadQueue(bool now_or_never, std::string* error)
{
    Context* c = g_Context;

    if (c->queue_loaded)
        return true;

    if (!now_or_never && Now() < c->load_after)
        return false;

    std::string data;
    LoadResult result = StorageLoad(&data, error);

    if (result == LOAD_FAILED)
    {
        c->load_after = Now() + S2S_BACKOFF_MIN;

        if (!c->load_reported)
        {
            c->load_reported = true;
            c->queue.OnLoadFailed(*error);
        }

        return false;
    }

    c->queue_loaded = true;

    if (result == LOAD_OK)
    {
        c->queue.Load(data, WallTime(), c->retry_unknown);

        // Purchases taken before 1.1.0 or before the player was asked follow the answer given since
        c->queue.SetPermission(c->queue.GetPermission(), Now());
    }

    return true;
}

static void TakeAnswer(Answer* answer, double now)
{
    Redact(&answer->body, g_Context->secrets);
    g_Context->queue.OnResult(answer->id, answer->status, answer->sent, answer->body, now);
}

static void SaveQueue(double now)
{
    std::string data;
    std::string error;

    if (g_Context->queue.TakeSave(now, &data) && !StorageSave(data, &error))
        g_Context->queue.OnSaveFailed(error, now);
}

static void Pump()
{
    Context* c = g_Context;
    double now = Now();
    Answer answer;

    while (TransportPoll(&answer))
        TakeAnswer(&answer, now);

    std::string error;

    if (!LoadQueue(false, &error))
        return;

    c->queue.Tick(WallTime(), now);

    if (c->transport_ready && c->queue.WantsSend(now))
    {
        Identity identity;
        identity.installation_id = BridgeGetInstallationId();
        identity.advertising_id = BridgeGetAdvertisingId();
        identity.vendor_id = c->device.vendor_id;
        identity.bundle_id = c->device.bundle_id;
        identity.platform = c->device.platform;
        identity.os_version = c->device.os_version;
        identity.os_version_release = c->device.os_version_release;
        identity.app_version = c->device.app_version;
        identity.locale = c->device.locale;
        identity.device_model = c->device.device_model;

        Request request;
        std::string save;

        if (c->queue.StartSend(identity, now, &request, &save))
        {
            if (StorageSave(save, &error))
            {
                c->secrets.clear();
                c->secrets.push_back(c->settings.sdk_key);
                c->secrets.push_back(identity.installation_id);
                c->secrets.push_back(identity.advertising_id);
                c->secrets.push_back(identity.vendor_id);
                c->secrets.push_back(request.customer_user_id);
                c->queue.ConfirmSend(request.id);
                TransportSend(request.id, "api_key=" + UrlEncode(c->settings.sdk_key) + "&" + request.query);
            }
            else
            {
                c->queue.AbortSend(request.id, error, now);
            }
        }
    }

    SaveQueue(now);
}

static void LogReport(const Report& report)
{
    std::string line = report.event;
    char number[64];

    for (size_t i = 0; i < report.fields.size(); ++i)
    {
        const Field& field = report.fields[i];

        if (field.type == Field::TYPE_TEXT && field.text.empty())
            continue;

        line += " " + field.key + "=";

        if (field.type == Field::TYPE_TEXT)
            line += field.text;
        else if (field.type == Field::TYPE_FLAG)
            line += field.flag ? "true" : "false";
        else
        {
            snprintf(number, sizeof(number), "%.14g", field.number);
            line += number;
        }
    }

    // dmLog* expand to a block: braces keep if/else intact
    if (report.event == "s2s_error" || report.event == "s2s_expired" || report.event == "s2s_dropped")
    {
        dmLogWarning("%s", line.c_str());
    }
    else
    {
        dmLogInfo("%s", line.c_str());
    }
}

static void PushReport(lua_State* L, const Report& report)
{
    lua_pushlstring(L, report.event.data(), report.event.size());
    lua_newtable(L);

    for (size_t i = 0; i < report.fields.size(); ++i)
    {
        const Field& field = report.fields[i];

        if (field.type == Field::TYPE_TEXT)
            lua_pushlstring(L, field.text.data(), field.text.size());
        else if (field.type == Field::TYPE_FLAG)
            lua_pushboolean(L, field.flag);
        else
            lua_pushnumber(L, field.number);

        lua_setfield(L, -2, field.key.c_str());
    }
}

static void LogReports()
{
    Report report;

    while (g_Context->queue.TakeReport(&report))
    {
        LogReport(report);
        g_Context->reports.push_back(report);

        if (g_Context->reports.size() > MAX_KEPT_REPORTS)
            g_Context->reports.pop_front();
    }
}

// Reports wait for a listener (at most MAX_KEPT_REPORTS), so the ones from the saved queue reach a listener set
// in the first script init
static void DispatchReports()
{
    Context* c = g_Context;
    LogReports();

    while (!c->reports.empty() && c->listener && dmScript::IsCallbackValid(c->listener))
    {
        dmScript::LuaCallbackInfo* listener = c->listener;
        lua_State* L = dmScript::GetCallbackLuaContext(listener);
        DM_LUA_STACK_CHECK(L, 0);

        if (!dmScript::SetupCallback(listener))
            break;

        Report next = c->reports.front();
        c->reports.pop_front();
        PushReport(L, next);

        // The listener may replace itself: it stays alive until the call is over
        c->dispatching = true;
        dmScript::PCall(L, 3, 0);
        c->dispatching = false;
        dmScript::TeardownCallback(listener);

        for (size_t i = 0; i < c->retired.size(); ++i)
            dmScript::DestroyCallback(c->retired[i]);

        c->retired.clear();
    }
}

// ---------------------------------------------------------------------------------------------------------------
// Arguments. Errors are written to `error` and raised by the caller once no C++ object is alive: luaL_error may
// jump over destructors. Functions that can raise have no DM_LUA_STACK_CHECK for the same reason.

typedef char ErrorText[256];

static bool ReadConsent(lua_State* L, int index, Consent* out, ErrorText error, const char* function)
{
    if (lua_type(L, index) == LUA_TBOOLEAN)
    {
        *out = lua_toboolean(L, index) ? CONSENT_IN : CONSENT_OUT;
        return true;
    }

    if (lua_type(L, index) == LUA_TSTRING && strcmp(lua_tostring(L, index), "cmp") == 0)
    {
        *out = CONSENT_CMP;
        return true;
    }

    snprintf(error, sizeof(ErrorText), "tenjin.%s: consent must be true, false or \"cmp\"", function);
    return false;
}

// Optional string field: absent and nil are fine
static bool StringField(lua_State* L, int table, const char* key, bool required, std::string* out, ErrorText error,
                        const char* function)
{
    lua_getfield(L, table, key);
    int type = lua_type(L, -1);

    if (type == LUA_TNIL && !required)
    {
        lua_pop(L, 1);
        return true;
    }

    if (type != LUA_TSTRING && type != LUA_TNUMBER)
    {
        lua_pop(L, 1);
        snprintf(error, sizeof(ErrorText), "tenjin.%s: %s must be a string", function, key);
        return false;
    }

    size_t len = 0;
    const char* value = lua_tolstring(L, -1, &len);
    out->assign(value, len);
    lua_pop(L, 1);
    return true;
}

static bool NumberField(lua_State* L, int table, const char* key, bool required, double* out, ErrorText error,
                        const char* function)
{
    lua_getfield(L, table, key);
    int type = lua_type(L, -1);

    if (type == LUA_TNIL && !required)
    {
        lua_pop(L, 1);
        return true;
    }

    if (type != LUA_TNUMBER)
    {
        lua_pop(L, 1);
        snprintf(error, sizeof(ErrorText), "tenjin.%s: %s must be a number", function, key);
        return false;
    }

    *out = lua_tonumber(L, -1);
    lua_pop(L, 1);
    return true;
}

static bool IsInteger(double value, double min, double max)
{
    return value >= min && value <= max && floor(value) == value;
}

// product_id, currency, price, quantity: the part purchase and purchase_s2s share
static bool ReadPurchase(lua_State* L, const char* function, Purchase* out, ErrorText error)
{
    if (lua_type(L, 1) != LUA_TTABLE)
    {
        snprintf(error, sizeof(ErrorText), "tenjin.%s: expected a table", function);
        return false;
    }

    double quantity = 1;

    if (!StringField(L, 1, "product_id", true, &out->product_id, error, function) ||
        !StringField(L, 1, "currency", true, &out->currency, error, function) ||
        !NumberField(L, 1, "price", true, &out->price, error, function) ||
        !NumberField(L, 1, "quantity", false, &quantity, error, function))
        return false;

    if (!IsInteger(quantity, 1, (double)MAX_QUANTITY))
    {
        snprintf(error, sizeof(ErrorText), "tenjin.%s: quantity must be an integer from 1 to 1000000", function);
        return false;
    }

    out->quantity = (int64_t)quantity;
    const char* problem = CheckPurchase(out);

    if (problem)
    {
        snprintf(error, sizeof(ErrorText), "tenjin.%s: %s", function, problem);
        return false;
    }

    return true;
}

// ---------------------------------------------------------------------------------------------------------------
// SDK calls

static void Replay(const Call& call)
{
    if (call.type == Call::TYPE_EVENT)
        BridgeEvent(call.name);
    else if (call.type == Call::TYPE_EVENT_WITH_VALUE)
        BridgeEventWithValue(call.name, call.value);
    else
        BridgePurchase(call.purchase);
}

static void Submit(const Call& call)
{
    Context* c = g_Context;

    if (c->initialized)
    {
        Replay(call);
        return;
    }

    if (c->calls.size() >= MAX_BUFFERED_CALLS)
    {
        dmLogWarning("%u calls are waiting for tenjin.init, this one is dropped", (unsigned)c->calls.size());
        return;
    }

    c->calls.push_back(call);
}

static std::string UserAgent(const DeviceInfo& device)
{
    return std::string("defold-tenjin/") + VERSION + " (" + device.platform + " " + device.os_version_release +
           "; " + device.device_model + ")";
}

// A "no" of the game counts at once, even when the SDK is not there; a "yes" is what the SDK made of it
static void ApplyConsent(Consent consent)
{
    Queue* queue = &g_Context->queue;

    if (consent == CONSENT_OUT)
        queue->SetPermission(PERMISSION_DENIED, Now());
    else if (!g_Context->created)
        queue->SetPermission(PERMISSION_UNKNOWN, Now());

    if (g_Context->created)
        queue->SetPermission(BridgeSetConsent(consent) ? PERMISSION_ALLOWED : PERMISSION_DENIED, Now());
}

static bool InitImpl(lua_State* L, Consent consent, ErrorText error)
{
    Context* c = g_Context;

    if (c->settings.sdk_key.empty())
    {
        snprintf(error, sizeof(ErrorText), "tenjin.init: tenjin.sdk_key is empty in game.project");
        return false;
    }

    if (!c->created)
    {
        if (!BridgeCreate(c->settings))
        {
            dmLogError("the Tenjin SDK is not available");
            ApplyConsent(consent);
            lua_pushboolean(L, 0);
            return true;
        }

        c->created = true;
        BridgeGetDeviceInfo(&c->device);
        c->transport_ready = TransportInit(c->s2s_url, UserAgent(c->device));

        if (!c->check_certificates)
        {
            dmLogWarning("network.ssl_certificates is empty in game.project: S2S purchases go out without checking the "
                         "server certificate");
        }
    }

    if (c->has_customer)
        BridgeSetCustomerUserId(c->customer_user_id);

    if (c->has_dma)
        BridgeSetGoogleDma(c->dma_personalization, c->dma_user_data);

    ApplyConsent(consent);
    BridgeConnect();

    bool first = !c->initialized;
    c->initialized = true;

    if (first)
    {
        std::vector<Call> calls;
        calls.swap(c->calls);

        for (size_t i = 0; i < calls.size(); ++i)
            Replay(calls[i]);
    }

    if (c->transport_ready)
        c->queue.SetReady(true, Now());

    lua_pushboolean(L, 1);
    return true;
}

static int Init(lua_State* L)
{
    ErrorText error = {0};
    Consent consent = CONSENT_OUT;

    if (lua_type(L, 1) != LUA_TTABLE)
        return luaL_error(L, "tenjin.init: expected a table of options");

    lua_getfield(L, 1, "consent");
    bool ok = ReadConsent(L, -1, &consent, error, "init");
    lua_pop(L, 1);

    if (!ok)
        return luaL_error(L, "%s", error);

    int top = lua_gettop(L);

    if (!InitImpl(L, consent, error))
        return luaL_error(L, "%s", error);

    return lua_gettop(L) - top;
}

static int SetConsent(lua_State* L)
{
    ErrorText error = {0};
    Consent consent = CONSENT_OUT;

    if (!ReadConsent(L, 1, &consent, error, "set_consent"))
        return luaL_error(L, "%s", error);

    // Before init a "yes" waits for init, which brings a consent of its own
    ApplyConsent(consent);
    return 0;
}

static int SetGoogleDma(lua_State* L)
{

    if (lua_type(L, 1) != LUA_TBOOLEAN || lua_type(L, 2) != LUA_TBOOLEAN)
        return luaL_error(L, "tenjin.set_google_dma: expected two booleans, ad_personalization and ad_user_data");

    Context* c = g_Context;
    c->has_dma = true;
    c->dma_personalization = lua_toboolean(L, 1) != 0;
    c->dma_user_data = lua_toboolean(L, 2) != 0;

    if (c->initialized)
        BridgeSetGoogleDma(c->dma_personalization, c->dma_user_data);

    return 0;
}

static bool SetCustomerUserIdImpl(lua_State* L, ErrorText error)
{
    size_t len = 0;
    const char* id = lua_tolstring(L, 1, &len);

    if (len > MAX_FIELD)
    {
        snprintf(error, sizeof(ErrorText), "tenjin.set_customer_user_id: id must be at most 255 bytes");
        return false;
    }

    Context* c = g_Context;
    c->has_customer = true;
    c->customer_user_id.assign(id, len);

    if (c->initialized)
        BridgeSetCustomerUserId(c->customer_user_id);

    return true;
}

static int SetCustomerUserId(lua_State* L)
{
    ErrorText error = {0};

    if (lua_type(L, 1) != LUA_TSTRING && lua_type(L, 1) != LUA_TNUMBER)
        return luaL_error(L, "tenjin.set_customer_user_id: expected a string");

    if (!SetCustomerUserIdImpl(L, error))
        return luaL_error(L, "%s", error);

    return 0;
}

static bool EventImpl(lua_State* L, ErrorText error)
{
    size_t len = 0;
    const char* name = lua_tolstring(L, 1, &len);

    if (len == 0 || len > MAX_FIELD)
    {
        snprintf(error, sizeof(ErrorText), "tenjin.event: name must be 1-255 bytes");
        return false;
    }

    Call call;
    call.type = Call::TYPE_EVENT;
    call.name.assign(name, len);
    call.value = 0;

    if (!lua_isnoneornil(L, 2))
    {
        // Anything but a number fails the integer check below
        double value = lua_type(L, 2) == LUA_TNUMBER ? lua_tonumber(L, 2) : 0.5;

        if (!IsInteger(value, -2147483648.0, 2147483647.0))
        {
            snprintf(error, sizeof(ErrorText), "tenjin.event: value must be an integer from -2^31 to 2^31-1");
            return false;
        }

        call.type = Call::TYPE_EVENT_WITH_VALUE;
        call.value = (int)value;
    }

    Submit(call);
    return true;
}

static int Event(lua_State* L)
{
    ErrorText error = {0};

    if (lua_type(L, 1) != LUA_TSTRING)
        return luaL_error(L, "tenjin.event: name must be a string");

    if (!EventImpl(L, error))
        return luaL_error(L, "%s", error);

    return 0;
}

static bool StorePurchaseImpl(lua_State* L, ErrorText error)
{
    Purchase purchase;
    Call call;
    call.type = Call::TYPE_PURCHASE;
    call.value = 0;

    if (!ReadPurchase(L, "purchase", &purchase, error) ||
        !StringField(L, 1, "receipt", false, &call.purchase.receipt, error, "purchase") ||
        !StringField(L, 1, "signature", false, &call.purchase.signature, error, "purchase") ||
        !StringField(L, 1, "transaction_id", false, &call.purchase.transaction_id, error, "purchase"))
        return false;

    call.purchase.product_id = purchase.product_id;
    call.purchase.currency = purchase.currency;
    call.purchase.quantity = (int)purchase.quantity;
    call.purchase.price = purchase.price;
    Submit(call);
    return true;
}

static int StorePurchaseCall(lua_State* L)
{
    ErrorText error = {0};

    if (!StorePurchaseImpl(L, error))
        return luaL_error(L, "%s", error);

    return 0;
}

// Pushes the id, or nil and the reason; false only for bad arguments
static bool PurchaseS2SImpl(lua_State* L, ErrorText error)
{
    Context* c = g_Context;
    Purchase purchase;
    purchase.customer_user_id = c->customer_user_id;

    if (!ReadPurchase(L, "purchase_s2s", &purchase, error) ||
        !StringField(L, 1, "customer_user_id", false, &purchase.customer_user_id, error, "purchase_s2s"))
        return false;

    const char* problem = CheckPurchase(&purchase);

    if (problem)
    {
        snprintf(error, sizeof(ErrorText), "tenjin.purchase_s2s: %s", problem);
        return false;
    }

    std::string id;
    std::string reason;
    std::string save;

    // On disk before the call returns: the purchase must survive the app dying right after it. Not saved means not
    // taken, so the game may call again without making a second purchase
    bool ok = LoadQueue(true, &reason) && c->queue.Push(purchase, WallTime(), &id, &save, &reason);

    if (ok && StorageSave(save, &reason))
    {
        c->queue.CommitPush(Now());
        lua_pushlstring(L, id.data(), id.size());
        lua_pushnil(L);
    }
    else
    {
        if (ok)
            c->queue.AbortPush(reason);

        lua_pushnil(L);
        lua_pushlstring(L, reason.data(), reason.size());
    }

    Pump();
    return true;
}

static int PurchaseS2S(lua_State* L)
{
    ErrorText error = {0};
    int top = lua_gettop(L);

    if (!PurchaseS2SImpl(L, error))
        return luaL_error(L, "%s", error);

    return lua_gettop(L) - top;
}

static int SetListener(lua_State* L)
{
    Context* c = g_Context;

    if (!lua_isnoneornil(L, 1) && lua_type(L, 1) != LUA_TFUNCTION)
        return luaL_error(L, "tenjin.set_listener: expected a function or nil");

    if (c->listener)
    {
        if (c->dispatching)
            c->retired.push_back(c->listener);
        else
            dmScript::DestroyCallback(c->listener);

        c->listener = 0;
    }

    if (lua_type(L, 1) == LUA_TFUNCTION)
        c->listener = dmScript::CreateCallback(L, 1);

    return 0;
}

static int GetInstallationId(lua_State* L)
{
    DM_LUA_STACK_CHECK(L, 1);
    std::string id = g_Context->created ? BridgeGetInstallationId() : std::string();
    lua_pushlstring(L, id.data(), id.size());
    return 1;
}

static int GetAdvertisingId(lua_State* L)
{
    DM_LUA_STACK_CHECK(L, 1);
    std::string id = g_Context->queue.GetPermission() == PERMISSION_ALLOWED ? BridgeGetAdvertisingId() : std::string();
    lua_pushlstring(L, id.data(), id.size());
    return 1;
}

static int GetS2SState(lua_State* L)
{
    DM_LUA_STACK_CHECK(L, 1);
    State state = g_Context->queue.GetState();
    lua_newtable(L);
    lua_pushinteger(L, (lua_Integer)state.total);
    lua_setfield(L, -2, "total");
    lua_pushinteger(L, (lua_Integer)state.pending);
    lua_setfield(L, -2, "pending");
    lua_pushinteger(L, (lua_Integer)state.unknown);
    lua_setfield(L, -2, "unknown");
    lua_pushboolean(L, state.sending);
    lua_setfield(L, -2, "sending");
    lua_pushboolean(L, state.paused);
    lua_setfield(L, -2, "paused");
    return 1;
}

static int FlushS2S(lua_State* L)
{
    // Force can double revenue: "false" and 0 are true in Lua and must not pass for it
    if (!lua_isnoneornil(L, 1) && lua_type(L, 1) != LUA_TBOOLEAN)
        return luaL_error(L, "tenjin.flush_s2s: force must be a boolean or nil");

    g_Context->queue.Flush(lua_toboolean(L, 1) != 0, Now());
    return 0;
}

static const luaL_Reg Module_methods[] = {
    {"init", Init},
    {"set_consent", SetConsent},
    {"set_google_dma", SetGoogleDma},
    {"set_customer_user_id", SetCustomerUserId},
    {"event", Event},
    {"purchase", StorePurchaseCall},
    {"purchase_s2s", PurchaseS2S},
    {"set_listener", SetListener},
    {"get_installation_id", GetInstallationId},
    {"get_advertising_id", GetAdvertisingId},
    {"get_s2s_state", GetS2SState},
    {"flush_s2s", FlushS2S},
    {0, 0},
};

// sys.get_save_file(<project title>, "tenjin_s2s"): the folder the game saves go to
static std::string DefaultStoragePath(lua_State* L)
{
    std::string path;
    lua_getglobal(L, "sys");

    if (lua_istable(L, -1))
    {
        lua_getfield(L, -1, "get_save_file");
        lua_pushstring(L, g_Context->title.c_str());
        lua_pushstring(L, "tenjin_s2s");

        if (lua_pcall(L, 2, 1, 0) == 0 && lua_type(L, -1) == LUA_TSTRING)
            path = lua_tostring(L, -1);

        lua_pop(L, 1);
    }

    lua_pop(L, 1);
    return path;
}

static void LuaInit(lua_State* L)
{
    int top = lua_gettop(L);
    luaL_register(L, MODULE_NAME, Module_methods);
    lua_pop(L, 1);
    assert(top == lua_gettop(L));
}

} // namespace dmTenjin

static dmExtension::Result AppInitializeTenjin(dmExtension::AppParams* params)
{
    using namespace dmTenjin;
    g_Context = new Context();

    dmConfigFile::HConfig config = params->m_ConfigFile;
    g_Context->settings.sdk_key = dmConfigFile::GetString(config, "tenjin.sdk_key", "");
    g_Context->settings.app_store = dmConfigFile::GetString(config, "tenjin.app_store", "googleplay");
    g_Context->settings.cache_events = dmConfigFile::GetInt(config, "tenjin.cache_events", 1) != 0;
    g_Context->retry_unknown = dmConfigFile::GetInt(config, "tenjin.s2s_retry_unknown", 0) != 0;
    g_Context->check_certificates = dmConfigFile::GetString(config, "network.ssl_certificates", "")[0] != 0;
    g_Context->title = dmConfigFile::GetString(config, "project.title", "defold");
    g_Context->s2s_url = S2S_URL;

#if defined(TENJIN_FAKE_SDK) || defined(TENJIN_HOST)
    // Test builds only: the e2e run points S2S at a mock server
    g_Context->s2s_url = dmConfigFile::GetString(config, "tenjin.test_url", S2S_URL);
#endif

#if defined(TENJIN_FAKE_SDK) && !defined(TENJIN_HOST)
    BridgeSetInstallationIdForTest(
        dmConfigFile::GetString(config, "tenjin.test_installation_id", "00000000-0000-4000-8000-000000000001"));
#endif

    g_Context->queue.SetSeed(dmTime::GetTime() ^ ((uint64_t)(uintptr_t)g_Context << 16) ^ dmTime::GetMonotonicTime());
    return dmExtension::RESULT_OK;
}

static dmExtension::Result InitializeTenjin(dmExtension::Params* params)
{
    using namespace dmTenjin;
    LuaInit(params->m_L);

    if (!g_Context->queue_loaded)
    {
        std::string error;
        StorageSetPath(DefaultStoragePath(params->m_L));
        LoadQueue(true, &error);
    }

    return dmExtension::RESULT_OK;
}

static dmExtension::Result UpdateTenjin(dmExtension::Params* params)
{
    (void)params;
    dmTenjin::Pump();
    dmTenjin::DispatchReports();
    return dmExtension::RESULT_OK;
}

// activated: the app is in front again; backgrounded: it lost focus or was minimized
static void OnAppEvent(bool activated, bool backgrounded)
{
    dmTenjin::Context* c = dmTenjin::g_Context;

    // The SDK wants connect on every resume, not only at launch; it skips repeats within 30 s itself
    if (activated && c->initialized)
    {
        dmTenjin::BridgeConnect();
        c->queue.Wake(dmTenjin::Now());
    }

    if (backgrounded)
        dmTenjin::Pump();
}

#if defined(TENJIN_ENGINE_EVENTS)
// Focus gained, focus lost and minimized are what 1.14.1 called ACTIVATEAPP, DEACTIVATEAPP and ICONIFYAPP
static void OnEventTenjin(dmExtension::Params* params, dmhash_t event_id, const void* data, uint32_t data_size)
{
    (void)params;

    if (event_id != dmEngine::EVENT_WINDOW || !data || data_size != sizeof(dmEngine::WindowEvent))
        return;

    dmEngine::WindowEventType type = ((const dmEngine::WindowEvent*)data)->m_Type;
    OnAppEvent(type == dmEngine::WINDOW_EVENT_FOCUS_GAINED,
               type == dmEngine::WINDOW_EVENT_FOCUS_LOST || type == dmEngine::WINDOW_EVENT_MINIMIZED);
}
#else
static void OnEventTenjin(dmExtension::Params* params, const dmExtension::Event* event)
{
    (void)params;
    int id = (int)event->m_Event;
    OnAppEvent(id == (int)dmExtension::EVENT_ID_ACTIVATEAPP,
               id == (int)dmExtension::EVENT_ID_ICONIFYAPP || id == (int)dmExtension::EVENT_ID_DEACTIVATEAPP);
}
#endif

// Also on sys.reboot: the Lua state goes away with the listener, the SDK and the queue stay
static dmExtension::Result FinalizeTenjin(dmExtension::Params* params)
{
    (void)params;
    dmTenjin::Context* c = dmTenjin::g_Context;

    if (c->listener)
    {
        dmScript::DestroyCallback(c->listener);
        c->listener = 0;
    }

    dmTenjin::Pump();
    return dmExtension::RESULT_OK;
}

static dmExtension::Result AppFinalizeTenjin(dmExtension::AppParams* params)
{
    (void)params;
    using namespace dmTenjin;
    std::vector<Answer> answers;
    TransportFinal(&answers);

    // A request cut before it left goes back to pending, one that was answered in the last frame is settled
    for (size_t i = 0; i < answers.size(); ++i)
        TakeAnswer(&answers[i], Now());

    // Past any pause after a failed write: there is no later
    if (g_Context->queue_loaded)
        SaveQueue(Now() + S2S_BACKOFF_MAX);

    LogReports();
    delete dmTenjin::g_Context;
    dmTenjin::g_Context = 0;
    return dmExtension::RESULT_OK;
}

#if defined(TENJIN_ENGINE_EVENTS)
// Runs before AppInitialize on every engine start
static dmExtension::Result RegisterTenjin(dmExtension::HExtension extension)
{
    dmExtension::SetAppInitializeFn(extension, AppInitializeTenjin);
    dmExtension::SetAppFinalizeFn(extension, AppFinalizeTenjin);
    dmExtension::SetInitializeFn(extension, InitializeTenjin);
    dmExtension::SetFinalizeFn(extension, FinalizeTenjin);
    dmExtension::SetUpdateFn(extension, UpdateTenjin);
    dmExtension::SetEventFn(extension, OnEventTenjin);
    return dmExtension::RESULT_OK;
}

DM_DECLARE_EXTENSION(EXTENSION_NAME, RegisterTenjin, 0)
#else
DM_DECLARE_EXTENSION(EXTENSION_NAME, LIB_NAME, AppInitializeTenjin, AppFinalizeTenjin, InitializeTenjin, UpdateTenjin,
                     OnEventTenjin, FinalizeTenjin)
#endif

#else // Tenjin has no SDK here: no module, games check `if tenjin then`

static dmExtension::Result AppInitializeTenjin(dmExtension::AppParams* params)
{
    (void)params;
    return dmExtension::RESULT_OK;
}

static dmExtension::Result InitializeTenjin(dmExtension::Params* params)
{
    (void)params;
    return dmExtension::RESULT_OK;
}

static dmExtension::Result AppFinalizeTenjin(dmExtension::AppParams* params)
{
    (void)params;
    return dmExtension::RESULT_OK;
}

static dmExtension::Result FinalizeTenjin(dmExtension::Params* params)
{
    (void)params;
    return dmExtension::RESULT_OK;
}

#if defined(TENJIN_ENGINE_EVENTS)
static dmExtension::Result RegisterTenjin(dmExtension::HExtension extension)
{
    dmExtension::SetAppInitializeFn(extension, AppInitializeTenjin);
    dmExtension::SetAppFinalizeFn(extension, AppFinalizeTenjin);
    dmExtension::SetInitializeFn(extension, InitializeTenjin);
    dmExtension::SetFinalizeFn(extension, FinalizeTenjin);
    return dmExtension::RESULT_OK;
}

DM_DECLARE_EXTENSION(EXTENSION_NAME, RegisterTenjin, 0)
#else
DM_DECLARE_EXTENSION(EXTENSION_NAME, LIB_NAME, AppInitializeTenjin, AppFinalizeTenjin, InitializeTenjin, 0, 0,
                     FinalizeTenjin)
#endif

#endif
