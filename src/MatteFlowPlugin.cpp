// MatteFlow: luma wipe + animated matte transition for DaVinci Resolve (OpenFX).
//
// Drop "MatteFlow" between two clips on the Edit or Cut page. Pick the matte with
// "Open Matte Browser" in the Inspector, or type a matte's name.
#include <algorithm>
#include <cmath>
#include <cstring>
#include <cstdio>
#include <memory>
#include <string>

#include "ofxsImageEffect.h"
#include "ofxsMultiThread.h"
#include "ofxsProcessing.h"

#include "BrowserLauncher.h"
#include "MatteCpu.h"
#include "MatteMath.h"
#include "MatteStore.h"
#ifdef MF_WITH_CUDA
#include "MatteFlowCuda.h"
#endif

#define kPluginName "MatteFlow"
#define kPluginGrouping "MatteFlow"
#define kPluginDescription "Luma wipes and animated matte transitions from your MatteFlow library."
#define kPluginIdentifier "com.matteflow.MatteFlowTransition"
#define kPluginVersionMajor 1
#define kPluginVersionMinor 4

#define kParamMatte "matte"
#define kParamBrowse "browse"
#define kParamStatus "status"
#define kParamSoftness "softness"
#define kParamInvert "invert"
#define kParamFit "fit"
#define kParamFlipH "flipH"
#define kParamFlipV "flipV"
#define kParamEdgeWidth "edgeWidth"
#define kParamEdgeColor "edgeColor"
#define kParamStopMotion "stopMotion"
#define kParamGrainAmount "grainAmount"
#define kParamGrainSize "grainSize"
#define kParamGrainAnimate "grainAnimate"
#define kParamTurbAmount "turbAmount"
#define kParamTurbSize "turbSize"
#define kParamTurbDetail "turbDetail"
#define kParamTurbSpeed "turbSpeed"
#define kParamHeatAmount "heatAmount"
#define kParamHeatSize "heatSize"
#define kParamHeatSpeed "heatSpeed"
#define kParamHeatPicture "heatOnPicture"   // renamed in 1.3: picture effects now default to off
#define kParamGlitchAmount "glitchAmount"
#define kParamGlitchBlock "glitchBlock"
#define kParamGlitchDensity "glitchDensity"
#define kParamGlitchRate "glitchRate"
#define kParamGlitchPicture "glitchOnPicture"
#define kParamRgbSplit "glitchRgbSplit"
#define kParamFxSeed "fxSeed"
#define kParamTiming "timing"
#define kParamTrimHolds "trimHolds"
#define kParamFrameBlend "frameBlend"
#define kParamStopAtPeak "stopAtPeak"
#define kParamUseFrom "useFrom"
#define kParamUseTo "useTo"
#define kParamFinishClean "finishCleanly"

enum FitMode { eFitStretch = 0, eFitFill, eFitFit };
enum TimingMode { eTimingFit = 0, eTimingHost };

static const char* kDefaultMatte = "Linear Wipe Left";

////////////////////////////////////////////////////////////////////////////////
// CPU path

class MatteProcessor : public OFX::ImageProcessor {
public:
    explicit MatteProcessor(OFX::ImageEffect& fx) : OFX::ImageProcessor(fx) {}

    MFImg from{}, to{};
    const mf::MatteFrame* matte = nullptr;
    const mf::MatteFrame* matte2 = nullptr;
    float blend = 0.f;
    MFLook look{};
    MFMap map{};
    MFFx fx{};
    int comps = 4;

    void multiThreadProcessImages(OfxRectI win) override
    {
        const MFCpuMatte2 sampler{{matte->px.data(), matte->w, matte->h}, {matte2->px.data(), matte2->w, matte2->h}, blend};
        for (int y = win.y1; y < win.y2; ++y) {
            if (_effect.abort()) return;
            float* d = static_cast<float*>(_dstImg->getPixelAddress(win.x1, y));
            if (!d) continue;
            mf_render_row(y, win.x1, win.x2, d, from, to, comps, sampler, look, map, fx);
        }
    }
};

static MFImg viewOf(const OFX::Image* i)
{
    MFImg m{};
    const OfxRectI b = i->getBounds();
    m.data = static_cast<const float*>(i->getPixelData());
    m.x1 = b.x1; m.y1 = b.y1; m.x2 = b.x2; m.y2 = b.y2;
    m.comps = i->getPixelComponents() == OFX::ePixelComponentRGBA ? 4 : 3;
    m.rowFloats = i->getRowBytes() / (int)sizeof(float);
    return m;
}

////////////////////////////////////////////////////////////////////////////////
// The effect

