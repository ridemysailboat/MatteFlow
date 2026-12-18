// MatteFlow: CUDA render path.
#pragma once
#include "MatteMath.h"

struct MatteFrameView {
    const char* key;               // cache key: same key = same pixels, uploaded once
    int w, h;
    const unsigned short* px;      // host pixels, 16-bit grey, top-down
};

struct MFDstImage {
    float* data;
    int x1, y1;
    int rowFloats;
};

// True when this machine can run the CUDA path: an NVIDIA driver new enough for the CUDA runtime
// the plugin was built with, and a GPU the kernel was compiled for (compute capability 7.5+, i.e.
// RTX 20-series or newer; newer GPUs than the build knows about run via PTX).
// Checked once when Resolve loads the plugin; if false the plugin doesn't offer CUDA and Resolve
// hands it CPU images instead. Set MATTEFLOW_CPU=1 to force the CPU path.
bool MatteFlowCudaUsable();

// Renders the window [wx1,wx2) x [wy1,wy2) on the host's stream.
// Returns false if CUDA reported an error (the caller then reports a render failure).
// from/to/dst are device pointers (RGBA float).
// matte2/blend: frame blending (blend = 0 uses matte only).
bool MatteFlowRenderCuda(void* stream, const MatteFrameView& matte, const MatteFrameView& matte2, float blend,
                         const MFLook& look, const MFMap& map, const MFFx& fx,
                         MFImg from, MFImg to, MFDstImage dst, int wx1, int wy1, int wx2, int wy2);
