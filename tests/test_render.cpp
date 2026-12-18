// Checks the matte library lookup, the result-file parser and the CPU render maths.
// Build: see tests/run_tests.sh
#include <cassert>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <string>
#include <vector>

#include "BrowserLauncher.h"
#include "MatteCpu.h"
#include "MatteStore.h"
#define STB_IMAGE_WRITE_IMPLEMENTATION
#include "stb_image_write.h"

static int fails = 0;
#define CHECK(c) do { if (!(c)) { std::printf("FAIL %s:%d  %s\n", __FILE__, __LINE__, #c); ++fails; } } while (0)

static const int W = 480, H = 270;

static std::vector<float> scene(float r0, float g0, float b0, float r1, float g1, float b1)
{
    std::vector<float> img(W * H * 4);
    for (int y = 0; y < H; ++y)
        for (int x = 0; x < W; ++x) {
            float k = (float)y / (H - 1);
            float* p = &img[(y * W + x) * 4];
            p[0] = r0 + (r1 - r0) * k; p[1] = g0 + (g1 - g0) * k; p[2] = b0 + (b1 - b0) * k; p[3] = 1.f;
        }
    return img;
}

// Same steps as MatteFlowEffect::render, without the OFX plumbing.
static MFImg view(const std::vector<float>& v) { return MFImg{v.data(), 0, 0, W, H, W * 4, 4}; }

static MFFx noFx(double t = 0.5, float time = 0)
{
    MFFx f{};
    f.canonW = W; f.canonH = H; f.pxScale = 1; f.time = time; f.env = (float)(4 * t * (1 - t)); f.seed = 12345;
    return f;
}

// All effects on, strongly.
static MFFx allFx(double t, float time)
{
    MFFx f = noFx(t, time);
    f.grainScatter = 0.04f * H; f.grainCell = 2; f.grainAnimate = 1;
    f.turbAmp = 0.05f * H; f.turbScale = 0.15f * H; f.turbOctaves = 4; f.turbSpeed = 0.03f;
    f.heatAmp = 0.03f * H; f.heatScale = 0.2f * H; f.heatSpeed = 0.06f; f.heatPicture = 0.5f;
    f.glitchShift = 0.15f * W; f.glitchBlock = 12; f.glitchDensity = 0.35f; f.glitchRate = 0.5f; f.glitchPicture = 1; f.rgbSplit = 6;
    return f;
}

static std::vector<float> renderAt(const std::string& id, double t, const std::vector<float>& A, const std::vector<float>& B,
                                   float soft, float edge, bool invert, float su = 1, float sv = 1, const MFFx* fxIn = nullptr)
{
    const MFFx fx = fxIn ? *fxIn : noFx(t);
    mf::MatteInfo info = mf::resolveMatte(id);
    std::shared_ptr<const mf::MatteFrame> f;
    const bool seqFlip = info.found && info.isSeq && mf::sequencePlan(info, false, false).startsWhite;
    const double tt = invert ? 1.0 - t : t;
    if (info.found) f = mf::loadFrame(info.files[info.isSeq ? (size_t)std::lround(tt * (info.files.size() - 1)) : 0]);
    bool isSeq = info.found && info.isSeq && f;
    if (!f) f = mf::fallbackFrame();
    const int inv = isSeq ? (invert != seqFlip) : invert;
    MFLook L{(float)t, std::max(0.001f, soft), isSeq ? 0.f : edge, 1.f, 0.95f, 0.8f, inv, isSeq ? 1 : 0, 0.f, 0.f};
    MFMap M{0, 0, 1.f / W, 1.f / H, su, sv, 0, 0};
    std::vector<float> out(W * H * 4);
    for (int y = 0; y < H; ++y)
        mf_render_row(y, 0, W, &out[y * W * 4], view(A), view(B), 4,
                      MFCpuMatte2{{f->px.data(), f->w, f->h}, {f->px.data(), f->w, f->h}, 0.f}, L, M, fx);
    return out;
}

static float maxDiff(const std::vector<float>& a, const std::vector<float>& b)
{
    float m = 0;
    for (size_t i = 0; i < a.size(); ++i) m = std::max(m, std::fabs(a[i] - b[i]));
    return m;
}

