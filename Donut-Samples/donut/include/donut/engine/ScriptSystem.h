#pragma once

#include <cstdint>
#include <functional>
#include <string>
#include <unordered_map>

struct lua_State;

namespace donut::engine
{
    class ScriptSystem
    {
    public:
        struct Host
        {
            std::function<void(const std::string&)> log;
            std::function<bool(const std::string&, float&, float&, float&)> getPosition;
            std::function<void(const std::string&, float, float, float)> setPosition;
            std::function<void(int, float, float, float)> spawn;
        };

        ScriptSystem();
        ~ScriptSystem();

        bool Available() const;
        void SetHost(Host host);
        void SetSearchDir(const std::string& dir);
        bool Load(uint32_t id, const std::string& path);
        void Unload(uint32_t id);
        void Clear();
        void Update(float dt);
        float GetTime() const { return m_Time; }
        Host& GetHost() { return m_Host; }

    private:
        struct Instance
        {
            lua_State* L = nullptr;
            std::string path;
        };

        std::unordered_map<uint32_t, Instance> m_Instances;
        Host m_Host;
        std::string m_SearchDir;
        float m_Time = 0.f;
    };
}
