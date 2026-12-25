// Host harness: runs the extension (tenjin.cpp, s2s.cpp, storage_file.cpp) in a plain Lua with the engine
// replaced by test/host_sdk.h, the Tenjin SDK and the network by mocks. Cases drive it through the `mock`
// module: launches, time, SDK ids, server answers, app events. Built by test/host.sh as tenjin_host.so.
#include "host_sdk.h"

#include <locale.h>
#include <stdarg.h>
#include <string.h>
#include <deque>
#include <map>
#include <string>
#include <vector>

#include "../../tenjin/src/platform.h"
#include "../../tenjin/src/s2s.h"

#if defined(TENJIN_HOST_LEGACY)
extern HostExtension g_HostExtension;
#else
extern HostExtensionDecl g_HostExtensionDecl;
static HostExtension g_HostExtension;
#endif

static uint64_t g_Monotonic = 1000ull * 1000000ull;
static uint64_t g_Wall = 1765000000ull * 1000000ull;
static std::map<std::string, std::string> g_Config;
static std::vector<std::string> g_Logs;
static std::vector<std::string> g_Calls;
static bool g_Launched = false;
static lua_State* g_L = 0;

// SDK state of the current process
static bool g_CreateOk = true;
static bool g_Created = false;
static bool g_Cmp = false;
static bool g_OptedIn = false;
static std::string g_VendorId;
static std::string g_InstallationId = "inst-1";
static std::string g_AdvertisingId = "gaid-1";

// Network of the current process
struct Sent
{
    uint32_t id;
    std::string query;
};

static std::vector<Sent> g_Sent;
static std::deque<uint32_t> g_Outstanding;
static std::deque<dmTenjin::Answer> g_Answers;
static bool g_CutUnsent = false;
static bool g_TransportOk = true;
static bool g_TransportUp = false;
static std::string g_Url;
static std::string g_UserAgent;

uint64_t HostMonotonicTime()
{
    return g_Monotonic;
}

uint64_t HostWallTime()
{
    return g_Wall;
}

const char* HostConfigString(const char* key, const char* default_value)
{
    std::map<std::string, std::string>::iterator it = g_Config.find(key);
    return it == g_Config.end() ? default_value : it->second.c_str();
}

int HostConfigInt(const char* key, int default_value)
{
    std::map<std::string, std::string>::iterator it = g_Config.find(key);
    return it == g_Config.end() ? default_value : atoi(it->second.c_str());
}

void HostLog(const char* level, const char* format, ...)
{
    char buffer[2048];
    va_list args;
    va_start(args, format);
    vsnprintf(buffer, sizeof(buffer), format, args);
    va_end(args);
    g_Logs.push_back(std::string(level) + ": " + buffer);
}

namespace dmSys
{
bool g_HostRenameFails = false;
}

static bool SetRenameFails(bool fails)
{
    bool had = dmSys::g_HostRenameFails;
    dmSys::g_HostRenameFails = fails;
    return had;
}

static void Call(const std::string& text)
{
    g_Calls.push_back(text);
}

