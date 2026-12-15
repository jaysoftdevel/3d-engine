#pragma once

#include "math.hpp"
#include <bit>

namespace rf {

struct VisibilityBounds {
    V3 center, halfExtent;

    float distanceSquared(V3 point) const {
        const V3 d=point-center;
        const V3 excess{std::max(0.f,std::abs(d.x)-halfExtent.x),
                        std::max(0.f,std::abs(d.y)-halfExtent.y),
                        std::max(0.f,std::abs(d.z)-halfExtent.z)};
        return dot(excess,excess);
    }
};

using FrustumPlanes = std::array<std::array<float,4>,6>;

inline FrustumPlanes frustumPlanes(const Mat4& matrix) {
    FrustumPlanes planes;
    unsigned index=0;
    for (unsigned row=0;row<3;++row) for (float sign:{-1.f,1.f}) {
        const V3 n{matrix.m[3]+sign*matrix.m[row],matrix.m[7]+sign*matrix.m[4u+row],
            matrix.m[11]+sign*matrix.m[8u+row]};
        const float scale=1.f/std::max(length(n),1.e-12f);
        planes[index++]={n.x*scale,n.y*scale,n.z*scale,
            (matrix.m[15]+sign*matrix.m[12u+row])*scale};
    }
    return planes;
}

class CullingFrustum {
public:
    static constexpr int allPlanes=0x3f,outside=-1;

    explicit CullingFrustum(const Mat4& viewProjection) {
        const auto planes=frustumPlanes(viewProjection);
        for (unsigned i=0;i<planes.size();++i) {
            const auto [x,y,z,offset]=planes[i];
            planes_[i]={{x,y,z},{std::abs(x),std::abs(y),std::abs(z)},offset};
        }
    }

    CullingFrustum(const Mat4& viewProjection,V3 eye,V3 forward,float farPlane)
        : CullingFrustum(viewProjection) {
        // Subtracting the projection rows loses the far plane at large depth ratios.
        const auto n=normalized(forward)*-1.f;
        planes_[4]={n,{std::abs(n.x),std::abs(n.y),std::abs(n.z)},farPlane-dot(n,eye)};
    }

    // Return the planes that still intersect the box. A contained parent
    // lets the traversal drop those tests for every descendant.
    int clip(const VisibilityBounds& box,int mask=allPlanes) const {
        if (mask==outside) return outside;
        for (unsigned pending=unsigned(mask);pending;pending&=pending-1u) {
            const auto index=std::countr_zero(pending);
            const auto& plane=planes_[index];
            const float distance=dot(plane.normal,box.center)+plane.offset;
            const float extent=dot(plane.absolute,box.halfExtent);
            if (distance < -extent) return outside;
            if (distance>=extent) mask&=~(1<<index);
        }
        return mask;
    }

    bool intersects(const VisibilityBounds& box) const { return clip(box)!=outside; }

private:
    struct Plane { V3 normal,absolute; float offset; };
    std::array<Plane,6> planes_;
};

inline constexpr float cameraGuardScale=1.20f;

inline float cameraRasterFar(float nearPlane,float viewFar) {
    // At long ranges, reserve depth values between the draw cutoff and the sky clear value.
    return viewFar>nearPlane*40000.f?viewFar*1.05f:viewFar;
}

inline Mat4 cameraVisibilityMatrix(V3 eye,V3 forward,float fovDegrees,float aspect,float nearPlane,float farPlane,
                                   float scale=cameraGuardScale) {
    auto projection=perspective(fovDegrees*pi/180.f,aspect,nearPlane,farPlane);
    projection.m[0]/=scale;
    projection.m[5]/=scale;
    return projection*lookAt(eye,eye+forward);
}
}
