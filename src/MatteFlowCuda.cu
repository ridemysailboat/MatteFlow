// MatteFlow CUDA kernel.
//
// Speed notes:
//  * The matte is uploaded once and kept on the GPU as a 16-bit texture (cached by file + date), so
//    playback of a still matte costs zero uploads, and each animated frame is uploaded only the first time.
//  * Sampling goes through the texture unit: free bilinear filtering and edge clamping, any matte size.
//  * One thread per output pixel, everything on Resolve's own stream (no device-wide syncs in the render path).
//  * The per-pixel maths (blend and matte effects) is mf_shade in MatteMath.h, shared with the CPU path.
#include "MatteFlowCuda.h"

#include <cuda_runtime.h>

#include <cstdlib>
#include <list>
#include <mutex>
#include <string>
#include <unordered_map>

namespace {

struct GpuMatte {
    std::string key;
    int device = 0;
    cudaArray_t array = nullptr;
    cudaTextureObject_t tex = 0;
    size_t bytes = 0;
};

class GpuMatteCache {
public:
    // Returns a texture for this matte on the current device, uploading it if needed.
    cudaTextureObject_t get(const MatteFrameView& m, cudaStream_t stream)
    {
        int dev = 0;
        cudaGetDevice(&dev);
        const std::string k = std::to_string(dev) + "|" + m.key;
        std::lock_guard<std::mutex> lk(mutex_);
        auto it = index_.find(k);
        if (it != index_.end()) {
            lru_.splice(lru_.begin(), lru_, it->second);
            return it->second->tex;
        }

        GpuMatte g;
        g.key = k;
        g.device = dev;
        g.bytes = size_t(m.w) * m.h * sizeof(unsigned short);
        evictFor(g.bytes);

        cudaChannelFormatDesc fmt = cudaCreateChannelDesc<unsigned short>();
        if (cudaMallocArray(&g.array, &fmt, m.w, m.h) != cudaSuccess) return 0;
        if (cudaMemcpy2DToArrayAsync(g.array, 0, 0, m.px, m.w * sizeof(unsigned short),
                                     m.w * sizeof(unsigned short), m.h, cudaMemcpyHostToDevice, stream) != cudaSuccess) {
            cudaFreeArray(g.array);
            return 0;
        }
        cudaResourceDesc res = {};
        res.resType = cudaResourceTypeArray;
        res.res.array.array = g.array;
        cudaTextureDesc td = {};
        td.addressMode[0] = cudaAddressModeClamp;
        td.addressMode[1] = cudaAddressModeClamp;
        td.filterMode = cudaFilterModeLinear;
        td.readMode = cudaReadModeNormalizedFloat;  // 0..65535 -> 0..1
        td.normalizedCoords = 1;
        if (cudaCreateTextureObject(&g.tex, &res, &td, nullptr) != cudaSuccess) {
            cudaFreeArray(g.array);
            return 0;
        }
        lru_.push_front(g);
        index_[k] = lru_.begin();
        bytes_ += g.bytes;
        return g.tex;
    }

private:
    void evictFor(size_t incoming)
    {
        bool synced = false;
        while (!lru_.empty() && bytes_ + incoming > budget_) {
            if (!synced) { cudaDeviceSynchronize(); synced = true; }  // nothing in flight may still read it
            GpuMatte& g = lru_.back();
            int cur = 0;
            cudaGetDevice(&cur);
            if (g.device != cur) cudaSetDevice(g.device);
            cudaDestroyTextureObject(g.tex);
            cudaFreeArray(g.array);
            if (g.device != cur) cudaSetDevice(cur);
            bytes_ -= g.bytes;
            index_.erase(g.key);
            lru_.pop_back();
        }
    }

    std::mutex mutex_;
    std::list<GpuMatte> lru_;
    std::unordered_map<std::string, std::list<GpuMatte>::iterator> index_;
    size_t bytes_ = 0;
    const size_t budget_ = size_t(768) << 20;  // 768 MB of VRAM for mattes
};

GpuMatteCache& cache()
{
    static GpuMatteCache c;
    return c;
}

// Matte sampler for mf_shade: the texture unit does the bilinear filtering and edge clamping.
struct GpuMatteSampler {
    cudaTextureObject_t tex, tex2;
    float blend;
    __host__ __device__ float operator()(float u, float v) const
    {
#ifdef __CUDA_ARCH__
        const float a = tex2D<float>(tex, u, v);
        return blend > 0.f ? a + (tex2D<float>(tex2, u, v) - a) * blend : a;
#else
        return 0.f;  // never used on the host
#endif
    }
};

__global__ void MatteFlowKernel(cudaTextureObject_t tex, cudaTextureObject_t tex2, float blend, MFLook look, MFMap map, MFFx fx,
                                MFImg from, MFImg to, MFDstImage dst,
                                int wx1, int wy1, int wx2, int wy2)
{
    const int x = wx1 + blockIdx.x * blockDim.x + threadIdx.x;
    const int y = wy1 + blockIdx.y * blockDim.y + threadIdx.y;
    if (x >= wx2 || y >= wy2) return;

    float o[4];
    mf_shade(x, y, look, map, fx, from, to, GpuMatteSampler{tex, tex2, blend}, 4, o);
    *reinterpret_cast<float4*>(dst.data + (size_t)(y - dst.y1) * dst.rowFloats + (size_t)(x - dst.x1) * 4) =
        make_float4(o[0], o[1], o[2], o[3]);
}

} // namespace

bool MatteFlowCudaUsable()
{
    static const bool usable = [] {
        if (const char* env = std::getenv("MATTEFLOW_CPU"))
            if (*env && *env != '0') return false;
        int driver = 0, runtime = 0;
        if (cudaDriverGetVersion(&driver) != cudaSuccess || driver == 0) return false;   // no NVIDIA driver
        if (cudaRuntimeGetVersion(&runtime) != cudaSuccess || driver < runtime) return false;  // driver too old
        int count = 0;
        if (cudaGetDeviceCount(&count) != cudaSuccess || count == 0) { cudaGetLastError(); return false; }
        for (int d = 0; d < count; ++d) {
            int major = 0, minor = 0;
            cudaDeviceGetAttribute(&major, cudaDevAttrComputeCapabilityMajor, d);
            cudaDeviceGetAttribute(&minor, cudaDevAttrComputeCapabilityMinor, d);
            if (major * 10 + minor >= 75) return true;
        }
        return false;
    }();
    return usable;
}

bool MatteFlowRenderCuda(void* streamPtr, const MatteFrameView& matte, const MatteFrameView& matte2, float blend,
                         const MFLook& look, const MFMap& map, const MFFx& fx,
                         MFImg from, MFImg to, MFDstImage dst, int wx1, int wy1, int wx2, int wy2)
{
    cudaStream_t stream = static_cast<cudaStream_t>(streamPtr);
    cudaTextureObject_t tex = cache().get(matte, stream);
    if (!tex) return false;
    cudaTextureObject_t tex2 = tex;
    if (blend > 0.f) {
        tex2 = cache().get(matte2, stream);
        if (!tex2) return false;
    }
    const dim3 threads(32, 8);
    const dim3 blocks((wx2 - wx1 + threads.x - 1) / threads.x, (wy2 - wy1 + threads.y - 1) / threads.y);
    MatteFlowKernel<<<blocks, threads, 0, stream>>>(tex, tex2, blend, look, map, fx, from, to, dst, wx1, wy1, wx2, wy2);
    return cudaGetLastError() == cudaSuccess;
}