namespace dmTenjin
{

bool BridgeCreate(const SdkSettings& settings)
{
    char text[512];
    snprintf(text, sizeof(text), "create %s %s %d", settings.sdk_key.c_str(), settings.app_store.c_str(),
             settings.cache_events);
    Call(text);
    g_Created = g_CreateOk;
    return g_CreateOk;
}

void BridgeSetCustomerUserId(const std::string& id)
{
    Call("customer_user_id " + id);
}

void BridgeSetGoogleDma(bool ad_personalization, bool ad_user_data)
{
    Call(std::string("google_dma ") + (ad_personalization ? "1" : "0") + " " + (ad_user_data ? "1" : "0"));
}

bool BridgeSetConsent(Consent consent)
{
    static const char* NAMES[] = {"out", "in", "cmp"};
    Call(std::string("consent ") + NAMES[consent]);
    g_OptedIn = consent == CONSENT_IN || (consent == CONSENT_CMP && g_Cmp);
    return g_OptedIn;
}

void BridgeConnect()
{
    Call("connect");
}

void BridgeEvent(const std::string& name)
{
    Call("event " + name);
}

void BridgeEventWithValue(const std::string& name, int value)
{
    char text[32];
    snprintf(text, sizeof(text), " %d", value);
    Call("event " + name + text);
}

void BridgePurchase(const StorePurchase& p)
{
    char text[64];
    snprintf(text, sizeof(text), " %d %.14g", p.quantity, p.price);
    Call("purchase " + p.product_id + " " + p.currency + text + " receipt=" + p.receipt +
         " signature=" + p.signature + " transaction=" + p.transaction_id);
}

std::string BridgeGetInstallationId()
{
    return g_Created ? g_InstallationId : std::string();
}

std::string BridgeGetAdvertisingId()
{
    return g_Created && g_OptedIn ? g_AdvertisingId : std::string();
}

void BridgeGetDeviceInfo(DeviceInfo* info)
{
    info->bundle_id = "com.example.game";
    info->platform = "android";
    info->os_version = "34";
    info->os_version_release = "14";
    info->app_version = "1.2.3";
    info->locale = "ru-RU";
    info->device_model = "Pixel 8";
    info->vendor_id = g_VendorId;
}

bool TransportInit(const std::string& url, const std::string& user_agent)
{
    g_Url = url;
    g_UserAgent = user_agent;
    g_TransportUp = g_TransportOk;
    return g_TransportOk;
}

void TransportSend(uint32_t id, const std::string& query)
{
    Sent sent;
    sent.id = id;
    sent.query = query;
    g_Sent.push_back(sent);
    g_Outstanding.push_back(id);
}

bool TransportPoll(Answer* answer)
{
    if (g_Answers.empty())
        return false;

    *answer = g_Answers.front();
    g_Answers.pop_front();
    return true;
}

// Requests without an answer were written to the socket, unless mock.sdk{ cut_unsent = true }: then they never left
void TransportFinal(std::vector<Answer>* answers)
{
    answers->assign(g_Answers.begin(), g_Answers.end());

    for (size_t i = 0; g_CutUnsent && i < g_Outstanding.size(); ++i)
    {
        Answer answer;
        answer.id = g_Outstanding[i];
        answer.status = 0;
        answer.sent = false;
        answers->push_back(answer);
    }

    g_TransportUp = false;
}

} // namespace dmTenjin

static dmExtension::Params Params()
{
    dmExtension::Params params;
    params.m_ConfigFile = 0;
    params.m_L = g_L;
    return params;
}

static void Advance(double seconds)
{
    g_Monotonic += (uint64_t)(seconds * 1000000.0);
    g_Wall += (uint64_t)(seconds * 1000000.0);
}

// mock.config(key, value): game.project value for the next launch, nil removes it
static int Config(lua_State* L)
{
    const char* key = luaL_checkstring(L, 1);

    if (lua_isnil(L, 2))
        g_Config.erase(key);
    else
        g_Config[key] = luaL_checkstring(L, 2);

    return 0;
}

static void ClearModule(lua_State* L)
{
    lua_pushnil(L);
    lua_setglobal(L, "tenjin");
    lua_getglobal(L, "package");
    lua_getfield(L, -1, "loaded");
    lua_pushnil(L);
    lua_setfield(L, -2, "tenjin");
    lua_pop(L, 2);
}

// mock.launch(): the app starts, the tenjin module appears
static int Launch(lua_State* L)
{
    if (g_Launched)
        return luaL_error(L, "already launched");

#if !defined(TENJIN_HOST_LEGACY)
    g_HostExtension = HostExtension();
    if (g_HostExtensionDecl.register_fn(&g_HostExtension) != dmExtension::RESULT_OK)
        return luaL_error(L, "register failed");
#endif
    dmExtension::AppParams app;
    app.m_ConfigFile = 0;
    g_HostExtension.app_initialize(&app);
    dmExtension::Params params = Params();
    g_HostExtension.initialize(&params);
    g_Launched = true;
    return 0;
}