int main(int argc, char** argv)
{
    const std::string lib = argc > 1 ? argv[1] : "mattes";
    const std::string outPng = argc > 2 ? argv[2] : "render_test.png";
    setenv("MATTEFLOW_LIBRARY", lib.c_str(), 1);

    // ---- library lookup
    CHECK(mf::libraryPath() == lib);
    mf::MatteInfo still = mf::resolveMatte("Iris Open");
    CHECK(still.found && !still.isSeq && still.files.size() == 1);
    mf::MatteInfo seq = mf::resolveMatte("Ink Bloom");
    CHECK(seq.found && seq.isSeq && seq.files.size() == 40);
    CHECK(seq.files.front().find("0001.png") != std::string::npos && seq.files.back().find("0040.png") != std::string::npos);
    CHECK(!mf::resolveMatte("Does Not Exist").found);
    CHECK(!mf::resolveMatte("").found);
    CHECK(mf::resolveMatte(still.files[0]).found);  // absolute path to a file works too
    auto fr = mf::loadFrame(still.files[0]);
    CHECK(fr && fr->w == 1920 && fr->h == 1080);
    CHECK(mf::loadFrame(still.files[0]).get() == fr.get());  // cached

    // ---- browser result parser
    std::string m;
    CHECK(mf::parseMatteJson("{\"matte\": \"Ink Bloom\", \"library\": \"C:\\\\x\"}", m) && m == "Ink Bloom");
    CHECK(mf::parseMatteJson("{\"matte\": \"Caf\\u00e9 \\\"Wipe\\\"\"}", m) && m == "Caf\xC3\xA9 \"Wipe\"");
    CHECK(mf::parseMatteJson("{\"library\": \"x\", \"matte\": \"Ünïcode 🎬\"}", m) && m == "Ünïcode 🎬");
    CHECK(!mf::parseMatteJson("{}", m));

    // ---- render maths
    auto A = scene(0.95f, 0.45f, 0.2f, 0.35f, 0.1f, 0.3f);
    auto B = scene(0.05f, 0.15f, 0.3f, 0.1f, 0.6f, 0.65f);
    for (const char* id : {"Iris Open", "Ink Bloom", "Clock Wipe", "Does Not Exist"}) {
        CHECK(maxDiff(renderAt(id, 0.0, A, B, 0.1f, 0.05f, false), A) == 0.f);  // t=0 is clip A exactly
        CHECK(maxDiff(renderAt(id, 1.0, A, B, 0.1f, 0.05f, false), B) == 0.f);  // t=1 is clip B exactly
        CHECK(maxDiff(renderAt(id, 1e-4, A, B, 0.1f, 0.05f, true), A) < 0.02f);  // no jump just after the start
        CHECK(maxDiff(renderAt(id, 1 - 1e-4, A, B, 0.1f, 0.05f, true), B) < 0.02f);
    }
    {   // iris: centre opens first, corners last
        auto o = renderAt("Iris Open", 0.3, A, B, 0.05f, 0.f, false);
        const float* c = &o[((H / 2) * W + W / 2) * 4];
        const float* k = &o[(2 * W + 2) * 4];
        CHECK(std::fabs(c[2] - B[((H / 2) * W + W / 2) * 4 + 2]) < 1e-4f);
        CHECK(std::fabs(k[0] - A[(2 * W + 2) * 4]) < 1e-4f);
        auto oi = renderAt("Iris Open", 0.3, A, B, 0.05f, 0.f, true);  // inverted: corners first
        CHECK(std::fabs(oi[(2 * W + 2) * 4 + 2] - B[(2 * W + 2) * 4 + 2]) < 1e-4f);
    }
    {   // "Linear Wipe Left": left side goes first, and y is flipped correctly (Linear Wipe Down: top first)
        auto o = renderAt("Linear Wipe Left", 0.4, A, B, 0.02f, 0.f, false);
        CHECK(std::fabs(o[((H / 2) * W + 5) * 4] - B[((H / 2) * W + 5) * 4]) < 1e-4f);
        CHECK(std::fabs(o[((H / 2) * W + W - 5) * 4] - A[((H / 2) * W + W - 5) * 4]) < 1e-4f);
        auto d = renderAt("Linear Wipe Down", 0.4, A, B, 0.02f, 0.f, false);
        const int top = H - 3, bottom = 2;  // OFX rows go bottom-up
        CHECK(std::fabs(d[(top * W + 10) * 4] - B[(top * W + 10) * 4]) < 1e-4f);
        CHECK(std::fabs(d[(bottom * W + 10) * 4] - A[(bottom * W + 10) * 4]) < 1e-4f);
    }

    // ---- matte effects
    {
        // t=0 and t=1 are still exactly clip A and clip B with every effect on
        for (const char* id : {"Iris Open", "Ink Bloom", "Linear Wipe Left"}) {
            MFFx f0 = allFx(0.0, 10), f1 = allFx(1.0, 10);
            CHECK(maxDiff(renderAt(id, 0.0, A, B, 0.1f, 0.05f, false, 1, 1, &f0), A) == 0.f);
            CHECK(maxDiff(renderAt(id, 1.0, A, B, 0.1f, 0.05f, false, 1, 1, &f1), B) == 0.f);
        }
        // effects off = the plain render, bit for bit
        MFFx off = noFx(0.4);
        CHECK(maxDiff(renderAt("Iris Open", 0.4, A, B, 0.05f, 0.f, false, 1, 1, &off), renderAt("Iris Open", 0.4, A, B, 0.05f, 0.f, false)) == 0.f);
        // deterministic: same frame, same picture; animated grain changes from frame to frame
        MFFx g = noFx(0.4, 3); g.grainScatter = 0.04f * H; g.grainCell = 2; g.grainAnimate = 1;
        auto g1 = renderAt("Linear Wipe Left", 0.4, A, B, 0.02f, 0.f, false, 1, 1, &g);
        CHECK(maxDiff(g1, renderAt("Linear Wipe Left", 0.4, A, B, 0.02f, 0.f, false, 1, 1, &g)) == 0.f);
        MFFx g4 = g; g4.time = 4;
        CHECK(maxDiff(g1, renderAt("Linear Wipe Left", 0.4, A, B, 0.02f, 0.f, false, 1, 1, &g4)) > 0.1f);
        // grain only touches the edge: far left is still B, far right still A
        auto plain = renderAt("Linear Wipe Left", 0.4, A, B, 0.02f, 0.f, false);
        int changedNearEdge = 0, changedFar = 0;
        for (int y = 0; y < H; ++y)
            for (int x = 0; x < W; ++x) {
                const size_t i = (size_t)(y * W + x) * 4;
                const bool diff = std::fabs(g1[i] - plain[i]) > 1e-4f;
                const float fu = (x + 0.5f) / W;
                if (std::fabs(fu - 0.4f) < 0.02f) changedNearEdge += diff;
                if (std::fabs(fu - 0.4f) > 0.15f) changedFar += diff;
            }
        CHECK(changedNearEdge > W * H / 100);
        CHECK(changedFar == 0);
        // heat wave + glitch with the picture amounts at 0 only move the matte edge: away from it, the
        // picture is untouched (no ripple, no jump, no RGB split on the clips)
        {
            MFFx hg = allFx(0.4, 7);
            hg.grainScatter = 0; hg.turbAmp = 0;
            hg.heatPicture = 0; hg.glitchPicture = 0; hg.rgbSplit = 0;
            auto o = renderAt("Linear Wipe Left", 0.4, A, B, 0.02f, 0.f, false, 1, 1, &hg);
            auto plain2 = renderAt("Linear Wipe Left", 0.4, A, B, 0.02f, 0.f, false);
            int far = 0, near = 0;
            for (int y = 0; y < H; ++y)
                for (int x = 0; x < W; ++x) {
                    const size_t i = (size_t)(y * W + x) * 4;
                    const float fu = (x + 0.5f) / W;
                    const bool diff = std::fabs(o[i] - plain2[i]) > 1e-5f || std::fabs(o[i + 2] - plain2[i + 2]) > 1e-5f;
                    if (std::fabs(fu - 0.4f) > 0.25f) far += diff; else near += diff;
                }
            CHECK(far == 0);
            CHECK(near > 0);
            // and with Heat on Picture up, the clips do move (the test footage is a vertical gradient,
            // so sideways glitch jumps wouldn't show; heat also moves things vertically)
            hg.heatPicture = 1;
            auto o2 = renderAt("Linear Wipe Left", 0.4, A, B, 0.02f, 0.f, false, 1, 1, &hg);
            CHECK(maxDiff(o2, o) > 0.f);
        }
        // Finish Cleanly: an animated matte that only reaches 50% doesn't cut at the end
        {
            MFLook L{}; L.isSeq = 1; L.soft = 0.001f; L.seqOut = 0.15f; L.seqIn = 0.15f;
            float r, e;
            L.t = 0.5f;  mf_mix(0.5f, L, r, e); CHECK(std::fabs(r - 0.5f) < 1e-6f);   // middle untouched
            L.t = 0.92f; mf_mix(0.5f, L, r, e); CHECK(r > 0.5f && r < 1.f);            // fading the rest in
            L.t = 0.999f; mf_mix(0.5f, L, r, e); CHECK(r > 0.99f);                     // ends on B
            L.t = 0.01f; mf_mix(0.2f, L, r, e); CHECK(r < 0.01f);                      // starts on A
            L.seqIn = L.seqOut = 0.f; L.t = 0.92f; mf_mix(0.5f, L, r, e); CHECK(r == 0.5f);  // off: untouched
        }
        // stop motion holds
        CHECK(mf_hold_time(37, 1) == 37 && mf_hold_time(37, 3) == 36 && mf_hold_time(38, 3) == 36 && mf_hold_time(39, 3) == 39);
        // noise is in range
        float lo = 9, hi = -9;
        for (int i = 0; i < 20000; ++i) {
            const float n = mf_fbm(i * 0.137f, i * 0.071f, i * 0.01f, 4, i & 1, 99);
            lo = std::min(lo, n); hi = std::max(hi, n);
        }
        CHECK(lo >= -1.f && hi <= 1.f && hi - lo > 0.8f);
    }

    // ---- held frames at the start and end of an animated matte are found
    {
        const std::string dir = std::string(argc > 4 ? argv[4] : "/tmp") + "/mf_hold_test";
        (void)!std::system(("rm -rf '" + dir + "' && mkdir -p '" + dir + "/Held/frames'").c_str());
        std::vector<unsigned char> img(64 * 36);
        for (int i = 0; i < 14; ++i) {           // 0-4 black (held), 5-9 moving, 10-13 white (held)
            const int v = i < 5 ? 0 : (i >= 10 ? 255 : (i - 4) * 40);
            for (size_t k = 0; k < img.size(); ++k) img[k] = (unsigned char)std::min(255, v + (int)(k % 64 < (size_t)(i * 4) ? 0 : 0));
            char name[64];
            std::snprintf(name, sizeof name, "/Held/frames/%04d.png", i + 1);
            stbi_write_png((dir + name).c_str(), 64, 36, 1, img.data(), 64);
        }
        mf::MatteInfo held = mf::resolveMatte(dir + "/Held");
        CHECK(held.found && held.isSeq && held.files.size() == 14);
        mf::FrameRange fr = mf::activeFrames(held);
        CHECK(fr.first == 4 && fr.last == 10);
        mf::FrameRange ink = mf::activeFrames(mf::resolveMatte("Ink Bloom"));   // frames 1-2 and 38-40 are identical
        CHECK(ink.first == 1 && ink.last == 37);
        mf::FrameRange still = mf::activeFrames(mf::resolveMatte("Iris Open")); // a still: nothing to trim
        CHECK(still.first == 0 && still.last == 0);

        // round trip: black -> white -> black (a cover-and-reveal overlay) stops at the peak
        (void)!std::system(("mkdir -p '" + dir + "/Trip/frames' '" + dir + "/OneWay/frames'").c_str());
        for (int i = 0; i < 25; ++i) {
            // frames 0-2 held black, 3-11 grow to white, 12-14 held white (peak), 15-21 shrink, 22-24 held black
            int v = i <= 2 ? 0 : (i <= 11 ? (i - 2) * 255 / 9 : (i <= 14 ? 255 : (i <= 21 ? 255 - (i - 14) * 255 / 8 : 0)));
            for (size_t k = 0; k < img.size(); ++k) img[k] = (unsigned char)((k % 64) * 4 < (size_t)v ? 255 : 0);  // a wipe
            char name[64];
            std::snprintf(name, sizeof name, "/Trip/frames/%04d.png", i + 1);
            stbi_write_png((dir + name).c_str(), 64, 36, 1, img.data(), 64);
            if (i < 15) {   // the same, without the return trip
                std::snprintf(name, sizeof name, "/OneWay/frames/%04d.png", i + 1);
                stbi_write_png((dir + name).c_str(), 64, 36, 1, img.data(), 64);
            }
        }
        mf::MatteInfo trip = mf::resolveMatte(dir + "/Trip");
        mf::SeqPlan tp = mf::sequencePlan(trip, true, true);
        CHECK(tp.roundTrip && tp.first == 2 && tp.last == 11 && !tp.startsWhite);
        mf::SeqPlan tpOff = mf::sequencePlan(trip, true, false);       // Stop at Peak off: the whole thing
        CHECK(!tpOff.roundTrip && tpOff.first == 2 && tpOff.last == 22);
        mf::SeqPlan ow = mf::sequencePlan(mf::resolveMatte(dir + "/OneWay"), true, true);
        CHECK(!ow.roundTrip && ow.first == 2 && ow.last == 11);
        mf::SeqPlan inkPlan = mf::sequencePlan(mf::resolveMatte("Ink Bloom"), true, true);
        CHECK(!inkPlan.roundTrip && inkPlan.first == 1 && inkPlan.last == 37);
    }

    // ---- effects sheet: rows = effects, columns = progress
    if (argc > 3) {
        const char* fxNames[] = {"none", "grain", "turbulence", "heat", "glitch", "all"};
        const int rows2 = 6, cols2 = 5, cw2 = W / 2, ch2 = H / 2;
        std::vector<unsigned char> sheet2(cols2 * cw2 * rows2 * ch2 * 3, 20);
        for (int r = 0; r < rows2; ++r)
            for (int c = 0; c < cols2; ++c) {
                const double t = 0.15 + 0.175 * c;
                MFFx a = allFx(t, 10 + c), f = noFx(t, 10 + c);
                if (r == 1) { f.grainScatter = a.grainScatter; f.grainCell = a.grainCell; f.grainAnimate = 1; }
                if (r == 2) { f.turbAmp = a.turbAmp; f.turbScale = a.turbScale; f.turbOctaves = 4; f.turbSpeed = a.turbSpeed; }
                if (r == 3) { f.heatAmp = a.heatAmp; f.heatScale = a.heatScale; f.heatSpeed = a.heatSpeed; f.heatPicture = a.heatPicture; }
                if (r == 4) { f.glitchShift = a.glitchShift; f.glitchBlock = a.glitchBlock; f.glitchDensity = a.glitchDensity; f.glitchRate = a.glitchRate; f.glitchPicture = 1; f.rgbSplit = a.rgbSplit; }
                if (r == 5) f = a;
                auto o = renderAt(r == 4 ? "Iris Open" : "Linear Wipe Left", t, A, B, 0.03f, 0.f, false, 1, 1, &f);
                for (int y = 0; y < ch2; ++y)
                    for (int x = 0; x < cw2; ++x) {
                        const float* q0 = &o[((H - 1 - y * 2) * W + x * 2) * 4];
                        unsigned char* q = &sheet2[((r * ch2 + y) * cols2 * cw2 + c * cw2 + x) * 3];
                        for (int k = 0; k < 3; ++k) q[k] = (unsigned char)std::lround(std::min(1.f, std::max(0.f, q0[k])) * 255);
                    }
            }
        stbi_write_png(argv[3], cols2 * cw2, rows2 * ch2, 3, sheet2.data(), cols2 * cw2 * 3);
        (void)fxNames;
    }

    // ---- contact sheet: rows = mattes, columns = progress
    const char* ids[] = {"Iris Open", "Clock Wipe", "Hex Grid", "Ink Bloom", "Brush Strokes"};
    const double ts[] = {0.15, 0.35, 0.55, 0.75, 0.9};
    const int cw = W / 2, ch = H / 2, cols = 5, rows = 5;
    std::vector<unsigned char> sheet(cols * cw * rows * ch * 3, 20);
    for (int r = 0; r < rows; ++r)
        for (int c = 0; c < cols; ++c) {
            auto o = renderAt(ids[r], ts[c], A, B, 0.08f, r == 0 ? 0.04f : 0.f, false);
            for (int y = 0; y < ch; ++y)
                for (int x = 0; x < cw; ++x) {
                    const float* p = &o[((H - 1 - y * 2) * W + x * 2) * 4];  // flip to top-down
                    unsigned char* q = &sheet[((r * ch + y) * cols * cw + c * cw + x) * 3];
                    for (int k = 0; k < 3; ++k) q[k] = (unsigned char)std::lround(std::min(1.f, std::max(0.f, p[k])) * 255);
                }
        }
    stbi_write_png(outPng.c_str(), cols * cw, rows * ch, 3, sheet.data(), cols * cw * 3);

    std::printf(fails ? "%d check(s) failed\n" : "all checks passed\n", fails);
    return fails ? 1 : 0;
}
