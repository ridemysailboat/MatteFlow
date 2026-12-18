// MatteFlow: the blend maths and matte effects, shared by the CPU path and the CUDA kernel so both
// render exactly the same picture.
#pragma once
#include <math.h>

#if defined(__CUDACC__)
#define MF_HD __host__ __device__ __forceinline__
#else
#define MF_HD inline
#endif

struct MFLook {
    float t;          // transition progress 0..1 (from the host's "Transition" param)
    float soft;       // luma wipe softness, >= 0.001
    float edge;       // edge band width (0 = off)
    float er, eg, eb; // edge colour
    int   invert;     // flip the matte's black and white (for animated mattes the caller also reverses time)
    int   isSeq;      // animated matte: the frame's value IS the mix
    float seqIn;      // animated matte doesn't start fully on clip A: fade it in over this share of the transition (0 = off)
    float seqOut;     // ... doesn't end fully on clip B: fade the rest to B over this share at the end (0 = off)
};

// Maps an output pixel to matte texture coordinates (0..1, origin top-left).
struct MFMap {
    float fx1, fy1;   // frame origin in pixels (OFX: y up)
    float invFw, invFh;
    float su, sv;     // fit/fill scale around the centre
    int   flipH, flipV;
};

// Matte effects. Sizes are in canonical (full-resolution) frame pixels so the look doesn't change
// with Resolve's proxy/render scale. All effects are off when their amount is 0.
struct MFFx {
    float canonW, canonH;   // frame size at full resolution
    float pxScale;          // render pixels per canonical pixel (Resolve's render scale)
    float time;             // frame number driving the animation (already held for stop motion)
    float env;              // 4t(1-t): picture effects fade in and out so t=0 is A and t=1 is B exactly
    unsigned seed;

    float grainScatter;     // px: how far the matte edge is scattered into grain
    float grainCell;        // px: grain size
    int   grainAnimate;     // new grain every frame

    float turbAmp;          // px: turbulent displacement of the matte
    float turbScale;        // px: feature size
    int   turbOctaves;      // detail
    float turbSpeed;        // evolution per frame

    float heatAmp;          // px: heat-wave ripple of the matte
    float heatScale;        // px: wave size
    float heatSpeed;        // rise per frame, in wave sizes
    float heatPicture;      // 0..1: how much the pictures ripple too

    float glitchShift;      // px: max sideways jump of a glitched slice
    float glitchBlock;      // px: slice height
    float glitchDensity;    // 0..1: share of slices that jump
    float glitchRate;       // 0..1: how often the pattern changes (1 = every frame)
    float glitchPicture;    // 0..1: how much the pictures jump with the matte
    float rgbSplit;         // px: colour channel split during the glitch
};

MF_HD float mf_clamp01(float x) { return x < 0.f ? 0.f : (x > 1.f ? 1.f : x); }

// m: matte value at this pixel. Returns reveal r (0 = clip A, 1 = clip B) and edge amount e.
MF_HD void mf_mix(float m, const MFLook& L, float& r, float& e)
{
    if (L.invert) m = 1.f - m;
    e = 0.f;
    if (L.t <= 0.f) { r = 0.f; return; }
    if (L.t >= 1.f) { r = 1.f; return; }
    if (L.isSeq) {
        r = mf_clamp01(m);
        // "Finish Cleanly": a matte that never quite covers (or starts part-covered) would cut at the ends
        if (L.seqOut > 0.f) { const float k = mf_clamp01((L.t - (1.f - L.seqOut)) / L.seqOut); r += (1.f - r) * k * k * (3.f - 2.f * k); }
        if (L.seqIn > 0.f) { const float k = mf_clamp01(L.t / L.seqIn); r *= k * k * (3.f - 2.f * k); }
        return;
    }
    // Luma wipe: the threshold sweeps from black to white. Dark parts of the matte go first.
    // Sweeping a little past both ends guarantees pure A at t=0 and pure B at t=1.
    const float d = L.t * (1.f + L.soft + L.edge) - m;
    r = mf_clamp01((d - L.edge) / L.soft);
    if (L.edge > 0.f) e = mf_clamp01(d / L.edge) * (1.f - r);
}

// Frame coordinates (0..1, OFX y up) -> matte texture coordinates (0..1, top-down), with fit and flips.
MF_HD void mf_frame_to_matte(const MFMap& M, float fu, float fv, float& u, float& v)
{
    u = 0.5f + (fu - 0.5f) * M.su;
    v = 0.5f + (fv - 0.5f) * M.sv;
    if (M.flipH) u = 1.f - u;
    if (M.flipV) v = 1.f - v;
    v = 1.f - v; // OFX images are bottom-up, matte files are top-down
}

MF_HD void mf_uv(const MFMap& M, float px, float py, float& u, float& v)
{
    mf_frame_to_matte(M, (px + 0.5f - M.fx1) * M.invFw, (py + 0.5f - M.fy1) * M.invFh, u, v);
}

