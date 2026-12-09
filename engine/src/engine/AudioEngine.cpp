/*
* Copyright (c) 2014-2021, NVIDIA CORPORATION. All rights reserved.
*
* Permission is hereby granted, free of charge, to any person obtaining a
* copy of this software and associated documentation files (the "Software"),
* to deal in the Software without restriction, including without limitation
* the rights to use, copy, modify, merge, publish, distribute, sublicense,
* and/or sell copies of the Software, and to permit persons to whom the
* Software is furnished to do so, subject to the following conditions:
*
* The above copyright notice and this permission notice shall be included in
* all copies or substantial portions of the Software.
*
* THE SOFTWARE IS PROVIDED "AS IS", WITHOUT WARRANTY OF ANY KIND, EXPRESS OR
* IMPLIED, INCLUDING BUT NOT LIMITED TO THE WARRANTIES OF MERCHANTABILITY,
* FITNESS FOR A PARTICULAR PURPOSE AND NONINFRINGEMENT.  IN NO EVENT SHALL
* THE AUTHORS OR COPYRIGHT HOLDERS BE LIABLE FOR ANY CLAIM, DAMAGES OR OTHER
* LIABILITY, WHETHER IN AN ACTION OF CONTRACT, TORT OR OTHERWISE, ARISING
* FROM, OUT OF OR IN CONNECTION WITH THE SOFTWARE OR THE USE OR OTHER
* DEALINGS IN THE SOFTWARE.
*/

#include <donut/engine/AudioEngine.h>
#include <donut/engine/AudioCache.h>
#include <donut/core/log.h>

#ifdef DONUT_WITH_AUDIO
#include <fmod.hpp>
#include <fmod_errors.h>
#endif

#include <cassert>
#include <chrono>
#include <list>
#include <mutex>
#include <thread>

using namespace donut;
using namespace donut::math;

template <typename T> class Lockfree
{
public:

    Lockfree(T const & v) : value{ v, {} }, toggle(0) { }

    Lockfree & operator = (T const & rhs) { this->set(rhs); return *this; }

    void set(T const & v) { value[!toggle] = v; toggle = !toggle; }

    T const & get() const { return value[toggle]; }

    T & get() { return value[toggle]; }

private:

    T value[2];
    volatile bool toggle;
};

namespace donut::engine::audio
{

class Engine::Implementation
{
public:

    Implementation(Options const & opts) : m_options(opts) { }

    Options const & getOptions() const { return m_options; }

    virtual std::weak_ptr<Effect> playEffect(EffectDesc const & desc) = 0;
    virtual std::weak_ptr<Effect> playMusic(std::shared_ptr<AudioData const> sample, float crossfade) = 0;

    virtual bool crossfadeActive() const = 0;

    virtual void setMasterVolume(float volume) = 0;
    virtual void setEffectsVolume(float volume) = 0;
    virtual void setMusicVolume(float volume) = 0;

    virtual void setListenerTransform(affine3 const & transform) = 0;
    virtual void setListenerCallback(ListenerCallback const & callback) = 0;

    virtual bool startUpdateThread() = 0;
    virtual void stopUpdateThread() = 0;

    virtual ~Implementation() { }

protected:

    Options m_options;
};

#ifdef DONUT_WITH_AUDIO

static bool fmodOk(FMOD_RESULT result, char const * what)
{
    if (result != FMOD_OK)
    {
        log::warning("AudioEngine : FMOD %s failed (%s)", what, FMOD_ErrorString(result));
        return false;
    }
    return true;
}

static FMOD_VECTOR toFmod(float3 const & v, bool leftHanded)
{
    return FMOD_VECTOR{ v.x, v.y, leftHanded ? v.z : -v.z };
}

static FMOD_SOUND_FORMAT soundFormat(uint16_t bitsPerSample)
{
    switch (bitsPerSample)
    {
    case 8:  return FMOD_SOUND_FORMAT_PCM8;
    case 16: return FMOD_SOUND_FORMAT_PCM16;
    case 24: return FMOD_SOUND_FORMAT_PCM24;
    case 32: return FMOD_SOUND_FORMAT_PCM32;
    default: return FMOD_SOUND_FORMAT_PCM16;
    }
}

struct FmodEffect : public Effect
{
    ~FmodEffect() { release(); }

    std::weak_ptr<AudioData const> getSample() const override { return sample; }