// mock.quit(): the process ends; the next launch is a new process with a new SDK
static int Quit(lua_State* L)
{
    if (!g_Launched)
        return luaL_error(L, "not launched");

    dmExtension::Params params = Params();
    g_HostExtension.finalize(&params);
    dmExtension::AppParams app;
    app.m_ConfigFile = 0;
    g_HostExtension.app_finalize(&app);
#if !defined(TENJIN_HOST_LEGACY)
    if (g_HostExtensionDecl.unregister_fn)
        g_HostExtensionDecl.unregister_fn(&g_HostExtension);
#endif
    g_Launched = false;
    g_Created = false;
    g_OptedIn = false;
    g_Sent.clear();
    g_Outstanding.clear();
    g_Answers.clear();
    ClearModule(L);
    return 0;
}

// mock.reboot(): sys.reboot, the Lua side starts over, the extension stays
static int Reboot(lua_State* L)
{
    dmExtension::Params params = Params();
    g_HostExtension.finalize(&params);
    ClearModule(L);
    g_HostExtension.initialize(&params);
    return 0;
}

// mock.update([seconds]): time passes, then one engine frame
static int Update(lua_State* L)
{
    Advance(luaL_optnumber(L, 1, 0));
    dmExtension::Params params = Params();
    g_HostExtension.update(&params);
    return 0;
}

static int AdvanceClock(lua_State* L)
{
    Advance(luaL_checknumber(L, 1));
    return 0;
}

// mock.event("activate" | "deactivate" | "iconify" | "deiconify" | "resize" | "started" | "deleting"): the engine
// event of 1.14.2, or what 1.14.1 sent for it (TENJIN_HOST_LEGACY), nothing when it had none
static int Event(lua_State* L)
{
    const char* name = luaL_checkstring(L, 1);
    dmExtension::Params params = Params();

#if defined(TENJIN_HOST_LEGACY)
    dmExtension::Event event;

    if (strcmp(name, "deactivate") == 0)
        event.m_Event = dmExtension::EVENT_ID_DEACTIVATEAPP;
    else if (strcmp(name, "activate") == 0)
        event.m_Event = dmExtension::EVENT_ID_ACTIVATEAPP;
    else if (strcmp(name, "iconify") == 0)
        event.m_Event = dmExtension::EVENT_ID_ICONIFYAPP;
    else if (strcmp(name, "deiconify") == 0)
        event.m_Event = dmExtension::EVENT_ID_DEICONIFYAPP;
    else if (strcmp(name, "started") == 0)
        event.m_Event = dmExtension::EVENT_ID_ENGINE_INITIALIZED;
    else if (strcmp(name, "deleting") == 0)
        event.m_Event = dmExtension::EVENT_ID_ENGINE_DELETE;
    else if (strcmp(name, "resize") == 0)
        return 0;
    else
        return luaL_error(L, "unknown event %s", name);

    g_HostExtension.on_event(&params, &event);
#else
    bool started = strcmp(name, "started") == 0;

    if (started || strcmp(name, "deleting") == 0)
    {
        dmEngine::StateEvent event;
        event.m_State = started ? dmEngine::STATE_INITIALIZED : dmEngine::STATE_DELETE_BEGIN;
        g_HostExtension.on_event(&params, dmEngine::EVENT_STATE, &event, sizeof(event));
        return 0;
    }

    dmEngine::WindowEvent event = dmEngine::WindowEvent();

    if (strcmp(name, "deactivate") == 0)
        event.m_Type = dmEngine::WINDOW_EVENT_FOCUS_LOST;
    else if (strcmp(name, "activate") == 0)
        event.m_Type = dmEngine::WINDOW_EVENT_FOCUS_GAINED;
    else if (strcmp(name, "iconify") == 0)
        event.m_Type = dmEngine::WINDOW_EVENT_MINIMIZED;
    else if (strcmp(name, "deiconify") == 0)
        event.m_Type = dmEngine::WINDOW_EVENT_RESTORED;
    else if (strcmp(name, "resize") == 0)
    {
        event.m_Type = dmEngine::WINDOW_EVENT_RESIZED;
        event.m_Data.m_Resized.m_Width = 1080;
        event.m_Data.m_Resized.m_Height = 1920;
    }
    else
        return luaL_error(L, "unknown event %s", name);

    g_HostExtension.on_event(&params, dmEngine::EVENT_WINDOW, &event, sizeof(event));
#endif
    return 0;
}

