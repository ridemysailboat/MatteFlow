#include "MatteStore.h"

#include <algorithm>
#include <cmath>
#include <atomic>
#include <cctype>
#include <chrono>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <list>
#include <mutex>
#include <unordered_map>
#include <vector>

#ifdef _WIN32
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include <shlobj.h>
#define STBI_WINDOWS_UTF8
#else
#include <dlfcn.h>
#endif

#define STB_IMAGE_IMPLEMENTATION
#define STBI_ONLY_PNG
#define STBI_ONLY_JPEG
#define STBI_ONLY_BMP
#define STBI_ONLY_TGA
#include "stb_image.h"

namespace fs = std::filesystem;

namespace mf {

// ----------------------------------------------------------------------------- paths

static fs::path u8(const std::string& s) { return fs::u8path(s); }
static std::string str(const fs::path& p) { auto s = p.u8string(); return std::string(s.begin(), s.end()); }

static std::string trim(std::string s)
{
    while (!s.empty() && (s.back() == '\r' || s.back() == '\n' || s.back() == ' ' || s.back() == '\t')) s.pop_back();
    size_t i = 0;
    while (i < s.size() && (s[i] == ' ' || s[i] == '\t')) ++i;
    if (s.size() >= 3 && (unsigned char)s[0] == 0xEF && (unsigned char)s[1] == 0xBB && (unsigned char)s[2] == 0xBF) i = 3; // BOM
    return s.substr(i);
}

#ifdef _WIN32
static std::string wideToUtf8(const wchar_t* w)
{
    if (!w || !*w) return {};
    int n = WideCharToMultiByte(CP_UTF8, 0, w, -1, nullptr, 0, nullptr, nullptr);
    std::string s(n > 0 ? n - 1 : 0, '\0');
    if (n > 1) WideCharToMultiByte(CP_UTF8, 0, w, -1, s.data(), n, nullptr, nullptr);
    return s;
}
static std::string envUtf8(const wchar_t* name) { const wchar_t* v = _wgetenv(name); return v ? wideToUtf8(v) : std::string(); }
#else
static std::string envUtf8(const char* name) { const char* v = std::getenv(name); return v ? v : ""; }
#endif

static std::string configDir()
{
#ifdef _WIN32
    const std::string base = envUtf8(L"APPDATA");
    return base.empty() ? std::string() : str(u8(base) / "MatteFlow");
#else
    const std::string home = envUtf8("HOME");
    return home.empty() ? std::string() : str(u8(home) / ".config" / "MatteFlow");
#endif
}

bool debugEnabled()
{
    static std::atomic<long long> checkedAt{-1000};
    static std::atomic<bool> on{false};
    const long long now = std::chrono::duration_cast<std::chrono::seconds>(std::chrono::steady_clock::now().time_since_epoch()).count();
    if (now - checkedAt.load() >= 2) {  // look for the flag file at most every 2 s
        std::error_code ec;
        const std::string dir = configDir();
        on = !dir.empty() && fs::exists(u8(dir) / "debug.txt", ec);
        checkedAt = now;
    }
    return on;
}

void debugLog(const std::string& line)
{
    static std::mutex m;
    const std::string dir = configDir();
    if (dir.empty()) return;
    std::lock_guard<std::mutex> lk(m);
    std::error_code ec;
    const fs::path p = u8(dir) / "debug.log";
    if (fs::exists(p, ec) && fs::file_size(p, ec) > (2u << 20)) fs::remove(p, ec);
    std::ofstream f(p, std::ios::app);
    f << line << "\n";
}

std::string libraryPath()
{
#ifdef _WIN32
    std::string env = envUtf8(L"MATTEFLOW_LIBRARY");
    std::string cfgDir = envUtf8(L"APPDATA");
    cfgDir = cfgDir.empty() ? std::string() : str(u8(cfgDir) / "MatteFlow");
#else
    std::string env = envUtf8("MATTEFLOW_LIBRARY");
    std::string home = envUtf8("HOME");
    std::string cfgDir = home.empty() ? std::string() : str(u8(home) / ".config" / "MatteFlow");
#endif
    if (!env.empty()) return env;
    if (!cfgDir.empty()) {
        std::ifstream f(u8(cfgDir) / "library.txt");
        std::string line;
        if (f && std::getline(f, line)) {
            line = trim(line);
            if (!line.empty()) return line;
        }
    }
#ifdef _WIN32
    PWSTR docs = nullptr;
    std::string base;
    if (SUCCEEDED(SHGetKnownFolderPath(FOLDERID_Documents, 0, nullptr, &docs))) base = wideToUtf8(docs);
    if (docs) CoTaskMemFree(docs);
    if (base.empty()) base = str(u8(envUtf8(L"USERPROFILE")) / "Documents");
    return str(u8(base) / "MatteFlow" / "Mattes");
#else
    return str(u8(home) / "Documents" / "MatteFlow" / "Mattes");
#endif
}

std::string pluginDirectory()
{
#ifdef _WIN32
    HMODULE mod = nullptr;
    GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT,
                       reinterpret_cast<LPCWSTR>(&pluginDirectory), &mod);
    wchar_t buf[4096];
    DWORD n = GetModuleFileNameW(mod, buf, 4096);
    if (!n) return {};
    return str(fs::path(std::wstring(buf, n)).parent_path());
#else
    Dl_info info;
    if (dladdr(reinterpret_cast<void*>(&pluginDirectory), &info) && info.dli_fname)
        return str(fs::path(info.dli_fname).parent_path());
    return {};
#endif
}