class MatteFlowEffect : public OFX::ImageEffect {
public:
    explicit MatteFlowEffect(OfxImageEffectHandle h) : OFX::ImageEffect(h)
    {
        _dst = fetchClip(kOfxImageEffectOutputClipName);
        _from = fetchClip(kOfxImageEffectTransitionSourceFromClipName);
        _to = fetchClip(kOfxImageEffectTransitionSourceToClipName);
        _transition = fetchDoubleParam(kOfxImageEffectTransitionParamName);
        _matte = fetchStringParam(kParamMatte);
        _status = fetchStringParam(kParamStatus);
        _softness = fetchDoubleParam(kParamSoftness);
        _invert = fetchBooleanParam(kParamInvert);
        _fit = fetchChoiceParam(kParamFit);
        _flipH = fetchBooleanParam(kParamFlipH);
        _flipV = fetchBooleanParam(kParamFlipV);
        _edgeWidth = fetchDoubleParam(kParamEdgeWidth);
        _edgeColor = fetchRGBParam(kParamEdgeColor);
        _stopMotion = fetchIntParam(kParamStopMotion);
        _grainAmount = fetchDoubleParam(kParamGrainAmount);
        _grainSize = fetchDoubleParam(kParamGrainSize);
        _grainAnimate = fetchBooleanParam(kParamGrainAnimate);
        _turbAmount = fetchDoubleParam(kParamTurbAmount);
        _turbSize = fetchDoubleParam(kParamTurbSize);
        _turbDetail = fetchIntParam(kParamTurbDetail);
        _turbSpeed = fetchDoubleParam(kParamTurbSpeed);
        _heatAmount = fetchDoubleParam(kParamHeatAmount);
        _heatSize = fetchDoubleParam(kParamHeatSize);
        _heatSpeed = fetchDoubleParam(kParamHeatSpeed);
        _heatPicture = fetchDoubleParam(kParamHeatPicture);
        _glitchAmount = fetchDoubleParam(kParamGlitchAmount);
        _glitchBlock = fetchDoubleParam(kParamGlitchBlock);
        _glitchDensity = fetchDoubleParam(kParamGlitchDensity);
        _glitchRate = fetchDoubleParam(kParamGlitchRate);
        _glitchPicture = fetchDoubleParam(kParamGlitchPicture);
        _rgbSplit = fetchDoubleParam(kParamRgbSplit);
        _fxSeed = fetchIntParam(kParamFxSeed);
        _timing = fetchChoiceParam(kParamTiming);
        _trimHolds = fetchBooleanParam(kParamTrimHolds);
        _frameBlend = fetchBooleanParam(kParamFrameBlend);
        _stopAtPeak = fetchBooleanParam(kParamStopAtPeak);
        _useFrom = fetchDoubleParam(kParamUseFrom);
        _useTo = fetchDoubleParam(kParamUseTo);
        _finishClean = fetchBooleanParam(kParamFinishClean);
    }

    bool isIdentity(const OFX::IsIdentityArguments& args, OFX::Clip*& clip, double& time) override
    {
        const double t = progress(args.time, heldTime(args.time));
        if (t <= 0.0) { clip = _from; time = args.time; return true; }
        if (t >= 1.0) { clip = _to; time = args.time; return true; }
        return false;
    }

    void changedParam(const OFX::InstanceChangedArgs& args, const std::string& name) override
    {
        if (name == kParamBrowse) {
            std::string cur;
            _matte->getValue(cur);
            mf::PickResult r = mf::pickMatte(cur);
            if (!r.launched) { sendMessage(OFX::Message::eMessageError, "", r.error); return; }
            if (r.picked && r.matte != cur) _matte->setValue(r.matte);  // triggers the status update below
            else updateStatus();
        } else if (name == kParamMatte || name == kParamTrimHolds || name == kParamStopAtPeak) {
            updateStatus();
        }
    }