static int PushStrings(lua_State* L, std::vector<std::string>* list)
{
    lua_newtable(L);

    for (size_t i = 0; i < list->size(); ++i)
    {
        lua_pushlstring(L, (*list)[i].data(), (*list)[i].size());
        lua_rawseti(L, -2, (int)i + 1);
    }

    list->clear();
    return 1;
}

// mock.calls(): SDK calls since the last call, as strings
static int Calls(lua_State* L)
{
    return PushStrings(L, &g_Calls);
}

// mock.logs(): engine log lines since the last call
static int Logs(lua_State* L)
{
    return PushStrings(L, &g_Logs);
}

// mock.requests(): S2S requests sent since the last call, { id, query }
static int Requests(lua_State* L)
{
    lua_newtable(L);

    for (size_t i = 0; i < g_Sent.size(); ++i)
    {
        lua_newtable(L);
        lua_pushinteger(L, g_Sent[i].id);
        lua_setfield(L, -2, "id");
        lua_pushlstring(L, g_Sent[i].query.data(), g_Sent[i].query.size());
        lua_setfield(L, -2, "query");
        lua_rawseti(L, -2, (int)i + 1);
    }

    g_Sent.clear();
    return 1;
}

// mock.answer(status, sent, body): the oldest request without an answer gets one; seen on the next frame
static int Answer(lua_State* L)
{
    if (g_Outstanding.empty())
        return luaL_error(L, "no request waits for an answer");

    dmTenjin::Answer answer;
    answer.id = g_Outstanding.front();
    answer.status = (int)luaL_checkinteger(L, 1);
    answer.sent = lua_isnoneornil(L, 2) ? true : lua_toboolean(L, 2) != 0;
    answer.body = luaL_optstring(L, 3, "");
    g_Outstanding.pop_front();
    g_Answers.push_back(answer);
    return 0;
}

static int Outstanding(lua_State* L)
{
    lua_pushinteger(L, (lua_Integer)g_Outstanding.size());
    return 1;
}

// mock.sdk{ create_ok, cmp, installation_id, advertising_id, transport_ok, cut_unsent, vendor_id }: only the given fields change
static int Sdk(lua_State* L)
{
    luaL_checktype(L, 1, LUA_TTABLE);
    lua_getfield(L, 1, "create_ok");
    if (!lua_isnil(L, -1))
        g_CreateOk = lua_toboolean(L, -1) != 0;
    lua_getfield(L, 1, "cmp");
    if (!lua_isnil(L, -1))
        g_Cmp = lua_toboolean(L, -1) != 0;
    lua_getfield(L, 1, "installation_id");
    if (!lua_isnil(L, -1))
        g_InstallationId = luaL_checkstring(L, -1);
    lua_getfield(L, 1, "advertising_id");
    if (!lua_isnil(L, -1))
        g_AdvertisingId = luaL_checkstring(L, -1);
    lua_getfield(L, 1, "transport_ok");
    if (!lua_isnil(L, -1))
        g_TransportOk = lua_toboolean(L, -1) != 0;
    lua_getfield(L, 1, "cut_unsent");
    if (!lua_isnil(L, -1))
        g_CutUnsent = lua_toboolean(L, -1) != 0;
    lua_getfield(L, 1, "vendor_id");
    if (!lua_isnil(L, -1))
        g_VendorId = luaL_checkstring(L, -1);
    lua_pop(L, 7);
    return 0;
}

static int Transport(lua_State* L)
{
    lua_newtable(L);
    lua_pushstring(L, g_Url.c_str());
    lua_setfield(L, -2, "url");
    lua_pushstring(L, g_UserAgent.c_str());
    lua_setfield(L, -2, "user_agent");
    lua_pushboolean(L, g_TransportUp);
    lua_setfield(L, -2, "up");
    return 1;
}