    void setVolume(float volume) override { if (channel) channel->setVolume(volume); }
    void setPitch(float pitch) override { if (channel) channel->setPitch(pitch); }
    void setPan(float pan) override { if (channel && !is3D) channel->setPan(pan); }
    void pause() override { if (channel) channel->setPaused(true); }
    void stop() override { if (channel) channel->stop(); stopped = true; }
    void setEffectCallback(EffectCallback const & cb) override { callback = cb; }

    bool setEmitterTransform(affine3 const &) override { return false; }

    float played() override
    {
        if (!channel || !sample || !sample->valid())
            return -1.f;
        bool playing = false, paused = false;
        channel->isPlaying(&playing);
        channel->getPaused(&paused);
        if (!playing && !paused)
            return -1.f;
        unsigned int ms = 0;
        if (channel->getPosition(&ms, FMOD_TIMEUNIT_MS) != FMOD_OK)
            return -1.f;
        return float(ms) * 0.001f;
    }

    void release()
    {
        if (channel)
        {
            channel->stop();
            channel = nullptr;
        }
        if (sound)
        {
            sound->release();
            sound = nullptr;
        }
    }

    std::shared_ptr<AudioData const> sample;
    FMOD::Channel * channel = nullptr;
    FMOD::Sound * sound = nullptr;
    EffectCallback callback;
    bool stopped = false;
    bool is3D = false;
};

struct FmodEffect3D : public FmodEffect
{
    bool setEmitterTransform(affine3 const & xform) override
    {
        transform = xform;
        return true;
    }

    void update(std::chrono::system_clock::time_point const & now, bool leftHanded)
    {
        using namespace std::chrono;

        float dt = prevTime != system_clock::time_point() ?
            0.001f * float(duration_cast<milliseconds>(now - prevTime).count()) : 0.f;

        affine3 const & xform = transform.get();
        float3 curP = xform.m_translation;
        float3 V = dt * (curP - prevPosition);

        if (channel)
        {
            FMOD_VECTOR pos = toFmod(curP, leftHanded);
            FMOD_VECTOR vel = toFmod(V, leftHanded);
            channel->set3DAttributes(&pos, &vel);
        }

        prevPosition = curP;
        prevTime = now;
    }

    Lockfree<affine3> transform = affine3::identity();
    float3 prevPosition = { 0.f, 0.f, 0.f };
    std::chrono::system_clock::time_point prevTime;
};

class FmodImplementation : public Engine::Implementation
{
public:

    virtual ~FmodImplementation();

    static std::unique_ptr<Engine::Implementation> create(Options const & opts);

    std::weak_ptr<Effect> playEffect(EffectDesc const & desc) override;
    std::weak_ptr<Effect> playMusic(std::shared_ptr<AudioData const> sample, float crossfade) override;

    bool crossfadeActive() const override;

    void setMasterVolume(float volume) override;
    void setEffectsVolume(float volume) override;
    void setMusicVolume(float volume) override;

    bool startUpdateThread() override;
    void stopUpdateThread() override;

    void setListenerTransform(affine3 const & transform) override;
    void setListenerCallback(Engine::ListenerCallback const & callback) override;

private:

    FmodImplementation(Options const & opts) : Engine::Implementation(opts) { }

    static bool canPlaySample(std::shared_ptr<AudioData const> sample);

    FMOD::Sound * makeSound(std::shared_ptr<AudioData const> sample, uint32_t loop, bool use3D);

    std::weak_ptr<Effect> playSample(FMOD::ChannelGroup * group, EffectDesc const & desc, bool allow3D);

    void update();
    void updateListener(std::chrono::system_clock::time_point const & now);

private:

    std::thread m_updateThread;
    bool m_updateRunning = false;

    FMOD::System * m_system = nullptr;
    FMOD::ChannelGroup * m_master = nullptr;
    FMOD::ChannelGroup * m_effects = nullptr;
    FMOD::ChannelGroup * m_music = nullptr;

    std::mutex m_mutex;
    std::list<std::shared_ptr<Effect>> m_activeVoices;

    std::weak_ptr<Effect> m_currentSong, m_nextSong;
    std::chrono::system_clock::time_point m_crossfadeStart, m_crossfadeEnd;