    void render(const OFX::RenderArguments& args) override
    {
        std::unique_ptr<OFX::Image> dst(_dst->fetchImage(args.time));
        std::unique_ptr<const OFX::Image> from(_from->fetchImage(args.time));
        std::unique_ptr<const OFX::Image> to(_to->fetchImage(args.time));
        if (!dst || !from || !to) OFX::throwSuiteStatusException(kOfxStatFailed);
        if (dst->getPixelDepth() != OFX::eBitDepthFloat || from->getPixelDepth() != OFX::eBitDepthFloat ||
            to->getPixelDepth() != OFX::eBitDepthFloat ||
            from->getPixelComponents() != dst->getPixelComponents() || to->getPixelComponents() != dst->getPixelComponents())
            OFX::throwSuiteStatusException(kOfxStatErrImageFormat);

        // ---- which matte frame
        std::string id;
        _matte->getValueAtTime(args.time, id);
        const mf::MatteInfo info = mf::resolveMatte(id);
        // Stop motion: everything (progress, animated matte frame, effect animation) steps on held frames.
        const double heldTime = this->heldTime(args.time);
        const double t = progress(args.time, heldTime);
        const bool userInvert = _invert->getValueAtTime(args.time);
        // Animated mattes: Invert plays the matte backwards with black and white swapped, so the
        // transition still starts on clip A. Mattes that run white -> black are flipped automatically.
        mf::SeqPlan plan;
        if (info.found && info.isSeq)
            plan = mf::sequencePlan(info, _trimHolds->getValueAtTime(args.time), _stopAtPeak->getValueAtTime(args.time));
        const bool seqFlip = info.found && info.isSeq && plan.startsWhite;
        std::shared_ptr<const mf::MatteFrame> frame, frame2;
        float blend = 0.f;
        float seqIn = 0.f, seqOut = 0.f;
        if (info.found) {
            size_t idx = 0;
            if (info.isSeq) {
                // Stretch the moving part of the matte over the whole transition: with Trim Holds, still
                // frames padding the start and end are skipped. Frame Blending mixes neighbouring frames
                // when the transition is longer than the matte, instead of repeating frames.
                // Use From / Use To pick a part of that (in % of it), for mattes the automatic rules don't suit.
                double from = _useFrom->getValueAtTime(args.time) / 100.0, to = _useTo->getValueAtTime(args.time) / 100.0;
                from = std::min(1.0, std::max(0.0, from));
                to = std::min(1.0, std::max(0.0, to));
                if (to < from + 0.01) to = std::min(1.0, from + 0.01);
                const double a = plan.first + from * (double)(plan.last - plan.first);
                const double b = plan.first + to * (double)(plan.last - plan.first);
                const double tt = std::min(1.0, std::max(0.0, userInvert ? 1.0 - t : t));
                const double pos = std::min((double)plan.last, a + tt * (b - a));
                const mf::FrameRange fr{plan.first, plan.last};
                // Finish Cleanly: if the part played doesn't start fully on clip A or end fully on clip B
                // (e.g. a glitch flash that never covers the whole frame), fade the rest in at that end.
                if (_finishClean->getValueAtTime(args.time)) {
                    const size_t fa = (size_t)std::lround(a), fb = (size_t)std::min<double>((double)plan.last, std::lround(b));
                    const double ma = mf::frameMean(info.files[fa]), mb = mf::frameMean(info.files[fb]);
                    const bool inv = userInvert != seqFlip;
                    const double m0 = userInvert ? mb : ma, m1 = userInvert ? ma : mb;
                    const double startR = inv ? 1.0 - m0 : m0, endR = inv ? 1.0 - m1 : m1;
                    if (startR > 0.03) seqIn = 0.15f;
                    if (endR < 0.97) seqOut = 0.15f;
                }
                if (_frameBlend->getValueAtTime(args.time)) {
                    idx = (size_t)std::floor(pos);
                    const size_t next = std::min(idx + 1, fr.last);
                    blend = (float)(pos - (double)idx);
                    if (next != idx && blend > 1e-3f) {
                        frame2 = mf::loadFrame(info.files[next]);
                        if (!frame2 || frame2->w <= 0) { frame2.reset(); blend = 0.f; }
                    } else blend = 0.f;
                } else {
                    idx = (size_t)std::lround(pos);
                }
            }
            frame = mf::loadFrame(info.files[idx]);
        }
        if (!frame2) { frame2 = frame; blend = 0.f; }
        const bool isSeq = info.found && info.isSeq && frame;
        if (!frame) frame = mf::fallbackFrame();

        // ---- look
        MFLook look{};
        look.t = (float)t;
        look.soft = std::max(0.001f, (float)_softness->getValueAtTime(args.time));
        look.edge = isSeq ? 0.f : std::max(0.f, (float)_edgeWidth->getValueAtTime(args.time));
        double er, eg, eb;
        _edgeColor->getValueAtTime(args.time, er, eg, eb);
        look.er = (float)er; look.eg = (float)eg; look.eb = (float)eb;
        look.invert = isSeq ? (userInvert != seqFlip ? 1 : 0) : (userInvert ? 1 : 0);
        look.isSeq = isSeq ? 1 : 0;
        look.seqIn = isSeq ? seqIn : 0.f;
        look.seqOut = isSeq ? seqOut : 0.f;

        // ---- where the frame sits, in pixels
        const OfxRectD rod = _dst->getRegionOfDefinition(args.time);
        const double par = _dst->getPixelAspectRatio();
        const double fx1 = rod.x1 * args.renderScale.x / par, fy1 = rod.y1 * args.renderScale.y;
        const double fw = std::max(1.0, (rod.x2 - rod.x1) * args.renderScale.x / par);
        const double fh = std::max(1.0, (rod.y2 - rod.y1) * args.renderScale.y);
        MFMap map{};
        map.fx1 = (float)fx1; map.fy1 = (float)fy1;
        map.invFw = (float)(1.0 / fw); map.invFh = (float)(1.0 / fh);
        map.su = map.sv = 1.f;
        int fit = eFitStretch;
        _fit->getValueAtTime(args.time, fit);
        const double frameAspect = (rod.x2 - rod.x1) / std::max(1e-6, rod.y2 - rod.y1);
        const double matteAspect = (double)frame->w / std::max(1, frame->h);
        if (frame->key != mf::fallbackFrame()->key && fit != eFitStretch) {
            const bool matteWider = matteAspect > frameAspect;
            if (fit == eFitFill) { if (matteWider) map.su = (float)(frameAspect / matteAspect); else map.sv = (float)(matteAspect / frameAspect); }
            else                 { if (matteWider) map.sv = (float)(matteAspect / frameAspect); else map.su = (float)(frameAspect / matteAspect); }
        }
        map.flipH = _flipH->getValueAtTime(args.time) ? 1 : 0;
        map.flipV = _flipV->getValueAtTime(args.time) ? 1 : 0;

        // ---- matte effects
        const MFFx fx = effects(args.time, heldTime, t, (rod.x2 - rod.x1) / par, rod.y2 - rod.y1, args.renderScale.y);
        if (mf::debugEnabled()) try { logTiming(args.time, heldTime, t, id, args.renderScale.x,
#ifdef MF_WITH_CUDA
                                          args.isEnabledCudaRender
#else
                                          false
#endif
        ); } catch (...) {}

        const OfxRectI w = args.renderWindow;

#ifdef MF_WITH_CUDA
        if (args.isEnabledCudaRender) {
            if (dst->getPixelComponents() != OFX::ePixelComponentRGBA) OFX::throwSuiteStatusException(kOfxStatErrImageFormat);
            MFDstImage d;
            d.data = static_cast<float*>(dst->getPixelData());
            d.x1 = dst->getBounds().x1; d.y1 = dst->getBounds().y1;
            d.rowFloats = dst->getRowBytes() / (int)sizeof(float);
            MatteFrameView mv{frame->key.c_str(), frame->w, frame->h, frame->px.data()};
            MatteFrameView mv2{frame2->key.c_str(), frame2->w, frame2->h, frame2->px.data()};
            if (!MatteFlowRenderCuda(args.pCudaStream, mv, mv2, blend, look, map, fx, viewOf(from.get()), viewOf(to.get()), d, w.x1, w.y1, w.x2, w.y2))
                OFX::throwSuiteStatusException(kOfxStatFailed);
            return;
        }
#endif
        MatteProcessor p(*this);
        p.setDstImg(dst.get());
        p.setRenderWindow(w);
        p.from = viewOf(from.get());
        p.to = viewOf(to.get());
        p.fx = fx;
        p.matte = frame.get();
        p.matte2 = frame2.get();
        p.blend = blend;
        p.look = look;
        p.map = map;
        p.comps = dst->getPixelComponents() == OFX::ePixelComponentRGBA ? 4 : 3;
        p.process();
    }

private:
    double heldTime(double time)
    {
        return mf_hold_time(time, std::max(1, _stopMotion->getValueAtTime(time)));
    }

