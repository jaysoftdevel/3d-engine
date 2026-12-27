#pragma once

#include "math.hpp"
#include <bit>
#if defined(__SSE2__) || defined(_M_X64)
#include <emmintrin.h>
#elif defined(__aarch64__) && defined(__ARM_NEON)
#include <arm_neon.h>
#endif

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
#if defined(__SSE2__) || defined(_M_X64) || (defined(__aarch64__) && defined(__ARM_NEON))
            if (i<4) {
                sides_[0][i]=x;
                sides_[1][i]=y;
                sides_[2][i]=z;
                sides_[3][i]=offset;
            }
#endif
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
        int test=mask;
#if defined(__SSE2__) || defined(_M_X64) || (defined(__aarch64__) && defined(__ARM_NEON))
        // Use the packed side planes for a full test. Descendants with a
        // partial mask still skip all planes already satisfied by the parent.
        if (mask==allPlanes) {
            const int sides=clipSides(box);
            if (sides==outside) return outside;
            test=0x30;
            mask=test|sides;
        }
#endif
        for (unsigned pending=unsigned(test);pending;pending&=pending-1u) {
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

#if defined(__SSE2__) || defined(_M_X64) || (defined(__aarch64__) && defined(__ARM_NEON))
    std::array<std::array<float,4>,4> sides_{};

    int clipSides(const VisibilityBounds& box) const {
        const auto [cx,cy,cz]=box.center;
        const auto [ex,ey,ez]=box.halfExtent;
#if defined(__SSE2__) || defined(_M_X64)
        const auto x=_mm_loadu_ps(sides_[0].data()),y=_mm_loadu_ps(sides_[1].data()),z=_mm_loadu_ps(sides_[2].data());
        const auto planeDot=[](__m128 nx,__m128 ny,__m128 nz,float px,float py,float pz) {
            return _mm_add_ps(_mm_add_ps(_mm_mul_ps(nx,_mm_set1_ps(px)),_mm_mul_ps(ny,_mm_set1_ps(py))),
                _mm_mul_ps(nz,_mm_set1_ps(pz)));
        };
        const auto distance=_mm_add_ps(planeDot(x,y,z,cx,cy,cz),_mm_loadu_ps(sides_[3].data()));
        const auto sign=_mm_set1_ps(-0.f);
        const auto extent=planeDot(_mm_andnot_ps(sign,x),_mm_andnot_ps(sign,y),_mm_andnot_ps(sign,z),ex,ey,ez);
        if (_mm_movemask_ps(_mm_cmplt_ps(distance,_mm_xor_ps(sign,extent)))) return outside;
        return 0x0f&~_mm_movemask_ps(_mm_cmpge_ps(distance,extent));
#else
        const auto x=vld1q_f32(sides_[0].data()),y=vld1q_f32(sides_[1].data()),z=vld1q_f32(sides_[2].data());
        const auto planeDot=[](float32x4_t nx,float32x4_t ny,float32x4_t nz,float px,float py,float pz) {
            return vaddq_f32(vaddq_f32(vmulq_n_f32(nx,px),vmulq_n_f32(ny,py)),vmulq_n_f32(nz,pz));
        };
        const auto distance=vaddq_f32(planeDot(x,y,z,cx,cy,cz),vld1q_f32(sides_[3].data()));
        const auto extent=planeDot(vabsq_f32(x),vabsq_f32(y),vabsq_f32(z),ex,ey,ez);
        if (vmaxvq_u32(vcltq_f32(distance,vnegq_f32(extent)))) return outside;
        constexpr unsigned bits[]{1u,2u,4u,8u};
        return 0x0f&~int(vaddvq_u32(vandq_u32(vcgeq_f32(distance,extent),vld1q_u32(bits))));
#endif
    }
#endif
};

// Streaming has a wide guard. Final submissions only need two internal
// pixels per edge for projection jitter, rounding and subpixel coverage.
inline constexpr float cameraGuardScale=1.20f;
inline constexpr float rasterGuardScale(unsigned width,unsigned height) {
    const auto shorter=std::max(1u,std::min(width,height));
    return std::min(cameraGuardScale,1.f+4.f/float(shorter));
}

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