// out = mix(mix(A, edge, e), B, r). Written so r=0 gives A and r=1 gives B bit-exactly.
MF_HD float mf_blend(float a, float b, float edgeC, float r, float e)
{
    const float ae = a * (1.f - e) + edgeC * e;
    return ae * (1.f - r) + b * r;
}

// ---------------------------------------------------------------------------------------------- noise
// Integer hashing, so the CPU and the GPU produce the same grain and glitches.

MF_HD unsigned mf_hash(unsigned x)
{
    x ^= x >> 16; x *= 0x7feb352dU;
    x ^= x >> 15; x *= 0x846ca68bU;
    x ^= x >> 16;
    return x;
}
MF_HD unsigned mf_hash3(int a, int b, int c, unsigned seed)
{
    return mf_hash((unsigned)a * 0x8da6b343U ^ mf_hash((unsigned)b * 0xd8163841U ^ mf_hash((unsigned)c * 0xcb1ab31fU ^ seed)));
}
MF_HD float mf_u01(unsigned h) { return (float)(h >> 8) * (1.f / 16777216.f); }  // [0,1)

MF_HD float mf_smooth(float t) { return t * t * (3.f - 2.f * t); }
MF_HD float mf_lerp(float a, float b, float t) { return a + (b - a) * t; }

// Smooth 3D value noise in [0,1]; z is usually time.
MF_HD float mf_vnoise(float x, float y, float z, unsigned seed)
{
    const float fx = floorf(x), fy = floorf(y), fz = floorf(z);
    const int ix = (int)fx, iy = (int)fy, iz = (int)fz;
    const float tx = mf_smooth(x - fx), ty = mf_smooth(y - fy), tz = mf_smooth(z - fz);
    float c[2];
    for (int k = 0; k < 2; ++k) {
        const float a = mf_u01(mf_hash3(ix, iy, iz + k, seed)), b = mf_u01(mf_hash3(ix + 1, iy, iz + k, seed));
        const float d = mf_u01(mf_hash3(ix, iy + 1, iz + k, seed)), e = mf_u01(mf_hash3(ix + 1, iy + 1, iz + k, seed));
        c[k] = mf_lerp(mf_lerp(a, b, tx), mf_lerp(d, e, tx), ty);
    }
    return mf_lerp(c[0], c[1], tz);
}

// Fractal noise in [-1,1]. turbulent: sum of |noise| (ridged, rough edges) instead of smooth noise.
MF_HD float mf_fbm(float x, float y, float z, int octaves, bool turbulent, unsigned seed)
{
    float sum = 0.f, amp = 1.f, norm = 0.f;
    for (int o = 0; o < octaves; ++o) {
        float n = mf_vnoise(x, y, z, seed + 1013u * (unsigned)o) * 2.f - 1.f;
        if (turbulent) n = fabsf(n) * 2.f - 1.f;
        sum += n * amp;
        norm += amp;
        amp *= 0.5f;
        x = x * 2.03f + 17.1f;
        y = y * 2.03f + 9.7f;
        z *= 1.7f;
    }
    return norm > 0.f ? sum / norm : 0.f;
}

// Stop motion: the frame each step is held from. hold = 1 leaves time alone.
MF_HD double mf_hold_time(double time, int hold)
{
    return hold > 1 ? floor(time / hold) * hold : time;
}

// ---------------------------------------------------------------------------------------------- images

struct MFImg {
    const float* data;      // pixel (x1, y1)
    int x1, y1, x2, y2;     // bounds
    int rowFloats;          // row stride in floats
    int comps;              // 3 or 4
};

MF_HD float mf_fetch(const MFImg& im, int x, int y, int c)
{
    x = x < im.x1 ? im.x1 : (x >= im.x2 ? im.x2 - 1 : x);
    y = y < im.y1 ? im.y1 : (y >= im.y2 ? im.y2 - 1 : y);
    return im.data[(long long)(y - im.y1) * im.rowFloats + (long long)(x - im.x1) * im.comps + c];
}

// Bilinear sample at pixel position (x, y), where integer positions are pixel centres.
MF_HD float mf_sample(const MFImg& im, float x, float y, int c)
{
    const float fx = floorf(x), fy = floorf(y);
    const int ix = (int)fx, iy = (int)fy;
    const float tx = x - fx, ty = y - fy;
    if (tx == 0.f && ty == 0.f) return mf_fetch(im, ix, iy, c);
    const float a = mf_fetch(im, ix, iy, c), b = mf_fetch(im, ix + 1, iy, c);
    const float d = mf_fetch(im, ix, iy + 1, c), e = mf_fetch(im, ix + 1, iy + 1, c);
    return mf_lerp(mf_lerp(a, b, tx), mf_lerp(d, e, tx), ty);
}

// ---------------------------------------------------------------------------------------------- one pixel