// ----------------------------------------------------------------------------- resolving ids

static bool isMatteImage(const fs::path& p)
{
    std::string e = str(p.extension());
    std::transform(e.begin(), e.end(), e.begin(), [](unsigned char c) { return (char)std::tolower(c); });
    return e == ".png" || e == ".jpg" || e == ".jpeg" || e == ".bmp" || e == ".tga";
}

static long long lastNumber(const std::string& s)
{
    long long v = -1;
    for (size_t i = 0; i < s.size();) {
        if (std::isdigit((unsigned char)s[i])) {
            size_t j = i;
            long long n = 0;
            while (j < s.size() && std::isdigit((unsigned char)s[j]) && j - i < 15) n = n * 10 + (s[j++] - '0');
            while (j < s.size() && std::isdigit((unsigned char)s[j])) ++j;
            v = n; i = j;
        } else ++i;
    }
    return v;
}

// The starter pack that ships inside the installed bundle (PyInstaller data folder of the browser app).
static fs::path bundledStarterDir()
{
    const fs::path dir = u8(pluginDirectory()) / "MatteFlowBrowser";
    for (fs::path cand : {dir / "_internal" / "starter_mattes", dir / "starter_mattes"}) {
        std::error_code ec;
        if (fs::is_directory(cand, ec)) return cand;
    }
    return {};
}

static MatteInfo resolveUncached(const std::string& id)
{
    MatteInfo info;
    info.id = id;
    if (id.empty()) return info;
    std::error_code ec;
    fs::path p = u8(id);
    if (!p.is_absolute()) {
        const fs::path rel = p;
        p = u8(libraryPath()) / rel;
        // Not in the library yet (fresh install, browser never opened): use the bundled starter copy.
        if (!fs::exists(p, ec)) {
            const fs::path starter = bundledStarterDir();
            if (!starter.empty() && fs::exists(starter / rel, ec)) p = starter / rel;
        }
    }
    info.name = str(p.stem());
    if (fs::is_regular_file(p, ec)) {
        if (isMatteImage(p)) { info.found = true; info.files.push_back(str(p)); }
        return info;
    }
    if (!fs::is_directory(p, ec)) return info;
    info.name = str(p.filename());
    for (const char* n : {"matte.png", "matte.jpg", "matte.jpeg", "matte.bmp", "matte.tga"}) {
        if (fs::is_regular_file(p / n, ec)) { info.found = true; info.files.push_back(str(p / n)); return info; }
    }
    fs::path dir = fs::is_directory(p / "frames", ec) ? p / "frames" : p;
    std::vector<fs::path> frames;
    for (auto& e : fs::directory_iterator(dir, ec))
        if (e.is_regular_file(ec) && isMatteImage(e.path())) frames.push_back(e.path());
    std::sort(frames.begin(), frames.end(), [](const fs::path& a, const fs::path& b) {
        long long na = lastNumber(str(a.stem())), nb = lastNumber(str(b.stem()));
        return na != nb ? na < nb : a.filename() < b.filename();
    });
    for (auto& f : frames) info.files.push_back(str(f));
    info.found = !info.files.empty();
    info.isSeq = info.files.size() > 1;
    return info;
}

