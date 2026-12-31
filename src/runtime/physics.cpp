#include "jsd/physics.hpp"
#include <Jolt/Jolt.h>
#include <Jolt/Core/Factory.h>
#include <Jolt/Core/JobSystemThreadPool.h>
#include <Jolt/Core/TempAllocator.h>
#include <Jolt/Physics/Body/BodyCreationSettings.h>
#include <Jolt/Physics/Body/BodyFilter.h>
#include <Jolt/Physics/Collision/CollisionCollectorImpl.h>
#include <Jolt/Physics/Collision/CastResult.h>
#include <Jolt/Physics/Collision/EstimateCollisionResponse.h>
#include <Jolt/Physics/Collision/ContactListener.h>
#include <Jolt/Physics/Collision/RayCast.h>
#include <Jolt/Physics/Collision/ShapeCast.h>
#include <Jolt/Physics/Collision/Shape/BoxShape.h>
#include <Jolt/Physics/Collision/Shape/CapsuleShape.h>
#include <Jolt/Physics/Collision/Shape/CylinderShape.h>
#include <Jolt/Physics/Collision/Shape/MeshShape.h>
#include <Jolt/Physics/Collision/Shape/SphereShape.h>
#include <Jolt/Physics/Collision/Shape/StaticCompoundShape.h>
#include <Jolt/Physics/PhysicsSystem.h>
#include <Jolt/RegisterTypes.h>
#include <frontier/jobs.hpp>
#include <map>
#include <mutex>
#include <stdexcept>
namespace jsd {
namespace {
bool finite(V3 p){return std::isfinite(p.x)&&std::isfinite(p.y)&&std::isfinite(p.z);}
void vectorCheck(V3 v){if(!finite(v))throw std::invalid_argument("Nonfinite SI physics vector");}
void positive(double v){if(!std::isfinite(v)||v<=0)throw std::invalid_argument("Physics dimensions/masses must be finite and positive");}
Quat rotationCheck(Quat q){
    double n=double(q.x)*q.x+double(q.y)*q.y+double(q.z)*q.z+double(q.w)*q.w;
    if(!std::isfinite(n)||n<1e-12)throw std::invalid_argument("Invalid physics quaternion");
    return rf::normalize(q);
}
JPH::Vec3 vec(V3 p){return {p.x,p.y,p.z};} V3 vec(JPH::Vec3 p){return {p.GetX(),p.GetY(),p.GetZ()};}
JPH::Quat quat(Quat q){return {q.x,q.y,q.z,q.w};}
JPH::RefConst<JPH::Shape> boxShape(V3 extent) {
    vectorCheck(extent);
    positive(extent.x); positive(extent.y); positive(extent.z);
    const float radius=std::min(.02f,std::min({extent.x,extent.y,extent.z})*.1f);
    return new JPH::BoxShape(vec(extent),radius);
}
JPH::EMotionType mode(MotionType m){return m==MotionType::Static?JPH::EMotionType::Static:m==MotionType::Kinematic?JPH::EMotionType::Kinematic:JPH::EMotionType::Dynamic;}
struct Runtime {
    Runtime(){JPH::RegisterDefaultAllocator();JPH::Factory::sInstance=new JPH::Factory;JPH::RegisterTypes();}
    ~Runtime(){JPH::UnregisterTypes();delete JPH::Factory::sInstance;JPH::Factory::sInstance=nullptr;}
};
void initialize(){static Runtime runtime;}
struct Broadphase:JPH::BroadPhaseLayerInterface{
    JPH::uint GetNumBroadPhaseLayers()const override{return 2;}
    JPH::BroadPhaseLayer GetBroadPhaseLayer(JPH::ObjectLayer l)const override{return JPH::BroadPhaseLayer(static_cast<JPH::BroadPhaseLayer::Type>(l));}
#if defined(JPH_EXTERNAL_PROFILE)||defined(JPH_PROFILE_ENABLED)
    const char *GetBroadPhaseLayerName(JPH::BroadPhaseLayer l)const override{return l.GetValue()==0?"Static":"Moving";}
#endif
};
struct PairFilter:JPH::ObjectLayerPairFilter{bool ShouldCollide(JPH::ObjectLayer a,JPH::ObjectLayer b)const override{return a!=0||b!=0;}};
struct ObjectFilter:JPH::ObjectVsBroadPhaseLayerFilter{bool ShouldCollide(JPH::ObjectLayer a,JPH::BroadPhaseLayer b)const override{return a!=0||b.GetValue()!=0;}};
struct Filter:JPH::BodyFilter{
    Body self,other;bool sensors;
    Filter(Body a,QueryFilter f):self(a),other(f.ignore),sensors(f.includeSensors){}
    bool ShouldCollide(const JPH::BodyID &id)const override{return id.GetIndexAndSequenceNumber()!=self.value&&id.GetIndexAndSequenceNumber()!=other.value;}
    bool ShouldCollideLocked(const JPH::Body &b)const override{return sensors||!b.IsSensor();}
};
struct QueryLayers final : JPH::BroadPhaseLayerFilter {
    explicit QueryLayers(bool staticGeometryOnly):staticOnly(staticGeometryOnly) {}
    bool ShouldCollide(JPH::BroadPhaseLayer layer) const override {
        return !staticOnly || layer.GetValue()==0;
    }
    bool staticOnly;
};
struct SweepCollector:JPH::ClosestHitCollisionCollector<JPH::CastShapeCollector>{
    JPH::Vec3 displacement;
    explicit SweepCollector(JPH::Vec3 d):displacement(d){}
    void AddHit(const JPH::ShapeCastResult &hit)override{
        // A touching floor must not block motion parallel to or away from it.
        if(hit.mFraction<=0&&hit.mPenetrationDepth<.002f&&hit.mPenetrationAxis.Dot(displacement)<=1e-7f)return;
        JPH::ClosestHitCollisionCollector<JPH::CastShapeCollector>::AddHit(hit);
    }
};
}
struct PhysicsWorld::Impl:JPH::ContactListener{
    struct Record{
        BodySettings settings;MotionType motion;JPH::RefConst<JPH::Shape> shape;
        MassProperties mass;BodyState previous;
        V3 force{},torque{},persistentForce{};
        bool moving=false;V3 target{};Quat targetRotation{};float remaining=0;
    };
    Broadphase broad;PairFilter pairs;ObjectFilter objects;WorldSettings config;
    JPH::PhysicsSystem system;JPH::TempAllocatorImplWithMallocFallback temporary;
    JPH::JobSystemThreadPool jobs;std::map<uint32_t,Record> bodies;
    // Keep the original body-ID order for integration without walking every
    // static city collider. Map nodes stay put until their own body is removed.
    // Sleeping dynamic bodies still need forces, so use motion type, not awake state.
    std::map<uint32_t,Record*> simulated;
    std::mutex mutex;std::vector<Contact> events;double accumulator=0;
    std::vector<ContactMotion> motions;
    static constexpr std::size_t maxContactMotions=128;
    PhysicsStatistics stats;
    explicit Impl(const WorldSettings &c):config(c),temporary(16*1024*1024),
        jobs(JPH::cMaxPhysicsJobs,JPH::cMaxPhysicsBarriers,c.workers?std::min(c.workers,256u):std::clamp(rf::availableHardwareThreads()-1,1u,8u)){
        system.Init(c.maxBodies,0,c.maxBodies*4,c.maxBodies*2,broad,objects,pairs);
        system.SetGravity(vec(c.gravityMps2));system.SetContactListener(this);
        if(c.collectContactMotion) motions.reserve(maxContactMotions);
    }
    ContactMotion sampleContact(const JPH::Body& a,const JPH::Body& b,const JPH::ContactManifold& manifold,
        const JPH::ContactSettings& settings,Contact* impact=nullptr) const {
        if (!config.collectContactMotion || settings.mIsSensor)
            return {};
        // Use a real pair of surface points for sliding. The impulse centroid
        // can lie in the gap between two disjoint contact patches.
        const auto gap=[&](JPH::uint i) {
            return (manifold.mRelativeContactPointsOn2[i]-manifold.mRelativeContactPointsOn1[i])
                .Dot(manifold.mWorldSpaceNormal);
        };
        JPH::uint deepest=0;
        float separation=gap(0);
        for (JPH::uint i=1;i<manifold.mRelativeContactPointsOn1.size();++i) {
            const float distance=gap(i);
            if (distance<separation) {
                deepest=i;
                separation=distance;
            }
        }
        // A vertical wall often touches both ends of a box edge equally.
        // Prefer the lower witness on that edge. The upper one may sit
        // above a sloping bonnet, and Jolt can swap their order each tick.
        // Never interpolate across a gap between disjoint patches.
        if (separation<=0.f && std::abs(manifold.mWorldSpaceNormal.GetY())<.35f) {
            const auto upper=manifold.mRelativeContactPointsOn1[deepest];
            const float allowed=std::min(0.f,separation+.002f);
            for (JPH::uint i=0;i<manifold.mRelativeContactPointsOn1.size();++i) {
                const auto p=manifold.mRelativeContactPointsOn1[i];
                if (p.GetY()>=manifold.mRelativeContactPointsOn1[deepest].GetY() || gap(i)>allowed) continue;
                const auto d=p-upper;
                if (d.GetX()*d.GetX()+d.GetZ()*d.GetZ()<.0016f) deepest=i;
            }
        }
        separation=std::max(gap(deepest),-manifold.mPenetrationDepth);
        const auto localPoint=[](const JPH::Body& body,JPH::RVec3Arg point) {
            const JPH::Vec3 offset(point-body.GetPosition());
            return vec(body.GetRotation().Conjugated()*offset);
        };
        const auto onA=manifold.GetWorldSpaceContactPointOn1(deepest);
        const auto onB=manifold.GetWorldSpaceContactPointOn2(deepest);
        const auto relative=a.GetPointVelocity(onA)-b.GetPointVelocity(onB);
        const auto normal=manifold.mWorldSpaceNormal;
        const float closing=relative.Dot(normal);
        const auto tangent=relative-closing*normal;
        const auto position=onA+(onB-onA)*.5f;
        float impulse=0.f;
        // A glancing scrape may become a hard impact without a new contact
        // callback. Only estimate a second impulse for real, rapid closing.
        // Steady rubbing and speculative pairs stay on the cheap path.
        if (impact && !impact->began && (separation>0.f || closing<2.45f)) impact=nullptr;
        // A spinning car may be compressing the other end of the contact
        // patch while the deepest point is already separating.
        bool compressing=closing>.32f;
        if (impact && !compressing) {
            for (JPH::uint i=0;i<manifold.mRelativeContactPointsOn1.size();++i) {
                if (i==deepest) continue;
                const auto velocity=a.GetPointVelocity(manifold.GetWorldSpaceContactPointOn1(i))-
                    b.GetPointVelocity(manifold.GetWorldSpaceContactPointOn2(i));
                if (velocity.Dot(normal)>.32f) {
                    compressing=true;
                    break;
                }
            }
        }
        if (impact && compressing) {
            JPH::CollisionEstimationResult hit;
            JPH::EstimateCollisionResponse(a,b,manifold,hit,settings,1.f,2);
            auto weightedA=JPH::Vec3::sZero(),weightedB=JPH::Vec3::sZero();
            for (JPH::uint i=0;i<hit.mContactImpulse.size();++i) {
                const float weight=hit.mContactImpulse[i];
                weightedA+=weight*manifold.mRelativeContactPointsOn1[i];
                weightedB+=weight*manifold.mRelativeContactPointsOn2[i];
                impulse+=weight;
            }
            if (impulse>.001f) {
                // Crush is driven by the resultant impulse, including the
                // rotational velocity at its centre of pressure.
                const auto first=manifold.mBaseOffset+weightedA/impulse;
                const auto second=manifold.mBaseOffset+weightedB/impulse;
                const auto velocity=a.GetPointVelocity(first)-b.GetPointVelocity(second);
                const auto centroid=first+(second-first)*.5f;
                const float speed=velocity.Dot(normal);
                if (speed>.32f) {
                    impact->closingSpeedMps=speed;
                    impact->estimatedNormalImpulseNs=impulse;
                    impact->tangent=vec(velocity-speed*normal);
                    impact->localPointA=localPoint(a,first);
                    impact->localPointB=localPoint(b,second);
                    impact->position={float(centroid.GetX()),float(centroid.GetY()),float(centroid.GetZ())};
                }
            }
        }
        const float slide=separation<=0.f?tangent.Length():0.f;
        return {{a.GetID().GetIndexAndSequenceNumber()},{b.GetID().GetIndexAndSequenceNumber()},
            {float(position.GetX()),float(position.GetY()),float(position.GetZ())},
            impulse,slide,vec(normal),vec(tangent),localPoint(a,onA),localPoint(b,onB),separation};
    }
    void appendContactMotion(const ContactMotion& motion) {
        if ((motion.normalImpulseNs>=30.f || motion.slidingSpeedMps>=.35f) && motions.size()<maxContactMotions)
            motions.push_back(motion);
    }
    void OnContactAdded(const JPH::Body &a,const JPH::Body &b,const JPH::ContactManifold &m,JPH::ContactSettings &settings)override{
        const auto p=m.GetWorldSpaceContactPointOn1(0);
        Contact event{{a.GetID().GetIndexAndSequenceNumber()},{b.GetID().GetIndexAndSequenceNumber()},true,
            {float(p.GetX()),float(p.GetY()),float(p.GetZ())},vec(m.mWorldSpaceNormal),settings.mIsSensor};
        const auto motion=sampleContact(a,b,m,settings,&event);
        std::lock_guard lock(mutex);
        events.push_back(event);
        appendContactMotion(motion);
    }
    void OnContactPersisted(const JPH::Body& a,const JPH::Body& b,const JPH::ContactManifold& m,JPH::ContactSettings& settings) override {
        if (!config.collectContactMotion) return;
        Contact renewed{};
        renewed.began=false;
        auto motion=sampleContact(a,b,m,settings,&renewed);
        if (renewed.closingSpeedMps>=2.45f)
            motion.renewedClosingSpeedMps=renewed.closingSpeedMps;
        if (motion.slidingSpeedMps<.35f && motion.renewedClosingSpeedMps==0.f) return;
        std::lock_guard lock(mutex);
        appendContactMotion(motion);
    }
    void OnContactRemoved(const JPH::SubShapeIDPair &p)override{
        std::lock_guard lock(mutex);events.push_back({{p.GetBody1ID().GetIndexAndSequenceNumber()},{p.GetBody2ID().GetIndexAndSequenceNumber()},false,{},{},false});
    }
    Record &record(Body b){auto i=bodies.find(b.value);if(i==bodies.end())throw std::invalid_argument("Stale physics body");return i->second;}
    const Record &record(Body b)const{auto i=bodies.find(b.value);if(i==bodies.end())throw std::invalid_argument("Stale physics body");return i->second;}
    JPH::BodyID id(Body b)const{record(b);return JPH::BodyID(b.value);}
    Record &dynamic(Body b){auto &r=record(b);if(r.motion!=MotionType::Dynamic)throw std::invalid_argument("Force/velocity operation requires a dynamic body");return r;}
    BodyState state(JPH::BodyID id,MotionType motion)const{
        const auto &api=system.GetBodyInterface();auto p=api.GetPosition(id);auto q=api.GetRotation(id);
        return {{float(p.GetX()),float(p.GetY()),float(p.GetZ())},vec(api.GetLinearVelocity(id)),
                {q.GetX(),q.GetY(),q.GetZ(),q.GetW()},api.IsActive(id),vec(api.GetAngularVelocity(id)),motion};
    }
    BodyState state(Body b)const{
        const auto &r=record(b);
        return state(JPH::BodyID(b.value),r.motion);
    }
    Body create(const BodySettings &s,JPH::RefConst<JPH::Shape> shape){
        vectorCheck(s.position);Quat q=rotationCheck(s.rotation);
        if(s.massMode!=MassMode::Density&&s.massMode!=MassMode::ExplicitKilograms)throw std::invalid_argument("Invalid mass mode");
        positive(s.massMode==MassMode::Density?s.densityKgPerM3:s.mass);
        for(float v:{s.friction,s.linearDampingPerSecond,s.angularDampingPerSecond,s.dragCoefficient,s.dragAreaM2})
            if(!std::isfinite(v)||v<0)throw std::invalid_argument("Negative/nonfinite physical material coefficient");
        if(!std::isfinite(s.restitution)||s.restitution<0||s.restitution>1||!std::isfinite(s.gravityScale))throw std::invalid_argument("Invalid restitution or gravity scale");
        positive(s.maxLinearSpeedMps);positive(s.maxAngularSpeedRadPerSecond);
        MotionType motion=s.motion==MotionType::Legacy?(s.dynamic?MotionType::Dynamic:MotionType::Static):s.motion;
        if(motion<MotionType::Static||motion>MotionType::Dynamic)throw std::invalid_argument("Invalid body motion type");
        const bool staticOnly=shape->MustBeStatic();
        if(staticOnly&&motion!=MotionType::Static)throw std::invalid_argument("Shape requires a static body");
        double volume=shape->GetVolume(),mass=s.massMode==MassMode::Density?volume*s.densityKgPerM3:s.mass;
        positive(mass);if(!std::isfinite(float(mass)))throw std::invalid_argument("Mass exceeds solver range");
        JPH::BodyCreationSettings c(shape,JPH::RVec3(s.position.x,s.position.y,s.position.z),quat(q),mode(motion),motion==MotionType::Static?0:1);
        c.mFriction=s.friction;c.mRestitution=s.restitution;c.mIsSensor=s.sensor;c.mUserData=s.userData;
        c.mMotionQuality=s.continuous?JPH::EMotionQuality::LinearCast:JPH::EMotionQuality::Discrete;
        c.mAllowDynamicOrKinematic=!staticOnly;
        V3 inertia{};
        if (!staticOnly) {
            auto props=shape->GetMassProperties();props.ScaleToMass(float(mass));
            inertia={props.mInertia(0,0),props.mInertia(1,1),props.mInertia(2,2)};
            vectorCheck(inertia);
            c.mOverrideMassProperties=JPH::EOverrideMassProperties::MassAndInertiaProvided;
            c.mMassPropertiesOverride=props;
        }
        c.mLinearDamping=c.mAngularDamping=0; // exponential damping below, in inverse seconds
        c.mGravityFactor=s.gravityScale;c.mMaxLinearVelocity=s.maxLinearSpeedMps;c.mMaxAngularVelocity=s.maxAngularSpeedRadPerSecond;
        auto id=system.GetBodyInterface().CreateAndAddBody(c,motion==MotionType::Static?JPH::EActivation::DontActivate:JPH::EActivation::Activate);
        if(id.IsInvalid())throw std::runtime_error("Physics body capacity exhausted");
        Body b{id.GetIndexAndSequenceNumber()};
        Record r;r.settings=s;r.motion=motion;r.shape=shape;r.mass={mass,volume,inertia,motion==MotionType::Dynamic?1/mass:0};
        r.previous=state(id,motion);
        auto &stored=bodies.emplace(b.value,std::move(r)).first->second;
        if(motion!=MotionType::Static)simulated.emplace(b.value,&stored);
        stats.bodies=static_cast<unsigned>(bodies.size());return b;
    }
    std::optional<RayHit> castShape(const JPH::RShapeCast &cast,Body self,QueryFilter filter,float inflation=0)const{
        JPH::ShapeCastSettings settings;settings.mReturnDeepestPoint=true;settings.mExtraConvexRadius=inflation;
        SweepCollector collector(cast.mDirection);Filter bodyFilter(self,filter);
        system.GetNarrowPhaseQuery().CastShape(cast,settings,JPH::RVec3::sZero(),collector,QueryLayers(filter.staticOnly),{},bodyFilter);
        if(!collector.HadHit())return {};
        auto &h=collector.mHit;
        return RayHit{{h.mBodyID2.GetIndexAndSequenceNumber()},std::clamp(h.mFraction,0.f,1.f),
                      vec(h.mContactPointOn2),vec(-h.mPenetrationAxis.NormalizedOr(JPH::Vec3::sAxisY()))};
    }
    std::optional<RayHit> cast(Body b,V3 delta,QueryFilter filter,float inflation=0)const{
        const auto &api=system.GetBodyInterface();
        return castShape(JPH::RShapeCast(record(b).shape,JPH::Vec3::sReplicate(1),
            api.GetCenterOfMassTransform(id(b)),vec(delta)),b,filter,inflation);
    }
    void tick(float h,unsigned collisionSteps){
        auto &api=system.GetBodyInterface();
        for(const auto &[key,entry]:simulated){
            auto &r=*entry;
            JPH::BodyID id(key);r.previous=state(id,r.motion);
            if(r.motion==MotionType::Kinematic){
                if(r.moving)api.MoveKinematic(id,JPH::RVec3(r.target.x,r.target.y,r.target.z),quat(r.targetRotation),std::max(h,r.remaining));
                continue;
            }
            if(r.motion!=MotionType::Dynamic)continue;
            auto velocity=api.GetLinearVelocity(id),angular=api.GetAngularVelocity(id);
            velocity*=float(std::exp(-double(r.settings.linearDampingPerSecond)*h));
            angular*=float(std::exp(-double(r.settings.angularDampingPerSecond)*h));
            // Exact isolated quadratic-drag decay, split from external forces. Unlike
            // explicit force integration this cannot reverse velocity at large Cd*A/m.
            V3 relative=vec(velocity)-config.windMps;
            double drag=.5*config.airDensityKgM3*r.settings.dragCoefficient*r.settings.dragAreaM2;
            if(drag>0) velocity=vec(config.windMps+relative*float(1/(1+drag*rf::length(relative)*h/r.mass.massKg)));
            api.SetLinearAndAngularVelocity(id,velocity,angular);
            V3 force=r.force+r.persistentForce;
            if(rf::dot(force,force)>0||rf::dot(r.torque,r.torque)>0)api.AddForceAndTorque(id,vec(force),vec(r.torque));
        }
        auto error=system.Update(h,collisionSteps,&temporary,&jobs);
        if(error!=JPH::EPhysicsUpdateError::None)throw std::runtime_error("Physics solver budget exhausted");
        for(const auto &[key,entry]:simulated)if(entry->moving){
            auto &r=*entry;
            r.remaining=std::max(0.f,r.remaining-h);
            if(r.remaining<=1e-7f){r.moving=false;api.SetLinearAndAngularVelocity(JPH::BodyID(key),JPH::Vec3::sZero(),JPH::Vec3::sZero());}
        }
        ++stats.simulationSteps;stats.simulatedSeconds+=h;
    }
};
PhysicsWorld::PhysicsWorld(V3 g,unsigned workers):PhysicsWorld([&]{WorldSettings c;c.gravityMps2=g;c.workers=workers;return c;}()){}
PhysicsWorld::PhysicsWorld(const WorldSettings &c){
    vectorCheck(c.gravityMps2);vectorCheck(c.windMps);
    if(!std::isfinite(c.fixedStepSeconds)||c.fixedStepSeconds<.0005||c.fixedStepSeconds>.1||c.maxStepsPerAdvance<1||c.maxStepsPerAdvance>1024||c.maxBodies<1||c.maxBodies>262144||!std::isfinite(c.airDensityKgM3)||c.airDensityKgM3<0)throw std::invalid_argument("Invalid physics world configuration");
    initialize();impl=std::make_unique<Impl>(c);
}
PhysicsWorld::~PhysicsWorld(){while(!impl->bodies.empty())remove({impl->bodies.begin()->first});}
Body PhysicsWorld::box(const BodySettings &s){return impl->create(s,boxShape(s.halfExtent));}
Body PhysicsWorld::sphere(const BodySettings &s,float r){positive(r);return impl->create(s,new JPH::SphereShape(r));}
Body PhysicsWorld::capsule(const BodySettings &s,float h,float r){positive(h);positive(r);return impl->create(s,new JPH::CapsuleShape(h,r));}
Body PhysicsWorld::cylinder(const BodySettings &s,float h,float r){positive(h);positive(r);return impl->create(s,new JPH::CylinderShape(h,r,std::min(.02f,std::min(h,r)*.1f)));}
Body PhysicsWorld::staticTriangleMesh(std::span<const V3> vertices,float friction){
    if (vertices.empty()||vertices.size()%3!=0) throw std::invalid_argument("Static mesh requires triangle triples");
    JPH::TriangleList triangles;
    triangles.reserve(vertices.size()/3);
    for (std::size_t i=0;i<vertices.size();i+=3) {
        const auto a=vertices[i],b=vertices[i+1],c=vertices[i+2];
        vectorCheck(a);vectorCheck(b);vectorCheck(c);
        if (rf::length(rf::cross(b-a,c-a))>1e-7f) triangles.emplace_back(vec(a),vec(b),vec(c));
    }
    if (triangles.empty()) throw std::invalid_argument("Static mesh has no nondegenerate triangles");
    const auto shape=JPH::MeshShapeSettings(triangles).Create();
    if (shape.HasError()) throw std::invalid_argument(shape.GetError().c_str());
    BodySettings settings;
    settings.motion=MotionType::Static;
    settings.friction=friction;
    return impl->create(settings,shape.Get());
}
Body PhysicsWorld::staticBoxes(std::span<const StaticBox> boxes,float friction,float restitution) {
    if (boxes.empty()) throw std::invalid_argument("Static compound requires at least one box");
    BodySettings settings;
    settings.position=boxes.front().position;
    settings.motion=MotionType::Static;
    settings.friction=friction;
    settings.restitution=restitution;
    if (boxes.size()==1) {
        settings.halfExtent=boxes.front().halfExtent;
        settings.rotation=boxes.front().rotation;
        return box(settings);
    }
    JPH::StaticCompoundShapeSettings compound;
    for (const auto& box:boxes) {
        const auto shape=boxShape(box.halfExtent);
        const auto relative=box.position-settings.position;
        vectorCheck(relative);
        compound.AddShape(vec(relative),quat(rotationCheck(box.rotation)),shape.GetPtr());
    }
    const auto shape=compound.Create();
    if (shape.HasError()) throw std::invalid_argument(shape.GetError().c_str());
    return impl->create(settings,shape.Get());
}
void PhysicsWorld::remove(Body b){
    auto id=impl->id(b);auto &api=impl->system.GetBodyInterface();api.RemoveBody(id);api.DestroyBody(id);
    impl->simulated.erase(b.value);
    impl->bodies.erase(b.value);impl->stats.bodies=static_cast<unsigned>(impl->bodies.size());
}
BodyState PhysicsWorld::state(Body b)const{return impl->state(b);}
BodyState PhysicsWorld::interpolatedState(Body b,float alpha)const{
    if(!std::isfinite(alpha)||alpha<0||alpha>1)throw std::invalid_argument("Invalid interpolation fraction");
    auto current=state(b);const auto &old=impl->record(b).previous;
    current.position=rf::mix(old.position,current.position,alpha);current.rotation=rf::slerp(old.rotation,current.rotation,alpha);return current;
}
MassProperties PhysicsWorld::massProperties(Body b)const{return impl->record(b).mass;}
void PhysicsWorld::impulse(Body b,V3 p){vectorCheck(p);impl->dynamic(b);impl->system.GetBodyInterface().AddImpulse(impl->id(b),vec(p));}
void PhysicsWorld::impulseAt(Body b,V3 p,V3 point){vectorCheck(p);vectorCheck(point);impl->dynamic(b);impl->system.GetBodyInterface().AddImpulse(impl->id(b),vec(p),JPH::RVec3(point.x,point.y,point.z));}
void PhysicsWorld::angularImpulse(Body b,V3 p){vectorCheck(p);impl->dynamic(b);impl->system.GetBodyInterface().AddAngularImpulse(impl->id(b),vec(p));}
void PhysicsWorld::force(Body b,V3 f){vectorCheck(f);auto &r=impl->dynamic(b);vectorCheck(r.force+f);r.force+=f;}
void PhysicsWorld::torque(Body b,V3 f){vectorCheck(f);auto &r=impl->dynamic(b);vectorCheck(r.torque+f);r.torque+=f;}
void PhysicsWorld::forceAt(Body b,V3 f,V3 point){vectorCheck(f);vectorCheck(point);auto &r=impl->dynamic(b);V3 t=rf::cross(point-state(b).position,f);vectorCheck(r.force+f);vectorCheck(r.torque+t);r.force+=f;r.torque+=t;}
void PhysicsWorld::continuousForce(Body b,V3 f){vectorCheck(f);impl->dynamic(b).persistentForce=f;}
void PhysicsWorld::clearForces(Body b){auto &r=impl->dynamic(b);r.force=r.torque=r.persistentForce={};}
void PhysicsWorld::velocity(Body b,V3 v){vectorCheck(v);impl->dynamic(b);impl->system.GetBodyInterface().SetLinearVelocity(impl->id(b),vec(v));}
void PhysicsWorld::angularVelocity(Body b,V3 v){vectorCheck(v);impl->dynamic(b);impl->system.GetBodyInterface().SetAngularVelocity(impl->id(b),vec(v));}
void PhysicsWorld::motionType(Body b,MotionType m){
    if(m<MotionType::Static||m>MotionType::Dynamic)throw std::invalid_argument("Choose an explicit motion type");
    auto &r=impl->record(b);auto id=impl->id(b);auto &api=impl->system.GetBodyInterface();
    if(m!=MotionType::Static&&r.shape->MustBeStatic())throw std::invalid_argument("Shape requires a static body");
    auto previous=state(b);
    if(r.motion==MotionType::Static && m!=MotionType::Static)impl->simulated.emplace(b.value,&r);
    if(r.motion!=MotionType::Static && m==MotionType::Static)impl->simulated.erase(b.value);
    api.SetMotionType(id,mode(m),m==MotionType::Static?JPH::EActivation::DontActivate:JPH::EActivation::Activate);
    api.SetObjectLayer(id,m==MotionType::Static?0:1);r.motion=m;r.mass.inverseMassPerKg=m==MotionType::Dynamic?1/r.mass.massKg:0;r.moving=false;r.force=r.torque=r.persistentForce={};
    if(m!=MotionType::Static)api.SetLinearAndAngularVelocity(id,m==MotionType::Dynamic?vec(previous.velocity):JPH::Vec3::sZero(),m==MotionType::Dynamic?vec(previous.angularVelocity):JPH::Vec3::sZero());
    r.previous=state(b);
}
void PhysicsWorld::teleport(Body b,V3 p,Quat q,bool clear){vectorCheck(p);q=rotationCheck(q);auto &r=impl->record(b);auto &api=impl->system.GetBodyInterface();api.SetPositionAndRotation(impl->id(b),JPH::RVec3(p.x,p.y,p.z),quat(q),r.motion==MotionType::Static?JPH::EActivation::DontActivate:JPH::EActivation::Activate);r.moving=false;if(clear&&r.motion!=MotionType::Static)api.SetLinearAndAngularVelocity(impl->id(b),JPH::Vec3::sZero(),JPH::Vec3::sZero());r.previous=state(b);}
std::optional<RayHit> PhysicsWorld::sweep(Body b,V3 d,QueryFilter f)const{vectorCheck(d);return impl->cast(b,d,f);}
std::optional<RayHit> PhysicsWorld::sweepSphere(V3 from,V3 to,float radius,QueryFilter filter)const{
    vectorCheck(from);vectorCheck(to);positive(radius);
    const JPH::SphereShape sphere(radius);
    const auto origin=JPH::RMat44::sTranslation(JPH::RVec3(from.x,from.y,from.z));
    return impl->castShape(JPH::RShapeCast(&sphere,JPH::Vec3::sReplicate(1),origin,vec(to-from)),{},filter);
}
MovementResult PhysicsWorld::moveKinematic(Body b,V3 target,Quat rotation,float seconds,MoveOptions options){
    vectorCheck(target);rotation=rotationCheck(rotation);positive(seconds);
    if(!std::isfinite(options.skinMetres)||options.skinMetres<0||options.skinMetres>.1f)throw std::invalid_argument("Invalid collision skin");
    auto &r=impl->record(b);if(r.motion!=MotionType::Kinematic)throw std::invalid_argument("Controlled motion requires a kinematic body");
    auto old=state(b);V3 delta=target-old.position;float length=rf::length(delta);
    MovementResult result{target,target,{},rotation};
    if(options.block){
        double dot=std::abs(double(old.rotation.x)*rotation.x+double(old.rotation.y)*rotation.y+double(old.rotation.z)*rotation.z+double(old.rotation.w)*rotation.w);
        float angle=float(2*std::acos(std::clamp(dot,0.,1.)));
        // Inflation bounds every vertex's angular travel, conservatively preventing rotation clipping.
        float inflation=2*impl->record(b).shape->GetLocalBounds().GetExtent().Length()*std::sin(angle*.5f);
        auto hit=impl->cast(b,delta,{options.ignore,false},inflation);
        if(hit){result.blocked=true;result.blocker=hit->body;result.normal=hit->normal;
            result.fraction=std::max(0.f,hit->fraction-(length>1e-6f?options.skinMetres/length:0));
            result.acceptedPosition=old.position+delta*result.fraction;result.acceptedRotation=rf::slerp(old.rotation,rotation,result.fraction);
        }
    }
    r.target=result.acceptedPosition;r.targetRotation=result.acceptedRotation;r.remaining=seconds;r.moving=true;return result;
}
std::optional<RayHit> PhysicsWorld::rayCast(V3 from,V3 to,QueryFilter filter)const{
    vectorCheck(from);vectorCheck(to);if(rf::distance(from,to)<1e-8f)return {};
    JPH::RRayCast ray(JPH::RVec3(from.x,from.y,from.z),vec(to-from));JPH::RayCastResult hit;Filter bodyFilter({},filter);
    if(!impl->system.GetNarrowPhaseQuery().CastRay(ray,hit,QueryLayers(filter.staticOnly),{},bodyFilter))return {};
    auto p=ray.GetPointOnRay(hit.mFraction);auto shape=impl->system.GetBodyInterface().GetTransformedShape(hit.mBodyID);
    return RayHit{{hit.mBodyID.GetIndexAndSequenceNumber()},hit.mFraction,from+(to-from)*hit.mFraction,vec(shape.GetWorldSpaceSurfaceNormal(hit.mSubShapeID2,p))};
}
void PhysicsWorld::gravity(V3 g){
    vectorCheck(g);impl->config.gravityMps2=g;impl->system.SetGravity(vec(g));
    for(const auto &[id,r]:impl->simulated)if(r->motion==MotionType::Dynamic)impl->system.GetBodyInterface().ActivateBody(JPH::BodyID(id));
}
V3 PhysicsWorld::gravity()const{return impl->config.gravityMps2;}
double PhysicsWorld::kineticEnergyJoules(Body b)const{
    auto s=state(b);auto p=massProperties(b);auto q=rf::compose({},s.rotation);V3 w=rf::transformVector(rf::inverse(q),s.angularVelocity);
    return .5*p.massKg*rf::dot(s.velocity,s.velocity)+.5*(double(p.inertiaDiagonalKgM2.x)*w.x*w.x+double(p.inertiaDiagonalKgM2.y)*w.y*w.y+double(p.inertiaDiagonalKgM2.z)*w.z*w.z);
}
double PhysicsWorld::potentialEnergyJoules(Body b)const{return -massProperties(b).massKg*rf::dot(gravity(),state(b).position)*impl->record(b).settings.gravityScale;}
void PhysicsWorld::step(float seconds,unsigned collisionSteps){
    if(!std::isfinite(seconds)||seconds<0||seconds>.25f||collisionSteps<1||collisionSteps>8)throw std::invalid_argument("Invalid physics interval");
    if(seconds==0)return;
    impl->motions.clear();
    unsigned count=unsigned(std::ceil(double(seconds)/impl->config.fixedStepSeconds-1e-6));count=std::max(1u,count);
    for(unsigned i=0;i<count;++i)impl->tick(seconds/count,collisionSteps);
    for(const auto &[id,r]:impl->simulated)r->force=r->torque={};
}
AdvanceResult PhysicsWorld::advance(double seconds,const std::function<void(PhysicsWorld &,float)> &beforeTick){
    if(!std::isfinite(seconds)||seconds<0||!std::isfinite(impl->accumulator+seconds))throw std::invalid_argument("Invalid physics frame duration");
    impl->accumulator+=seconds;AdvanceResult result;double h=impl->config.fixedStepSeconds;
    while(impl->accumulator+1e-12>=h&&result.steps<impl->config.maxStepsPerAdvance){
        if(beforeTick)beforeTick(*this,float(h));step(float(h));impl->accumulator=std::max(0.,impl->accumulator-h);++result.steps;
    }
    result.simulatedSeconds=result.steps*h;result.pendingSeconds=impl->accumulator;
    result.interpolationAlpha=float(std::clamp(impl->accumulator/h,0.,1.));result.behind=impl->accumulator>=h;return result;
}
void PhysicsWorld::resetClock(){impl->accumulator=0;}
PhysicsStatistics PhysicsWorld::statistics()const{return impl->stats;}
std::vector<Contact> PhysicsWorld::contacts(){std::lock_guard lock(impl->mutex);std::vector<Contact> result;result.swap(impl->events);return result;}
std::span<const ContactMotion> PhysicsWorld::contactMotion() const { return impl->motions; }
const char *PhysicsWorld::backend(){return "Jolt Physics 5.7.0 / SI rigid-body layer";}
MovementResult KinematicMotor::moveTowards(PhysicsWorld &world,Body body,V3 goal,float seconds,const KinematicMotorSettings &s,MoveOptions options){
    positive(seconds);positive(s.maxSpeedMps);positive(s.accelerationMps2);positive(s.arrivalToleranceMetres);vectorCheck(goal);
    auto current=world.state(body);V3 delta=goal-current.position;float distance=rf::length(delta);
    float speed=distance<=s.arrivalToleranceMetres?0:std::min(s.maxSpeedMps,std::sqrt(2*s.accelerationMps2*distance));
    V3 desired=rf::normalized(delta)*speed,change=desired-velocity_;float maxChange=s.accelerationMps2*seconds;
    velocity_+=rf::length(change)>maxChange?rf::normalized(change)*maxChange:change;
    V3 move=velocity_*seconds;if(rf::length(move)>distance)move=delta;
    auto result=world.moveKinematic(body,current.position+move,current.rotation,seconds,options);
    if(result.blocked)velocity_={};return result;
}
}