    // Progress 0..1 through the transition. "Fit": from where this frame sits in the transition's own
    // frame range, so the matte always stretches to the transition's length (animated mattes repeat or
    // skip frames to fit). "Resolve": the host's Transition value (follows Resolve's Ease and curve).
    // Fit falls back to Resolve's value if the host doesn't report a usable range.
    double progress(double time, double held)
    {
        int mode = eTimingFit;
        _timing->getValueAtTime(time, mode);
        double t = -1.0;
        if (mode == eTimingFit) t = fitProgress(held);
        if (t < 0.0) t = _transition->getValueAtTime(held);
        return std::min(1.0, std::max(0.0, t));
    }

    // -1 when the host doesn't give a usable range for this frame.
    double fitProgress(double time)
    {
        OfxRangeD r{0, 0};
        try { r = _dst->getFrameRange(); } catch (...) { return -1.0; }
        const double frames = std::floor(r.max - r.min + 0.5) + 1.0;   // the range is inclusive
        if (!(frames >= 2.0 && frames < 1e6) || time < r.min - 0.5 || time > r.max + 0.5) return -1.0;
        // first frame 1/(N+1), last N/(N+1): every frame inside the transition is a real mix
        return (time - r.min + 1.0) / (frames + 1.0);
    }

    void logTiming(double time, double held, double t, const std::string& id, double scale, bool cuda)
    {
        const OfxRangeD rd = _dst->getFrameRange(), rf = _from->getFrameRange(), rt = _to->getFrameRange();
        const unsigned keys = _transition->getNumKeys();
        char buf[640];
        std::snprintf(buf, sizeof buf,
                      "time=%.2f held=%.2f t=%.4f host_t=%.4f fit_t=%.4f dst=[%.1f,%.1f] from=[%.1f,%.1f] to=[%.1f,%.1f] "
                      "effectDuration=%.2f fps=%.3f keys=%u firstKey=%.2f lastKey=%.2f scale=%.3f cuda=%d matte=%s",
                      time, held, t, _transition->getValueAtTime(held), fitProgress(held), rd.min, rd.max, rf.min, rf.max,
                      rt.min, rt.max, getEffectDuration(), getFrameRate(), keys,
                      keys ? _transition->getKeyTime(0) : -1.0, keys ? _transition->getKeyTime((int)keys - 1) : -1.0,
                      scale, cuda ? 1 : 0, id.c_str());
        mf::debugLog(buf);
    }