MatteInfo resolveMatte(const std::string& id)
{
    using clock = std::chrono::steady_clock;
    struct Entry { MatteInfo info; clock::time_point when; };
    static std::mutex m;
    static std::unordered_map<std::string, Entry> cache;
    {
        std::lock_guard<std::mutex> lk(m);
        auto it = cache.find(id);
        if (it != cache.end() && clock::now() - it->second.when < std::chrono::seconds(2)) return it->second.info;
    }
    MatteInfo info = resolveUncached(id);
    std::lock_guard<std::mutex> lk(m);
    if (cache.size() > 256) cache.clear();
    cache[id] = {info, clock::now()};
    return info;
}

// ----------------------------------------------------------------------------- decoding + cache

static std::shared_ptr<MatteFrame> decode(const std::string& path, const std::string& key)
{
    int w = 0, h = 0, n = 0;
    stbi_us* data = stbi_load_16(path.c_str(), &w, &h, &n, 0);
    if (!data) return nullptr;
    auto f = std::make_shared<MatteFrame>();
    f->key = key;
    f->w = w;
    f->h = h;
    f->px.resize((size_t)w * h);
    const size_t count = (size_t)w * h;
    // Use the alpha channel when it actually varies (overlay-style matte), otherwise luminance.
    bool useAlpha = false;
    if (n == 2 || n == 4) {
        stbi_us lo = 65535, hi = 0;
        for (size_t i = 0; i < count; ++i) { stbi_us a = data[i * n + n - 1]; lo = std::min(lo, a); hi = std::max(hi, a); }
        useAlpha = lo < 64000 && (hi - lo) > 3000;
    }
    for (size_t i = 0; i < count; ++i) {
        const stbi_us* p = data + i * n;
        if (useAlpha) f->px[i] = p[n - 1];
        else if (n >= 3) f->px[i] = (uint16_t)std::min(65535.f, 0.2126f * p[0] + 0.7152f * p[1] + 0.0722f * p[2] + 0.5f);
        else f->px[i] = p[0];
    }
    stbi_image_free(data);
    return f;
}

std::shared_ptr<const MatteFrame> loadFrame(const std::string& path)
{
    static std::mutex m;
    static std::list<std::shared_ptr<const MatteFrame>> lru;  // front = most recent
    static std::unordered_map<std::string, std::list<std::shared_ptr<const MatteFrame>>::iterator> index;
    static size_t bytes = 0;
    const size_t budget = size_t(1) << 30;

    std::error_code ec;
    auto mt = fs::last_write_time(u8(path), ec);
    std::string key = path + "@" + std::to_string(ec ? 0 : (long long)mt.time_since_epoch().count());
    {
        std::lock_guard<std::mutex> lk(m);
        auto it = index.find(key);
        if (it != index.end()) {
            lru.splice(lru.begin(), lru, it->second);
            return *it->second;
        }
    }
    auto f = decode(path, key);  // decode outside the lock so threads don't queue up
    if (!f) return nullptr;
    std::lock_guard<std::mutex> lk(m);
    auto it = index.find(key);
    if (it != index.end()) return *it->second;
    lru.push_front(f);
    index[key] = lru.begin();
    bytes += f->px.size() * 2;
    while (bytes > budget && lru.size() > 1) {
        auto& last = lru.back();
        bytes -= last->px.size() * 2;
        index.erase(last->key);
        lru.pop_back();
    }
    return f;
}