// The whole look of one output pixel. MS is the matte sampler: float operator()(u, v) with u, v in 0..1
// (bilinear, clamped): a 16-bit CPU image or a CUDA texture.
template <class MS>
MF_HD void mf_shade(int x, int y, const MFLook& L, const MFMap& M, const MFFx& F,
                    const MFImg& A, const MFImg& B, const MS& matte, int comps, float* out)
{
    const float fu = (x + 0.5f - M.fx1) * M.invFw;   // 0..1 across the frame
    const float fv = (y + 0.5f - M.fy1) * M.invFh;   // 0..1, bottom-up
    const float W = F.canonW, H = F.canonH;
    const float px = fu * W, py = (1.f - fv) * H;     // canonical pixels, top-down

    float dx = 0.f, dy = 0.f;    // matte displacement, canonical px (y down)
    float pdx = 0.f, pdy = 0.f;  // picture displacement, canonical px (y down)
    float split = 0.f;           // RGB split, canonical px

    if (F.glitchShift > 0.f && F.glitchBlock > 0.f) {
        const int step = (int)floorf(F.time * F.glitchRate);
        const int band = (int)floorf(py / F.glitchBlock);
        const unsigned h = mf_hash3(band, step, 7, F.seed);
        if (mf_u01(h) < F.glitchDensity) {
            // the slice jumps; long slices sometimes break into a couple of pieces
            const int piece = (int)floorf(px / (W * (0.25f + 0.75f * mf_u01(mf_hash(h ^ 0x51ed27u)))));
            const float s = (mf_u01(mf_hash3(band, step, piece, F.seed ^ 0xa511e9b3u)) * 2.f - 1.f) * F.glitchShift;
            dx += s;
            pdx += s * F.glitchPicture;
            split = F.rgbSplit;    // only in the slices that glitch
        }
    }
    if (F.heatAmp > 0.f && F.heatScale > 0.f) {
        // rising, flowing ripple: mostly sideways, a little vertical
        const float sx = px / F.heatScale, sy = py / F.heatScale + F.time * F.heatSpeed;
        const float nx = mf_fbm(sx, sy, F.time * F.heatSpeed * 0.35f, 2, false, F.seed ^ 0x68e31da4u);
        const float ny = mf_fbm(sx + 31.7f, sy * 0.7f, F.time * F.heatSpeed * 0.35f, 2, false, F.seed ^ 0xb5297a4du);
        dx += nx * F.heatAmp;
        dy += ny * F.heatAmp * 0.35f;
        pdx += nx * F.heatAmp * F.heatPicture;
        pdy += ny * F.heatAmp * 0.35f * F.heatPicture;
    }
    if (F.turbAmp > 0.f && F.turbScale > 0.f) {
        const float sx = px / F.turbScale, sy = py / F.turbScale, sz = F.time * F.turbSpeed;
        dx += mf_fbm(sx, sy, sz, F.turbOctaves, true, F.seed ^ 0x1b56c4e9u) * F.turbAmp;
        dy += mf_fbm(sx + 47.3f, sy + 11.9f, sz, F.turbOctaves, true, F.seed ^ 0x7f4a7c15u) * F.turbAmp;
    }
    if (F.grainScatter > 0.f && F.grainCell > 0.f) {
        const int cx = (int)floorf(px / F.grainCell), cy = (int)floorf(py / F.grainCell);
        const unsigned h = mf_hash3(cx, cy, F.grainAnimate ? (int)floorf(F.time) : 0, F.seed ^ 0x9e3779b9u);
        dx += (mf_u01(h) * 2.f - 1.f) * F.grainScatter;
        dy += (mf_u01(mf_hash(h)) * 2.f - 1.f) * F.grainScatter;
    }

    // ---- the matte
    float u, v;
    mf_frame_to_matte(M, fu + dx / W, fv - dy / H, u, v);
    const float m = matte(mf_clamp01(u), mf_clamp01(v));
    float r, e;
    mf_mix(m, L, r, e);

    // ---- the pictures
    const float k = F.env * F.pxScale;   // canonical px -> render px, faded in and out
    const float ox = pdx * k, oy = -pdy * k, sp = split * k;
    if (ox == 0.f && oy == 0.f && sp == 0.f) {
        for (int c = 0; c < comps; ++c) {
            const float ec = c == 0 ? L.er : (c == 1 ? L.eg : (c == 2 ? L.eb : 1.f));
            out[c] = mf_blend(mf_fetch(A, x, y, c), mf_fetch(B, x, y, c), ec, r, e);
        }
        return;
    }
    for (int c = 0; c < comps; ++c) {
        const float cs = c == 0 ? sp : (c == 2 ? -sp : 0.f);   // red one way, blue the other
        const float sx = x + ox + cs, sy = y + oy;
        const float ec = c == 0 ? L.er : (c == 1 ? L.eg : (c == 2 ? L.eb : 1.f));
        out[c] = mf_blend(mf_sample(A, sx, sy, c), mf_sample(B, sx, sy, c), ec, r, e);
    }
}