    // Effect settings in canonical pixels. frameW/frameH: the frame at full resolution.
    MFFx effects(double time, double heldTime, double t, double frameW, double frameH, double renderScale)
    {
        MFFx f{};
        const float W = (float)std::max(1.0, frameW), H = (float)std::max(1.0, frameH);
        f.canonW = W;
        f.canonH = H;
        f.pxScale = (float)renderScale;
        f.time = (float)heldTime;
        f.env = (float)(4.0 * t * (1.0 - t));
        f.seed = mf_hash((unsigned)_fxSeed->getValueAtTime(time) + 0x2545F491u);

        f.grainScatter = (float)_grainAmount->getValueAtTime(time) * 0.04f * H;
        f.grainCell = std::max(1.f, (float)_grainSize->getValueAtTime(time));
        f.grainAnimate = _grainAnimate->getValueAtTime(time) ? 1 : 0;

        f.turbAmp = (float)_turbAmount->getValueAtTime(time) * 0.12f * H;
        f.turbScale = std::max(2.f, (float)_turbSize->getValueAtTime(time) * H);
        f.turbOctaves = std::min(6, std::max(1, _turbDetail->getValueAtTime(time)));
        f.turbSpeed = (float)_turbSpeed->getValueAtTime(time);

        f.heatAmp = (float)_heatAmount->getValueAtTime(time) * 0.08f * H;
        f.heatScale = std::max(2.f, (float)_heatSize->getValueAtTime(time) * H);
        f.heatSpeed = (float)_heatSpeed->getValueAtTime(time);
        f.heatPicture = (float)_heatPicture->getValueAtTime(time);

        f.glitchShift = (float)_glitchAmount->getValueAtTime(time) * 0.25f * W;
        f.glitchBlock = std::max(1.f, (float)_glitchBlock->getValueAtTime(time));
        f.glitchDensity = (float)_glitchDensity->getValueAtTime(time);
        f.glitchRate = (float)_glitchRate->getValueAtTime(time);
        f.glitchPicture = (float)_glitchPicture->getValueAtTime(time);
        f.rgbSplit = f.glitchShift > 0.f ? (float)_rgbSplit->getValueAtTime(time) * 0.02f * W : 0.f;
        return f;
    }

    void updateStatus()
    {
        std::string id;
        _matte->getValue(id);
        mf::MatteInfo info = mf::resolveMatte(id);
        std::string s;
        if (id.empty()) s = "No matte chosen: using a plain left-to-right wipe";
        else if (!info.found) s = "Can't find \"" + id + "\" in the library: using a plain wipe";
        else if (info.isSeq) {
            const mf::SeqPlan plan = mf::sequencePlan(info, _trimHolds->getValue(), _stopAtPeak->getValue());
            s = info.name + ": animated, using frames " + std::to_string(plan.first + 1) + "-" + std::to_string(plan.last + 1) +
                " of " + std::to_string(info.files.size());
            if (plan.roundTrip) s += " (stops at peak)";
        }
        else s = info.name + ": luma wipe";
        _status->setValue(s);
    }

    OFX::Clip *_dst, *_from, *_to;
    OFX::DoubleParam* _transition;
    OFX::StringParam *_matte, *_status;
    OFX::DoubleParam *_softness, *_edgeWidth;
    OFX::BooleanParam *_invert, *_flipH, *_flipV;
    OFX::ChoiceParam* _fit;
    OFX::RGBParam* _edgeColor;
    OFX::IntParam *_stopMotion, *_turbDetail, *_fxSeed;
    OFX::DoubleParam *_grainAmount, *_grainSize, *_turbAmount, *_turbSize, *_turbSpeed;
    OFX::DoubleParam *_heatAmount, *_heatSize, *_heatSpeed, *_heatPicture;
    OFX::DoubleParam *_glitchAmount, *_glitchBlock, *_glitchDensity, *_glitchRate, *_glitchPicture, *_rgbSplit;
    OFX::BooleanParam* _grainAnimate;
    OFX::ChoiceParam* _timing;
    OFX::BooleanParam *_trimHolds, *_frameBlend, *_stopAtPeak, *_finishClean;
    OFX::DoubleParam *_useFrom, *_useTo;
};

////////////////////////////////////////////////////////////////////////////////
// Factory

using namespace OFX;

class MatteFlowFactory : public PluginFactoryHelper<MatteFlowFactory> {
public:
    MatteFlowFactory() : PluginFactoryHelper<MatteFlowFactory>(kPluginIdentifier, kPluginVersionMajor, kPluginVersionMinor) {}