static double meanOf(const std::shared_ptr<const MatteFrame>& f)
{
    if (!f || f->px.empty()) return 0.0;
    double s = 0;
    for (uint16_t v : f->px) s += v;
    return s / (65535.0 * f->px.size());
}

bool sequenceStartsWhite(const MatteInfo& info)
{
    if (!info.found || !info.isSeq) return false;
    static std::mutex m;
    static std::unordered_map<std::string, bool> known;
    auto first = loadFrame(info.files.front());
    auto last = loadFrame(info.files.back());
    if (!first || !last) return false;
    const std::string key = first->key + "|" + last->key;
    {
        std::lock_guard<std::mutex> lk(m);
        auto it = known.find(key);
        if (it != known.end()) return it->second;
    }
    const bool white = meanOf(first) > meanOf(last) + 0.05;
    std::lock_guard<std::mutex> lk(m);
    known[key] = white;
    return white;
}

static unsigned long long fileHash(const std::string& path)
{
    std::ifstream f(u8(path), std::ios::binary);
    if (!f) return 0;
    unsigned long long h = 1469598103934665603ull;   // FNV-1a
    char buf[1 << 16];
    while (f) {
        f.read(buf, sizeof buf);
        const std::streamsize n = f.gcount();
        for (std::streamsize i = 0; i < n; ++i) { h ^= (unsigned char)buf[i]; h *= 1099511628211ull; }
    }
    return h;
}

FrameRange activeFrames(const MatteInfo& info)
{
    FrameRange r;
    if (!info.found || info.files.empty()) return r;
    r.last = info.files.size() - 1;
    if (info.files.size() < 3) return r;

    static std::mutex m;
    static std::unordered_map<std::string, FrameRange> known;
    std::error_code ec;
    const auto t0 = fs::last_write_time(u8(info.files.front()), ec);
    const auto t1 = fs::last_write_time(u8(info.files.back()), ec);
    const std::string key = info.files.front() + "|" + std::to_string(info.files.size()) + "|" +
                            std::to_string((long long)t0.time_since_epoch().count()) + "|" +
                            std::to_string((long long)t1.time_since_epoch().count());
    {
        std::lock_guard<std::mutex> lk(m);
        auto it = known.find(key);
        if (it != known.end()) return it->second;
    }
    // Compare sizes first (cheap), then contents, from each end inwards.
    const size_t n = info.files.size();
    auto sizeOf = [&](size_t i) { std::error_code e; return fs::file_size(u8(info.files[i]), e); };
    const auto s0 = sizeOf(0), sN = sizeOf(n - 1);
    unsigned long long h0 = 0, hN = 0;
    size_t first = 0;
    for (size_t i = 1; i < n; ++i) {
        if (sizeOf(i) != s0) break;
        if (!h0) h0 = fileHash(info.files[0]);
        if (fileHash(info.files[i]) != h0) break;
        first = i;                       // frame i is the same as frame 0
    }
    size_t last = n - 1;
    for (size_t i = n - 1; i-- > first;) {
        if (sizeOf(i) != sN) break;
        if (!hN) hN = fileHash(info.files[n - 1]);
        if (fileHash(info.files[i]) != hN) break;
        last = i;                        // frame i is the same as the final frame
    }
    if (last <= first) { r.first = 0; r.last = n - 1; }   // a still "animation": use it all
    else { r.first = first; r.last = last; }
    std::lock_guard<std::mutex> lk(m);
    if (known.size() > 512) known.clear();
    known[key] = r;
    return r;
}