    Lockfree<affine3> m_listenerTransform = affine3::identity();
    float3 m_listenerPrevPosition = { 0.f, 0.f, 0.f };
    std::chrono::system_clock::time_point m_listenerPrevTime;
    Engine::ListenerCallback m_listenerCB;
};

FmodImplementation::~FmodImplementation()
{
    stopUpdateThread();

    {
        std::lock_guard<std::mutex> guard(m_mutex);
        for (auto & it : m_activeVoices)
            if (auto effect = std::dynamic_pointer_cast<FmodEffect>(it))
                effect->release();
        m_activeVoices.clear();
    }

    if (m_effects)
        m_effects->release();
    if (m_music)
        m_music->release();
    if (m_system)
    {
        m_system->close();
        m_system->release();
    }
}

bool FmodImplementation::canPlaySample(std::shared_ptr<AudioData const> sample)
{
    if (!sample)
    {
        log::warning("AudioEngine : no sample passed");
        return false;
    }
    if (sample->format != AudioData::Format::WAVE_PCM_INTEGER)
    {
        log::warning("AudioEngine : audio format not supported");
        return false;
    }
    return true;
}

FMOD::Sound * FmodImplementation::makeSound(std::shared_ptr<AudioData const> sample, uint32_t loop, bool use3D)
{
    FMOD_CREATESOUNDEXINFO exinfo = {};
    exinfo.cbsize = sizeof(FMOD_CREATESOUNDEXINFO);
    exinfo.length = sample->samplesSize;
    exinfo.numchannels = int(sample->nchannels);
    exinfo.defaultfrequency = int(sample->sampleRate);
    exinfo.format = soundFormat(sample->bitsPerSample);

    int loopCount = loop >= Engine::infinite_loop ? -1 : (loop <= 1 ? 0 : int(loop));

    FMOD_MODE mode = FMOD_OPENMEMORY | FMOD_OPENRAW;
    mode |= loopCount == 0 ? FMOD_LOOP_OFF : FMOD_LOOP_NORMAL;
    mode |= use3D ? FMOD_3D : FMOD_2D;

    FMOD::Sound * sound = nullptr;
    if (!fmodOk(m_system->createSound(reinterpret_cast<char const *>(sample->samples), mode, &exinfo, &sound), "createSound"))
        return nullptr;

    sound->setLoopCount(loopCount);
    return sound;
}

std::weak_ptr<Effect> FmodImplementation::playSample(FMOD::ChannelGroup * group, EffectDesc const & desc, bool allow3D)
{
    std::weak_ptr<Effect> result;

    if (!canPlaySample(desc.sample))
        return result;

    std::lock_guard<std::mutex> guard(m_mutex);

    if (m_activeVoices.size() >= m_options.maxVoices)
    {
        log::warning("AudioEngine : cannot allocate voice ; max pool size reached");
        return result;
    }

    bool use3D = allow3D && m_options.use3D && desc.transform;

    FMOD::Sound * sound = makeSound(desc.sample, desc.loop, use3D);
    if (!sound)
        return result;

    FMOD::Channel * channel = nullptr;
    if (!fmodOk(m_system->playSound(sound, group, true, &channel), "playSound"))
    {
        sound->release();
        return result;
    }

    std::shared_ptr<FmodEffect> effect;
    if (use3D)
    {
        auto effect3D = std::make_shared<FmodEffect3D>();
        effect3D->transform = *desc.transform;
        effect3D->prevPosition = desc.transform->m_translation;
        effect3D->prevTime = std::chrono::system_clock::now();
        effect3D->is3D = true;
        effect = effect3D;
    }
    else
    {
        effect = std::make_shared<FmodEffect>();
    }

    effect->sample = desc.sample;
    effect->channel = channel;
    effect->sound = sound;
    effect->callback = desc.updateCB;

    if (desc.volume != 1.f)
        channel->setVolume(desc.volume);
    if (desc.pitch != 1.f)
        channel->setPitch(desc.pitch);
    if (!use3D && desc.pan != 0.f)
        channel->setPan(desc.pan);

    if (use3D)
    {
        FMOD_VECTOR pos = toFmod(desc.transform->m_translation, m_options.leftHanded);
        FMOD_VECTOR vel = { 0.f, 0.f, 0.f };
        channel->set3DAttributes(&pos, &vel);
    }

    channel->setPaused(false);

    m_activeVoices.emplace_back(effect);
    result = effect;
    return result;
}

std::weak_ptr<Effect> FmodImplementation::playEffect(EffectDesc const & desc)
{
    return playSample(m_effects, desc, true);
}

std::weak_ptr<Effect> FmodImplementation::playMusic(std::shared_ptr<AudioData const> sample, float crossfade)
{
    std::weak_ptr<Effect> result;

    if (!canPlaySample(sample))
        return result;

    EffectDesc desc;
    desc.sample = sample;
    desc.loop = Engine::infinite_loop;
    desc.transform = nullptr;

    if (auto cursong = m_currentSong.lock())
    {
        using namespace std::chrono;
        m_crossfadeStart = system_clock::now();
        m_crossfadeEnd = m_crossfadeStart + milliseconds(uint32_t(crossfade * 1000.f));

        if (auto nextsong = m_nextSong.lock())
        {
            cursong->stop();
            m_currentSong = m_nextSong;
        }
        result = m_nextSong = playSample(m_music, desc, false);
    }
    else
    {
        result = m_currentSong = playSample(m_music, desc, false);
    }
    return result;
}

bool FmodImplementation::crossfadeActive() const
{
    return m_currentSong.expired() == false && m_nextSong.expired() == false;
}

void FmodImplementation::setMasterVolume(float volume)
{
    if (m_master)
        m_master->setVolume(volume);
}

void FmodImplementation::setEffectsVolume(float volume)
{
    if (m_effects)
        m_effects->setVolume(volume);
}

void FmodImplementation::setMusicVolume(float volume)
{
    if (m_music)
        m_music->setVolume(volume);
}

void FmodImplementation::setListenerTransform(affine3 const & transform)
{
    m_listenerTransform = transform;
}

void FmodImplementation::setListenerCallback(Engine::ListenerCallback const & callback)
{
    m_listenerCB = callback;
}

void FmodImplementation::updateListener(std::chrono::system_clock::time_point const & now)
{
    using namespace std::chrono;

    float dt = m_listenerPrevTime != system_clock::time_point() ?
        0.001f * float(duration_cast<milliseconds>(now - m_listenerPrevTime).count()) : 0.f;

    affine3 inv = inverse(m_listenerTransform.get());
    float3 curP = inv.m_translation;
    float3 V = dt * (curP - m_listenerPrevPosition);
    float3 front = inv.transformVector({ 0.f, 0.f, -1.f });
    float3 up = inv.transformVector({ 0.f, 1.f, 0.f });

    FMOD_VECTOR pos = toFmod(curP, m_options.leftHanded);
    FMOD_VECTOR vel = toFmod(V, m_options.leftHanded);
    FMOD_VECTOR fwd = toFmod(front, m_options.leftHanded);
    FMOD_VECTOR top = toFmod(up, m_options.leftHanded);
    m_system->set3DListenerAttributes(0, &pos, &vel, &fwd, &top);

    m_listenerPrevPosition = curP;
    m_listenerPrevTime = now;
}

void FmodImplementation::update()
{
    using namespace std::chrono;

    while (m_updateRunning)
    {
        m_system->update();

        system_clock::time_point now = system_clock::now();

        if (m_options.use3D)
        {
            if (m_listenerCB)
                m_listenerCB();
            updateListener(now);
        }

        m_mutex.lock();

        for (auto it = m_activeVoices.begin(); it != m_activeVoices.end(); )
        {
            auto effect = std::dynamic_pointer_cast<FmodEffect>(*it);
            if (!effect)
            {
                ++it;
                continue;
            }

            bool finished = effect->stopped;
            if (!finished && effect->channel)
            {
                bool playing = false, paused = false;
                effect->channel->isPlaying(&playing);
                effect->channel->getPaused(&paused);
                finished = !playing && !paused;
            }

            if (finished)
            {
                effect->release();
                it = m_activeVoices.erase(it);
            }
            else
            {
                if (effect->callback)
                    effect->callback(*effect);
                if (m_options.use3D)
                    if (auto effect3D = std::dynamic_pointer_cast<FmodEffect3D>(effect))
                        effect3D->update(now, m_options.leftHanded);
                ++it;
            }
        }

        if (auto nextsong = m_nextSong.lock())
        {
            duration<float, std::milli> elapsed = now - m_crossfadeStart,
                                        total = m_crossfadeEnd - m_crossfadeStart;
            float fade = elapsed / total;

            nextsong->setVolume(fade);

            if (auto cursong = m_currentSong.lock())
            {
                if (fade >= 1.f)
                {
                    cursong->stop();
                    m_currentSong = m_nextSong;
                    m_nextSong.reset();
                }
                else
                {
                    cursong->setVolume(1.f - fade);
                }
            }
        }

        m_mutex.unlock();

        auto wakeup = now + milliseconds(1000 / std::max(uint32_t(1), m_options.updateRate));
        std::this_thread::sleep_until(wakeup);
    }
}

bool FmodImplementation::startUpdateThread()
{
    if (m_updateThread.joinable())
    {
        log::error("AudioEngine : update thread already running");
        return false;
    }
    m_updateRunning = true;
    m_updateThread = std::thread(&FmodImplementation::update, this);
    return true;
}

void FmodImplementation::stopUpdateThread()
{
    m_updateRunning = false;
    if (m_updateThread.joinable())
        m_updateThread.join();
}

std::unique_ptr<Engine::Implementation> FmodImplementation::create(Options const & opts)
{
    std::unique_ptr<FmodImplementation> result(new FmodImplementation(opts));

    if (!fmodOk(FMOD::System_Create(&result->m_system), "System_Create"))
        return nullptr;

    if (!fmodOk(result->m_system->init(int(opts.maxVoices), FMOD_INIT_NORMAL, nullptr), "init"))
        return nullptr;

    result->m_system->setSoftwareFormat(int(opts.masteringRate), FMOD_SPEAKERMODE_STEREO, 0);

    if (!fmodOk(result->m_system->getMasterChannelGroup(&result->m_master), "getMasterChannelGroup"))
        return nullptr;
    if (!fmodOk(result->m_system->createChannelGroup("effects", &result->m_effects), "createChannelGroup effects"))
        return nullptr;
    if (!fmodOk(result->m_system->createChannelGroup("music", &result->m_music), "createChannelGroup music"))
        return nullptr;

    result->m_master->addGroup(result->m_effects);
    result->m_master->addGroup(result->m_music);

    result->m_master->setVolume(opts.masterVolume);
    result->m_effects->setVolume(opts.effectsVolume);
    result->m_music->setVolume(opts.musicVolume);

    if (opts.use3D)
    {
        result->m_system->set3DSettings(1.f, 1.f, 1.f);
        result->m_system->set3DNumListeners(1);
        result->setListenerTransform(affine3::identity());
    }

    log::info("AudioEngine : FMOD initialized (%d voices, %d Hz)", opts.maxVoices, opts.masteringRate);

    result->startUpdateThread();

    return result;
}

#endif

Engine::Engine(Options opts)
{
#ifdef DONUT_WITH_AUDIO
    m_implementation = FmodImplementation::create(opts);
#else
    log::warning("AudioEngine : audio support not enabled (DONUT_WITH_AUDIO=OFF)");
#endif
}

Engine::~Engine()
{ }

std::weak_ptr<Effect> Engine::playEffect(EffectDesc const & desc)
{
    std::weak_ptr<Effect> effect;
    if (m_implementation)
        effect = m_implementation->playEffect(desc);
    return effect;
}

std::weak_ptr<Effect> Engine::playMusic(std::shared_ptr<AudioData const> song, float crossfade)
{
    std::weak_ptr<Effect> effect;
    if (m_implementation)
        effect = m_implementation->playMusic(song, crossfade);
    return effect;
}

bool Engine::crossfadeActive() const
{
    if (m_implementation)
        return m_implementation->crossfadeActive();
    return false;
}

void Engine::setMasterVolume(float volume)
{
    if (m_implementation)
        m_implementation->setMasterVolume(volume);
}

void Engine::setEffectsVolume(float volume)
{
    if (m_implementation)
        m_implementation->setEffectsVolume(volume);
}

void Engine::setMusicVolume(float volume)
{
    if (m_implementation)
        m_implementation->setMusicVolume(volume);
}

bool Engine::startUpdateThread()
{
    if (m_implementation)
        return m_implementation->startUpdateThread();
    return false;
}

void Engine::stopUpdateThread()
{
    if (m_implementation)
        m_implementation->stopUpdateThread();
}

void Engine::setListenerTransform(affine3 const & transform)
{
    if (m_implementation)
        m_implementation->setListenerTransform(transform);
}

void Engine::setListenerCallback(ListenerCallback const & callback)
{
    if (m_implementation)
        m_implementation->setListenerCallback(callback);
}

} // namespace donut::engine::audio