    void describe(ImageEffectDescriptor& desc) override
    {
        desc.setLabels(kPluginName, kPluginName, kPluginName);
        desc.setPluginGrouping(kPluginGrouping);
        desc.setPluginDescription(kPluginDescription);
        desc.addSupportedContext(eContextTransition);
        desc.addSupportedBitDepth(eBitDepthFloat);
        desc.setSingleInstance(false);
        desc.setHostFrameThreading(false);
        desc.setSupportsMultiResolution(false);
        desc.setSupportsTiles(false);
        desc.setTemporalClipAccess(false);
        desc.setRenderTwiceAlways(false);
        desc.setSupportsMultipleClipPARs(false);
        desc.setRenderThreadSafety(eRenderFullySafe);
#ifdef MF_WITH_CUDA
        // Only offer CUDA where it can run (see MatteFlowCudaUsable); otherwise Resolve uses the CPU path.
        if (MatteFlowCudaUsable()) {
            desc.setSupportsCudaRender(true);
            desc.setSupportsCudaStream(true);
        }
#endif
    }

    void describeInContext(ImageEffectDescriptor& desc, ContextEnum) override
    {
        for (const char* name : {kOfxImageEffectTransitionSourceFromClipName, kOfxImageEffectTransitionSourceToClipName}) {
            ClipDescriptor* c = desc.defineClip(name);
            c->addSupportedComponent(ePixelComponentRGBA);
            c->setTemporalClipAccess(false);
            c->setSupportsTiles(false);
        }
        ClipDescriptor* out = desc.defineClip(kOfxImageEffectOutputClipName);
        out->addSupportedComponent(ePixelComponentRGBA);
        out->setSupportsTiles(false);

        // Mandated by the transition context; the host drives it, it isn't shown.
        desc.defineDoubleParam(kOfxImageEffectTransitionParamName);

        PageParamDescriptor* page = desc.definePageParam("Controls");

        StringParamDescriptor* matte = desc.defineStringParam(kParamMatte);
        matte->setLabels("Matte", "Matte", "Matte");
        matte->setHint("Name of a matte in your MatteFlow library. Use Open Matte Browser to pick one with previews.");
        matte->setDefault(kDefaultMatte);
        matte->setStringType(eStringTypeSingleLine);
        matte->setAnimates(false);
        page->addChild(*matte);

        PushButtonParamDescriptor* browse = desc.definePushButtonParam(kParamBrowse);
        browse->setLabels("Open Matte Browser", "Open Matte Browser", "Open Matte Browser");
        browse->setHint("Browse, preview and add mattes, then pick one for this transition.");
        page->addChild(*browse);

        StringParamDescriptor* status = desc.defineStringParam(kParamStatus);
        // Resolve draws label-type strings as text fields, and names unlabelled ones after the param id,
        // so give it a real label and grey it out so it reads as information.
        status->setLabels("Status", "Status", "Status");
        status->setStringType(eStringTypeLabel);
        status->setEnabled(false);
        status->setDefault("Pick a matte with Open Matte Browser");
        status->setEvaluateOnChange(false);
        status->setIsPersistant(false);
        status->setAnimates(false);
        page->addChild(*status);

        DoubleParamDescriptor* soft = desc.defineDoubleParam(kParamSoftness);
        soft->setLabels("Softness", "Softness", "Softness");
        soft->setHint("How soft the edge of a luma wipe is. Animated mattes keep their own edges.");
        soft->setDefault(0.1);
        soft->setRange(0.0, 1.0);
        soft->setDisplayRange(0.0, 0.5);
        soft->setIncrement(0.01);
        page->addChild(*soft);

        BooleanParamDescriptor* invert = desc.defineBooleanParam(kParamInvert);
        invert->setLabels("Invert Matte", "Invert Matte", "Invert Matte");
        invert->setHint("Luma wipes: bright areas go first instead of dark. Animated mattes: plays the matte backwards with black and white swapped.");
        invert->setDefault(false);
        page->addChild(*invert);

        ChoiceParamDescriptor* timing = desc.defineChoiceParam(kParamTiming);
        timing->setLabels("Timing", "Timing", "Timing");
        timing->setHint("Fit to Transition Length: the matte always plays over the whole transition, however long you make it "
                        "(animated mattes repeat or skip frames to fit). Resolve Transition Curve: follows Resolve's own Ease and curve settings.");
        timing->appendOption("Fit to Transition Length");
        timing->appendOption("Resolve Transition Curve");
        timing->setDefault(eTimingFit);
        timing->setAnimates(false);
        page->addChild(*timing);

        BooleanParamDescriptor* trim = desc.defineBooleanParam(kParamTrimHolds);
        trim->setLabels("Trim Holds", "Trim Holds", "Trim Holds");
        trim->setHint("Animated mattes: skip the still frames many matte clips hold at the start and end, so the moving part fills the whole transition.");
        trim->setDefault(true);
        trim->setAnimates(false);
        page->addChild(*trim);

        BooleanParamDescriptor* blendP = desc.defineBooleanParam(kParamFrameBlend);
        blendP->setLabels("Frame Blending", "Frame Blending", "Frame Blending");
        blendP->setHint("Animated mattes: when the transition is longer than the matte, blend between matte frames for smooth slow motion. Off: repeat frames.");
        blendP->setDefault(true);
        blendP->setAnimates(false);
        page->addChild(*blendP);

        BooleanParamDescriptor* peak = desc.defineBooleanParam(kParamStopAtPeak);
        peak->setLabels("Stop at Peak", "Stop at Peak", "Stop at Peak");
        peak->setHint("Animated mattes that go to full and back again (cover-and-reveal overlays) stop at their peak, so the "
                      "transition ends on clip B instead of swinging back to clip A and cutting.");
        peak->setDefault(true);
        peak->setAnimates(false);
        page->addChild(*peak);

        DoubleParamDescriptor* uf = desc.defineDoubleParam(kParamUseFrom);
        uf->setLabels("Use From", "Use From", "Use From");
        uf->setHint("Animated mattes: start this far (%) into the part of the matte that's used. 0 = from the start.");
        uf->setDefault(0); uf->setRange(0, 100); uf->setDisplayRange(0, 100); uf->setIncrement(1);
        uf->setAnimates(false);
        page->addChild(*uf);

        DoubleParamDescriptor* ut = desc.defineDoubleParam(kParamUseTo);
        ut->setLabels("Use To", "Use To", "Use To");
        ut->setHint("Animated mattes: end this far (%) into the part of the matte that's used. 100 = to the end.");
        ut->setDefault(100); ut->setRange(0, 100); ut->setDisplayRange(0, 100); ut->setIncrement(1);
        ut->setAnimates(false);
        page->addChild(*ut);

        BooleanParamDescriptor* fin = desc.defineBooleanParam(kParamFinishClean);
        fin->setLabels("Finish Cleanly", "Finish Cleanly", "Finish Cleanly");
        fin->setHint("Animated mattes that don't start fully on clip A or end fully on clip B (like glitch flashes that never cover "
                     "the whole frame) fade the rest in over the first/last 15% of the transition, instead of cutting.");
        fin->setDefault(true);
        fin->setAnimates(false);
        page->addChild(*fin);

        GroupParamDescriptor* framing = desc.defineGroupParam("framingGroup");
        framing->setLabels("Framing", "Framing", "Framing");
        framing->setOpen(false);
        page->addChild(*framing);

        ChoiceParamDescriptor* fit = desc.defineChoiceParam(kParamFit);
        fit->setLabels("Fit", "Fit", "Fit");
        fit->setHint("How the matte fits the frame when their shapes differ.");
        fit->appendOption("Stretch");
        fit->appendOption("Fill (crop)");
        fit->appendOption("Fit (letterbox)");
        fit->setDefault(eFitStretch);
        fit->setParent(*framing);
        page->addChild(*fit);

        BooleanParamDescriptor* fh = desc.defineBooleanParam(kParamFlipH);
        fh->setLabels("Flip Horizontal", "Flip Horizontal", "Flip Horizontal");
        fh->setDefault(false);
        fh->setParent(*framing);
        page->addChild(*fh);

        BooleanParamDescriptor* fv = desc.defineBooleanParam(kParamFlipV);
        fv->setLabels("Flip Vertical", "Flip Vertical", "Flip Vertical");
        fv->setDefault(false);
        fv->setParent(*framing);
        page->addChild(*fv);

        GroupParamDescriptor* edge = desc.defineGroupParam("edgeGroup");
        edge->setLabels("Edge", "Edge", "Edge");
        edge->setOpen(false);
        page->addChild(*edge);

        DoubleParamDescriptor* ew = desc.defineDoubleParam(kParamEdgeWidth);
        ew->setLabels("Edge Width", "Edge Width", "Edge Width");
        ew->setHint("A coloured band that leads a luma wipe. 0 turns it off.");
        ew->setDefault(0.0);
        ew->setRange(0.0, 0.5);
        ew->setDisplayRange(0.0, 0.2);
        ew->setIncrement(0.005);
        ew->setParent(*edge);
        page->addChild(*ew);

        RGBParamDescriptor* ec = desc.defineRGBParam(kParamEdgeColor);
        ec->setLabels("Edge Colour", "Edge Colour", "Edge Colour");
        ec->setDefault(1.0, 1.0, 1.0);
        ec->setParent(*edge);
        page->addChild(*ec);

        // ---- matte effects: they work on any matte, still or animated
        auto slider = [&](const char* name, const char* label, const char* hint, double def, double lo, double hi,
                          double dlo, double dhi, GroupParamDescriptor* group) {
            DoubleParamDescriptor* d = desc.defineDoubleParam(name);
            d->setLabels(label, label, label);
            d->setHint(hint);
            d->setDefault(def);
            d->setRange(lo, hi);
            d->setDisplayRange(dlo, dhi);
            d->setIncrement((dhi - dlo) / 100.0);
            if (group) d->setParent(*group);
            page->addChild(*d);
            return d;
        };
        auto intSlider = [&](const char* name, const char* label, const char* hint, int def, int lo, int hi,
                             GroupParamDescriptor* group) {
            IntParamDescriptor* d = desc.defineIntParam(name);
            d->setLabels(label, label, label);
            d->setHint(hint);
            d->setDefault(def);
            d->setRange(lo, hi);
            d->setDisplayRange(lo, hi);
            if (group) d->setParent(*group);
            page->addChild(*d);
            return d;
        };
        auto group = [&](const char* name, const char* label) {
            GroupParamDescriptor* g = desc.defineGroupParam(name);
            g->setLabels(label, label, label);
            g->setOpen(false);
            page->addChild(*g);
            return g;
        };

        intSlider(kParamStopMotion, "Stop Motion",
                  "Hold each step of the transition for this many frames, like stop motion. 1 = smooth, 2 = on twos, 3 = on threes. "
                  "The matte, animated mattes and all the effects step together.", 1, 1, 12, nullptr);

        GroupParamDescriptor* grain = group("grainGroup", "Grain");
        slider(kParamGrainAmount, "Grain Amount", "Breaks the edge between the clips into grain. 0 turns it off.", 0, 0, 1, 0, 1, grain);
        slider(kParamGrainSize, "Grain Size", "Size of each grain, in pixels at full resolution.", 2, 1, 32, 1, 12, grain);
        BooleanParamDescriptor* ga = desc.defineBooleanParam(kParamGrainAnimate);
        ga->setLabels("Animate Grain", "Animate Grain", "Animate Grain");
        ga->setHint("New grain every frame. Off: the grain pattern stays put.");
        ga->setDefault(true);
        ga->setParent(*grain);
        page->addChild(*ga);

        GroupParamDescriptor* turb = group("turbGroup", "Turbulence");
        slider(kParamTurbAmount, "Turbulence Amount", "Tears the matte edge with rough fractal displacement. Strongest on hard black and white mattes. 0 turns it off.", 0, 0, 1, 0, 1, turb);
        slider(kParamTurbSize, "Turbulence Size", "Size of the biggest swirls, as a share of the frame height.", 0.12, 0.01, 1, 0.01, 0.5, turb);
        intSlider(kParamTurbDetail, "Turbulence Detail", "Layers of finer and finer roughness.", 4, 1, 6, turb);
        slider(kParamTurbSpeed, "Turbulence Evolve", "How fast the turbulence churns. 0 = frozen.", 0.03, 0, 1, 0, 0.2, turb);

        GroupParamDescriptor* heat = group("heatGroup", "Heat Wave");
        slider(kParamHeatAmount, "Heat Amount", "A smooth rising ripple, like heat haze, on the edge of the matte only. 0 turns it off.", 0, 0, 1, 0, 1, heat);
        slider(kParamHeatSize, "Heat Wave Size", "Size of the ripples, as a share of the frame height.", 0.2, 0.02, 1, 0.02, 0.6, heat);
        slider(kParamHeatSpeed, "Heat Speed", "How fast the ripples rise.", 0.06, 0, 1, 0, 0.3, heat);
        slider(kParamHeatPicture, "Heat on Picture", "Optional: also ripple the clips themselves (the whole frame) during the transition. 0 = only the matte edge ripples.", 0, 0, 1, 0, 1, heat);

        GroupParamDescriptor* glitch = group("glitchGroup", "Glitch");
        slider(kParamGlitchAmount, "Glitch Amount", "Slices of the matte jump sideways, glitching the edge between the clips. 0 turns it off.", 0, 0, 1, 0, 1, glitch);
        slider(kParamGlitchBlock, "Slice Height", "Height of the glitch slices, in pixels at full resolution.", 36, 2, 400, 4, 200, glitch);
        slider(kParamGlitchDensity, "Glitch Density", "Share of slices that jump.", 0.3, 0, 1, 0, 1, glitch);
        slider(kParamGlitchRate, "Glitch Speed", "How often the glitch pattern changes. 1 = every frame.", 0.5, 0, 1, 0, 1, glitch);
        slider(kParamGlitchPicture, "Glitch on Picture", "Optional: also make the clips themselves (the whole frame) jump with the matte. 0 = only the matte glitches.", 0, 0, 1, 0, 1, glitch);
        slider(kParamRgbSplit, "RGB Split", "Optional: split the colour channels in the slices that glitch. 0 = off.", 0, 0, 1, 0, 1, glitch);

        intSlider(kParamFxSeed, "Effects Seed", "Change for a different random pattern of grain, turbulence and glitches.", 0, 0, 999, nullptr);
    }

    ImageEffect* createInstance(OfxImageEffectHandle handle, ContextEnum) override
    {
        return new MatteFlowEffect(handle);
    }
};

void OFX::Plugin::getPluginIDs(PluginFactoryArray& ids)
{
    static MatteFlowFactory p;
    ids.push_back(&p);
}
