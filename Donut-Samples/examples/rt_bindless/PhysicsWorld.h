#pragma once

#ifdef DONUT_WITH_JOLT

#include <Jolt/Jolt.h>
#include <Jolt/RegisterTypes.h>
#include <Jolt/Core/Factory.h>
#include <Jolt/Core/TempAllocator.h>
#include <Jolt/Core/JobSystemThreadPool.h>
#include <Jolt/Physics/PhysicsSystem.h>
#include <Jolt/Physics/Collision/Shape/BoxShape.h>
#include <Jolt/Physics/Collision/Shape/SphereShape.h>
#include <Jolt/Physics/Collision/Shape/CylinderShape.h>
#include <Jolt/Physics/Body/BodyCreationSettings.h>
#include <Jolt/Physics/Body/BodyInterface.h>

#include <donut/core/math/math.h>
#include <thread>
#include <cstdint>

JPH_SUPPRESS_WARNINGS

class PhysicsWorld
{
public:
    static constexpr uint32_t InvalidBody = ~0u;

    ~PhysicsWorld() { Shutdown(); }

    void Init()
    {
        if (m_physics)
            return;

        JPH::RegisterDefaultAllocator();
        JPH::Factory::sInstance = new JPH::Factory();
        JPH::RegisterTypes();

        m_tempAllocator = new JPH::TempAllocatorImpl(10 * 1024 * 1024);
        m_jobSystem = new JPH::JobSystemThreadPool(JPH::cMaxPhysicsJobs, JPH::cMaxPhysicsBarriers, std::thread::hardware_concurrency() - 1);

        m_physics = new JPH::PhysicsSystem();
        m_physics->Init(4096, 0, 4096, 2048, m_bpLayerInterface, m_objectVsBroadPhase, m_objectLayerPairFilter);
        m_physics->SetGravity(JPH::Vec3(0.f, -9.81f, 0.f));

        JPH::BodyInterface& bi = m_physics->GetBodyInterface();
        JPH::BoxShapeSettings floorSettings(JPH::Vec3(200.f, 0.5f, 200.f));
        floorSettings.SetEmbedded();
        JPH::ShapeRefC floorShape = floorSettings.Create().Get();
        JPH::BodyCreationSettings floorBody(floorShape, JPH::RVec3(0.f, -0.5f, 0.f), JPH::Quat::sIdentity(), JPH::EMotionType::Static, Layers::NON_MOVING);
        JPH::Body* floor = bi.CreateBody(floorBody);
        if (floor)
            bi.AddBody(floor->GetID(), JPH::EActivation::DontActivate);
    }

    void Shutdown()
    {
        if (!m_physics)
            return;
        delete m_physics;
        m_physics = nullptr;
        delete m_jobSystem;
        m_jobSystem = nullptr;
        delete m_tempAllocator;
        m_tempAllocator = nullptr;
        JPH::UnregisterTypes();
        delete JPH::Factory::sInstance;
        JPH::Factory::sInstance = nullptr;
    }

    bool IsInitialized() const { return m_physics != nullptr; }

    uint32_t AddBox(const dm::float3& pos, const dm::float3& halfExtent, bool dynamic, float friction = 0.5f, float restitution = 0.1f)
    {
        JPH::BoxShapeSettings settings(JPH::Vec3(halfExtent.x, halfExtent.y, halfExtent.z));
        settings.SetEmbedded();
        return AddBody(settings.Create().Get(), pos, dynamic, friction, restitution);
    }

    uint32_t AddSphere(const dm::float3& pos, float radius, bool dynamic, float friction = 0.5f, float restitution = 0.1f)
    {
        return AddBody(new JPH::SphereShape(radius), pos, dynamic, friction, restitution);
    }

    uint32_t AddCylinder(const dm::float3& pos, float radius, float halfHeight, bool dynamic, float friction = 0.5f, float restitution = 0.1f)
    {
        JPH::CylinderShapeSettings settings(halfHeight, radius);
        settings.SetEmbedded();
        return AddBody(settings.Create().Get(), pos, dynamic, friction, restitution);
    }

    void RemoveBody(uint32_t id)
    {
        if (!m_physics || id == InvalidBody)
            return;
        JPH::BodyInterface& bi = m_physics->GetBodyInterface();
        JPH::BodyID bodyId(id);
        bi.RemoveBody(bodyId);
        bi.DestroyBody(bodyId);
    }

    void Step(float dt)
    {
        if (!m_physics)
            return;
        int collisionSteps = std::max(1, int(std::ceil(dt / (1.f / 60.f))));
        m_physics->Update(dt, collisionSteps, m_tempAllocator, m_jobSystem);
    }

