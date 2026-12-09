// dmsdk stand-in for host tests (test/host.sh): Lua from the host, a clock, game.project and the extension
// lifecycle driven by the test harness (test/host/tenjin_host.cpp).
#ifndef TENJIN_HOST_SDK_H
#define TENJIN_HOST_SDK_H

#include <lua.hpp>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <unistd.h>

// Provided by the harness
uint64_t HostMonotonicTime();
uint64_t HostWallTime();
const char* HostConfigString(const char* key, const char* default_value);
int HostConfigInt(const char* key, int default_value);
void HostLog(const char* level, const char* format, ...) __attribute__((format(printf, 2, 3)));

// A block, as in the engine: `if (x) dmLogInfo(...); else` must not compile here either
#define dmLogWarning(...) { HostLog("WARNING", __VA_ARGS__); }
#define dmLogError(...) { HostLog("ERROR", __VA_ARGS__); }
#define dmLogInfo(...) { HostLog("INFO", __VA_ARGS__); }

namespace dmTime
{
inline uint64_t GetMonotonicTime()
{
    return HostMonotonicTime();
}

inline uint64_t GetTime()
{
    return HostWallTime();
}
} // namespace dmTime

namespace dmConfigFile
{
typedef void* HConfig;

inline const char* GetString(HConfig, const char* key, const char* default_value)
{
    return HostConfigString(key, default_value);
}

inline int32_t GetInt(HConfig, const char* key, int32_t default_value)
{
    return HostConfigInt(key, default_value);
}
} // namespace dmConfigFile

namespace dmSys
{
enum Result
{
    RESULT_OK = 0,
    RESULT_UNKNOWN = -1000,
};

inline Result Rename(const char* dst, const char* src)
{
    return rename(src, dst) == 0 ? RESULT_OK : RESULT_UNKNOWN;
}

inline Result Unlink(const char* path)
{
    return unlink(path) == 0 ? RESULT_OK : RESULT_UNKNOWN;
}
} // namespace dmSys

struct HostStackCheck
{
    lua_State* m_L;
    int m_Expected;

    HostStackCheck(lua_State* L, int diff) : m_L(L), m_Expected(lua_gettop(L) + diff) {}

    ~HostStackCheck()
    {
        if (lua_gettop(m_L) != m_Expected)
        {
            fprintf(stderr, "Lua stack is %d, expected %d\n", lua_gettop(m_L), m_Expected);
            abort();
        }
    }
};

#define DM_LUA_STACK_CHECK(L, diff) HostStackCheck host_stack_check(L, diff)

namespace dmScript
{
// The engine calls listeners with the script instance as self; the host has none and passes nil
struct LuaCallbackInfo
{
    lua_State* m_L;
    int m_Function;
};

inline LuaCallbackInfo* CreateCallback(lua_State* L, int index)
{
    LuaCallbackInfo* callback = new LuaCallbackInfo();
    callback->m_L = L;
    lua_pushvalue(L, index);
    callback->m_Function = luaL_ref(L, LUA_REGISTRYINDEX);
    return callback;
}

inline bool IsCallbackValid(LuaCallbackInfo* callback)
{
    return callback && callback->m_Function != LUA_NOREF;
}

inline void DestroyCallback(LuaCallbackInfo* callback)
{
    luaL_unref(callback->m_L, LUA_REGISTRYINDEX, callback->m_Function);
    delete callback;
}

inline lua_State* GetCallbackLuaContext(LuaCallbackInfo* callback)
{
    return callback->m_L;
}

inline bool SetupCallback(LuaCallbackInfo* callback)
{
    lua_rawgeti(callback->m_L, LUA_REGISTRYINDEX, callback->m_Function);
    lua_pushnil(callback->m_L);
    return true;
}

// Reads the callback, so ASan catches a teardown of one destroyed during the call
inline void TeardownCallback(LuaCallbackInfo* callback)
{
    volatile int function = callback->m_Function;
    (void)function;
}

inline int PCall(lua_State* L, int nargs, int nresults)
{
    int result = lua_pcall(L, nargs, nresults, 0);

    if (result != 0)
    {
        HostLog("ERROR", "listener failed: %s", lua_tostring(L, -1));
        lua_pop(L, 1);
    }

    return result;
}
} // namespace dmScript

namespace dmExtension
{
enum Result
{
    RESULT_OK = 0,
};

enum EventID
{
    EVENT_ID_ACTIVATEAPP,
    EVENT_ID_DEACTIVATEAPP,
    EVENT_ID_ICONIFYAPP,
    EVENT_ID_DEICONIFYAPP,
    EVENT_ID_ENGINE_INITIALIZED,
    EVENT_ID_ENGINE_DELETE,
};

struct AppParams
{
    dmConfigFile::HConfig m_ConfigFile;
};

struct Params
{
    dmConfigFile::HConfig m_ConfigFile;
    lua_State* m_L;
};

struct Event
{
    EventID m_Event;
};
} // namespace dmExtension

struct HostExtension
{
    dmExtension::Result (*app_initialize)(dmExtension::AppParams*);
    dmExtension::Result (*app_finalize)(dmExtension::AppParams*);
    dmExtension::Result (*initialize)(dmExtension::Params*);
    dmExtension::Result (*update)(dmExtension::Params*);
    void (*on_event)(dmExtension::Params*, const dmExtension::Event*);
    dmExtension::Result (*finalize)(dmExtension::Params*);
};

// The harness drives the extension through these instead of the engine
#define DM_DECLARE_EXTENSION(symbol, name, app_init, app_final, init, update, on_event, final)                        \
    HostExtension g_HostExtension = {app_init, app_final, init, update, on_event, final};

#endif