// Mean of a frame, from a sparse sample of its pixels (cached per file).
double frameMean(const std::string& path)
{
    static std::mutex m;
    static std::unordered_map<std::string, double> known;
    std::error_code ec;
    const auto mt = fs::last_write_time(u8(path), ec);
    const std::string key = path + "@" + std::to_string(ec ? 0 : (long long)mt.time_since_epoch().count());
    {
        std::lock_guard<std::mutex> lk(m);
        auto it = known.find(key);
        if (it != known.end()) return it->second;
    }
    auto f = loadFrame(path);
    double s = 0;
    size_t n = 0;
    if (f) for (size_t i = 0; i < f->px.size(); i += 13) { s += f->px[i]; ++n; }
    const double mean = n ? s / (65535.0 * n) : 0.0;
    std::lock_guard<std::mutex> lk(m);
    if (known.size() > 20000) known.clear();
    known[key] = mean;
    return mean;
}

SeqPlan sequencePlan(const MatteInfo& info, bool trimHolds, bool stopAtPeak)
{
    SeqPlan p;
    if (!info.found || info.files.empty()) return p;
    const FrameRange fr = trimHolds ? activeFrames(info) : FrameRange{0, info.files.size() - 1};
    p.first = fr.first;
    p.last = p.fullLast = fr.last;
    if (!info.isSeq || p.last <= p.first) return p;

    static std::mutex m;
    static std::unordered_map<std::string, SeqPlan> known;
    std::error_code ec;
    const auto t0 = fs::last_write_time(u8(info.files.front()), ec);
    const std::string key = info.files.front() + "|" + std::to_string(info.files.size()) + "|" +
                            std::to_string((long long)t0.time_since_epoch().count()) + "|" +
                            (trimHolds ? "t" : "-") + (stopAtPeak ? "p" : "-");
    {
        std::lock_guard<std::mutex> lk(m);
        auto it = known.find(key);
        if (it != known.end()) return it->second;
    }

    const double a = frameMean(info.files[p.first]);
    const double b = frameMean(info.files[p.last]);
    if (stopAtPeak) {
        // Look at (up to) ~48 frames across the range for the frame furthest from where it started,
        // then refine frame by frame only near the peak.
        const size_t span = p.last - p.first;
        const size_t step = std::max<size_t>(1, span / 48);
        double dev = 0;
        size_t peak = p.first;
        std::vector<std::pair<size_t, double>> samples;
        for (size_t i = p.first; i <= p.last; i += step) {
            const double d = std::fabs(frameMean(info.files[i]) - a);
            samples.emplace_back(i, d);
            if (d > dev) { dev = d; peak = i; }
        }
        // A round trip: swings a long way, then comes most of the way back to where it started.
        if (dev > 0.35 && std::fabs(b - a) < dev * 0.4 && peak < p.last) {
            // stop at the first frame that gets (almost) all the way there
            size_t stop = peak, prev = p.first;
            for (auto& s : samples) {
                if (s.second >= dev * 0.97) { stop = s.first; break; }
                prev = s.first;
            }
            for (size_t i = prev + 1; i < stop; ++i)   // refine between samples
                if (std::fabs(frameMean(info.files[i]) - a) >= dev * 0.97) { stop = i; break; }
            if (stop > p.first) { p.roundTrip = true; p.last = stop; }
        }
    }
    p.startsWhite = frameMean(info.files[p.first]) > frameMean(info.files[p.last]) + 0.05;

    std::lock_guard<std::mutex> lk(m);
    if (known.size() > 512) known.clear();
    known[key] = p;
    return p;
}

std::shared_ptr<const MatteFrame> fallbackFrame()
{
    static std::shared_ptr<const MatteFrame> f = [] {
        auto g = std::make_shared<MatteFrame>();
        g->key = "builtin:linear";
        g->w = 1024;
        g->h = 2;
        g->px.resize(2048);
        for (int y = 0; y < 2; ++y)
            for (int x = 0; x < 1024; ++x) g->px[y * 1024 + x] = (uint16_t)((x * 65535) / 1023);
        return g;
    }();
    return f;
}

} // namespace mf
