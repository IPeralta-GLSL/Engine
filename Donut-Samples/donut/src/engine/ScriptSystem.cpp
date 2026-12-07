#include <donut/engine/ScriptSystem.h>
#include <donut/core/log.h>

#ifdef DONUT_WITH_LUA
#include <lua.hpp>
#endif

namespace donut::engine
{
#ifdef DONUT_WITH_LUA
    namespace
    {
        ScriptSystem* Self(lua_State* L)
        {
            return static_cast<ScriptSystem*>(lua_touserdata(L, lua_upvalueindex(1)));
        }

        int l_log(lua_State* L)
        {
            const char* msg = luaL_checkstring(L, 1);
            if (Self(L)->GetHost().log)
                Self(L)->GetHost().log(msg);
            return 0;
        }

        int l_get_position(lua_State* L)
        {
            const char* name = luaL_checkstring(L, 1);
            float x = 0, y = 0, z = 0;
            if (Self(L)->GetHost().getPosition && Self(L)->GetHost().getPosition(name, x, y, z))
            {
                lua_pushnumber(L, x);
                lua_pushnumber(L, y);
                lua_pushnumber(L, z);
                return 3;
            }
            lua_pushnil(L);
            return 1;
        }

        int l_set_position(lua_State* L)
        {
            const char* name = luaL_checkstring(L, 1);
            const float x = (float)luaL_checknumber(L, 2);
            const float y = (float)luaL_checknumber(L, 3);
            const float z = (float)luaL_checknumber(L, 4);
            if (Self(L)->GetHost().setPosition)
                Self(L)->GetHost().setPosition(name, x, y, z);
            return 0;
        }

        int l_spawn(lua_State* L)
        {
            const int type = (int)luaL_checkinteger(L, 1);
            const float x = (float)luaL_checknumber(L, 2);
            const float y = (float)luaL_checknumber(L, 3);
            const float z = (float)luaL_checknumber(L, 4);
            if (Self(L)->GetHost().spawn)
                Self(L)->GetHost().spawn(type, x, y, z);
            return 0;
        }

        int l_time(lua_State* L)
        {
            lua_pushnumber(L, Self(L)->GetTime());
            return 1;
        }
    }

    ScriptSystem::ScriptSystem() = default;

    ScriptSystem::~ScriptSystem()
    {
        Clear();
    }

    bool ScriptSystem::Available() const
    {
        return true;
    }

    void ScriptSystem::SetHost(Host host)
    {
        m_Host = std::move(host);
    }

    void ScriptSystem::SetSearchDir(const std::string& dir)
    {
        m_SearchDir = dir;
    }

    bool ScriptSystem::Load(uint32_t id, const std::string& path)
    {
        Unload(id);
        lua_State* L = luaL_newstate();
        if (!L)
            return false;
        luaL_openlibs(L);

        lua_newtable(L);
        const luaL_Reg funcs[] = {
            { "log", l_log },
            { "get_position", l_get_position },
            { "set_position", l_set_position },
            { "spawn", l_spawn },
            { "time", l_time },
            { nullptr, nullptr }
        };
        for (const luaL_Reg* f = funcs; f->name; ++f)
        {
            lua_pushlightuserdata(L, this);
            lua_pushcclosure(L, f->func, 1);
            lua_setfield(L, -2, f->name);
        }
        lua_setglobal(L, "engine");

        const std::string full = m_SearchDir.empty() ? path : m_SearchDir + "/" + path;
        if (luaL_dofile(L, full.c_str()) != LUA_OK)
        {
            log::warning("Lua load error (%s): %s", path.c_str(), lua_tostring(L, -1));
            lua_close(L);
            return false;
        }
        m_Instances[id] = { L, path };
        return true;
    }

    void ScriptSystem::Unload(uint32_t id)
    {
        auto it = m_Instances.find(id);
        if (it != m_Instances.end())
        {
            if (it->second.L)
                lua_close(it->second.L);
            m_Instances.erase(it);
        }
    }

    void ScriptSystem::Clear()
    {
        for (auto& [id, inst] : m_Instances)
            if (inst.L)
                lua_close(inst.L);
        m_Instances.clear();
        m_Time = 0.f;
    }

    void ScriptSystem::Update(float dt)
    {
        m_Time += dt;
        for (auto& [id, inst] : m_Instances)
        {
            lua_getglobal(inst.L, "update");
            if (lua_isfunction(inst.L, -1))
            {
                lua_pushnumber(inst.L, dt);
                if (lua_pcall(inst.L, 1, 0, 0) != LUA_OK)
                {
                    log::warning("Lua update error (%s): %s", inst.path.c_str(), lua_tostring(inst.L, -1));
                    lua_pop(inst.L, 1);
                }
            }
            else
                lua_pop(inst.L, 1);
        }
    }
#else
    ScriptSystem::ScriptSystem() = default;
    ScriptSystem::~ScriptSystem() = default;
    bool ScriptSystem::Available() const { return false; }
    void ScriptSystem::SetHost(Host) {}
    void ScriptSystem::SetSearchDir(const std::string&) {}
    bool ScriptSystem::Load(uint32_t, const std::string&) { return false; }
    void ScriptSystem::Unload(uint32_t) {}
    void ScriptSystem::Clear() {}
    void ScriptSystem::Update(float) {}
#endif
}