// mock.file(path): contents or nil
static int File(lua_State* L)
{
    FILE* file = fopen(luaL_checkstring(L, 1), "rb");

    if (!file)
    {
        lua_pushnil(L);
        return 1;
    }

    std::string data;
    char buffer[4096];
    size_t read;

    while ((read = fread(buffer, 1, sizeof(buffer), file)) > 0)
        data.append(buffer, read);

    fclose(file);
    lua_pushlstring(L, data.data(), data.size());
    return 1;
}

// mock.write(path, data): puts a saved queue in place before a launch
static int Write(lua_State* L)
{
    size_t len;
    const char* data = luaL_checklstring(L, 2, &len);
    FILE* file = fopen(luaL_checkstring(L, 1), "wb");

    if (!file)
        return luaL_error(L, "can't write");

    fwrite(data, 1, len, file);
    fclose(file);
    return 0;
}

// mock.break_storage(fails): the last step of a write, the replace, fails
static int BreakStorage(lua_State* L)
{
    dmSys::g_HostRenameFails = lua_toboolean(L, 1) != 0;
    return 0;
}

// mock.crash(): the process is killed. Nothing of the extension runs any more, only the files stay
static int Crash(lua_State* L)
{
    if (!g_Launched)
        return luaL_error(L, "not launched");

    dmExtension::Params params = Params();
    bool had = SetRenameFails(true);
    g_HostExtension.finalize(&params);
    dmExtension::AppParams app;
    app.m_ConfigFile = 0;
    g_HostExtension.app_finalize(&app);
    SetRenameFails(had);
    g_Launched = false;
    g_Created = false;
    g_OptedIn = false;
    g_Sent.clear();
    g_Outstanding.clear();
    g_Answers.clear();
    ClearModule(L);
    return 0;
}

// mock.parse_answer(data): complete, status, body
static int Parse(lua_State* L)
{
    size_t len;
    const char* data = luaL_checklstring(L, 1, &len);
    int status = 0;
    std::string body;
    lua_pushboolean(L, dmTenjin::ParseAnswer(std::string(data, len), &status, &body));
    lua_pushinteger(L, status);
    lua_pushlstring(L, body.data(), body.size());
    return 3;
}

// mock.redact(text, secret, ...)
static int RedactText(lua_State* L)
{
    std::string text = luaL_checkstring(L, 1);
    std::vector<std::string> secrets;

    for (int i = 2; i <= lua_gettop(L); ++i)
        secrets.push_back(luaL_checkstring(L, i));

    dmTenjin::Redact(&text, secrets);
    lua_pushlstring(L, text.data(), text.size());
    return 1;
}

// mock.locale(name): setlocale(LC_NUMERIC), false when the system has no such locale
static int Locale(lua_State* L)
{
    lua_pushboolean(L, setlocale(LC_NUMERIC, luaL_checkstring(L, 1)) != 0);
    return 1;
}

static int Wall(lua_State* L)
{
    lua_pushnumber(L, (lua_Number)(g_Wall / 1000000ull));
    return 1;
}

static const luaL_Reg MOCK[] = {
    {"config", Config},
    {"launch", Launch},
    {"quit", Quit},
    {"reboot", Reboot},
    {"update", Update},
    {"advance", AdvanceClock},
    {"event", Event},
    {"calls", Calls},
    {"logs", Logs},
    {"requests", Requests},
    {"answer", Answer},
    {"outstanding", Outstanding},
    {"sdk", Sdk},
    {"transport", Transport},
    {"file", File},
    {"write", Write},
    {"wall", Wall},
    {"break_storage", BreakStorage},
    {"crash", Crash},
    {"parse_answer", Parse},
    {"redact", RedactText},
    {"locale", Locale},
    {0, 0},
};

extern "C" int luaopen_tenjin_host(lua_State* L)
{
    g_L = L;
    luaL_register(L, "mock", MOCK);
    return 1;
}