    bool GetTransform(uint32_t id, dm::float3& pos, dm::float4& rot) const
    {
        if (!m_physics || id == InvalidBody)
            return false;
        JPH::BodyInterface& bi = m_physics->GetBodyInterface();
        JPH::BodyID bodyId(id);
        if (!bi.IsAdded(bodyId))
            return false;
        JPH::RVec3 p = bi.GetCenterOfMassPosition(bodyId);
        JPH::Quat q = bi.GetRotation(bodyId);
        pos = dm::float3(float(p.GetX()), float(p.GetY()), float(p.GetZ()));
        rot = dm::float4(q.GetX(), q.GetY(), q.GetZ(), q.GetW());
        return true;
    }

    void SetTransform(uint32_t id, const dm::float3& pos, const dm::float4& rot)
    {
        if (!m_physics || id == InvalidBody)
            return;
        JPH::BodyInterface& bi = m_physics->GetBodyInterface();
        JPH::BodyID bodyId(id);
        if (!bi.IsAdded(bodyId))
            return;
        bi.SetPositionAndRotation(bodyId, JPH::RVec3(JPH::Real(pos.x), JPH::Real(pos.y), JPH::Real(pos.z)), JPH::Quat(rot.x, rot.y, rot.z, rot.w), JPH::EActivation::Activate);
        bi.SetLinearVelocity(bodyId, JPH::Vec3::sZero());
        bi.SetAngularVelocity(bodyId, JPH::Vec3::sZero());
    }

private:
    struct Layers
    {
        static constexpr JPH::ObjectLayer NON_MOVING = 0;
        static constexpr JPH::ObjectLayer MOVING = 1;
        static constexpr JPH::ObjectLayer NUM_LAYERS = 2;
    };

    class BPLayerInterface final : public JPH::BroadPhaseLayerInterface
    {
    public:
        BPLayerInterface()
        {
            m_map[Layers::NON_MOVING] = JPH::BroadPhaseLayer(0);
            m_map[Layers::MOVING] = JPH::BroadPhaseLayer(1);
        }
        JPH::uint GetNumBroadPhaseLayers() const override { return 2; }
        JPH::BroadPhaseLayer GetBroadPhaseLayer(JPH::ObjectLayer inLayer) const override { return m_map[inLayer]; }
#if defined(JPH_EXTERNAL_PROFILE) || defined(JPH_PROFILE_ENABLED)
        const char* GetBroadPhaseLayerName(JPH::BroadPhaseLayer inLayer) const override
        {
            switch ((JPH::BroadPhaseLayer::Type)inLayer)
            {
            case 0: return "NON_MOVING";
            case 1: return "MOVING";
            default: return "INVALID";
            }
        }
#endif
    private:
        JPH::BroadPhaseLayer m_map[Layers::NUM_LAYERS];
    };

    class ObjectVsBroadPhase final : public JPH::ObjectVsBroadPhaseLayerFilter
    {
    public:
        bool ShouldCollide(JPH::ObjectLayer inLayer1, JPH::BroadPhaseLayer inLayer2) const override
        {
            if (inLayer1 == Layers::NON_MOVING)
                return inLayer2 == JPH::BroadPhaseLayer(1);
            return true;
        }
    };

    class ObjectLayerPairFilter final : public JPH::ObjectLayerPairFilter
    {
    public:
        bool ShouldCollide(JPH::ObjectLayer inObject1, JPH::ObjectLayer inObject2) const override
        {
            if (inObject1 == Layers::NON_MOVING)
                return inObject2 == Layers::MOVING;
            return true;
        }
    };

    uint32_t AddBody(const JPH::ShapeRefC& shape, const dm::float3& pos, bool dynamic, float friction, float restitution)
    {
        if (!m_physics)
            return InvalidBody;
        JPH::BodyCreationSettings settings(shape, JPH::RVec3(JPH::Real(pos.x), JPH::Real(pos.y), JPH::Real(pos.z)), JPH::Quat::sIdentity(),
            dynamic ? JPH::EMotionType::Dynamic : JPH::EMotionType::Static,
            dynamic ? Layers::MOVING : Layers::NON_MOVING);
        settings.mFriction = friction;
        settings.mRestitution = restitution;
        JPH::BodyInterface& bi = m_physics->GetBodyInterface();
        JPH::BodyID id = bi.CreateAndAddBody(settings, dynamic ? JPH::EActivation::Activate : JPH::EActivation::DontActivate);
        return id.IsInvalid() ? InvalidBody : id.GetIndexAndSequenceNumber();
    }

    BPLayerInterface m_bpLayerInterface;
    ObjectVsBroadPhase m_objectVsBroadPhase;
    ObjectLayerPairFilter m_objectLayerPairFilter;
    JPH::PhysicsSystem* m_physics = nullptr;
    JPH::TempAllocatorImpl* m_tempAllocator = nullptr;
    JPH::JobSystemThreadPool* m_jobSystem = nullptr;
};

#endif