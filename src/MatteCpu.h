// MatteFlow: CPU render (used when Resolve isn't rendering this effect on the GPU).
#pragma once
#include <algorithm>
#include <cmath>
#include <cstdint>
#include "MatteMath.h"

// 16-bit grey matte, top-down. Bilinear + clamp, the same as the GPU texture unit.
struct MFCpuMatte {
    const uint16_t* px;
    int w, h;
    float operator()(float u, float v) const
    {
        const float fx = u * w - 0.5f, fy = v * h - 0.5f;
        int x0 = (int)std::floor(fx), y0 = (int)std::floor(fy);
        const float tx = fx - x0, ty = fy - y0;
        const int xb = std::min(std::max(x0 + 1, 0), w - 1), yb = std::min(std::max(y0 + 1, 0), h - 1);
        x0 = std::min(std::max(x0, 0), w - 1);
        y0 = std::min(std::max(y0, 0), h - 1);
        const float m00 = px[y0 * w + x0], m10 = px[y0 * w + xb];
        const float m01 = px[yb * w + x0], m11 = px[yb * w + xb];
        return ((m00 + (m10 - m00) * tx) * (1 - ty) + (m01 + (m11 - m01) * tx) * ty) * (1.f / 65535.f);
    }
};

// Animated matte between two frames (frame blending when a matte is slowed down). frac = 0: frame a only.
struct MFCpuMatte2 {
    MFCpuMatte a, b;
    float frac;
    float operator()(float u, float v) const
    {
        const float ma = a(u, v);
        return frac > 0.f ? ma + (b(u, v) - ma) * frac : ma;
    }
};

// Renders pixels [x1, x2) of row y into d (which points at pixel x1 of that row).
inline void mf_render_row(int y, int x1, int x2, float* d, const MFImg& a, const MFImg& b, int comps,
                          const MFCpuMatte2& matte, const MFLook& look, const MFMap& map, const MFFx& fx)
{
    for (int x = x1; x < x2; ++x, d += comps)
        mf_shade(x, y, look, map, fx, a, b, matte, comps, d);
}
