#include "BrowserLauncher.h"
#include "MatteStore.h"

#include <cstdio>
#include <ctime>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <sstream>

#ifdef _WIN32
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#else
#include <sys/wait.h>
#include <unistd.h>
#endif

namespace fs = std::filesystem;

namespace mf {

static void appendUtf8(std::string& s, unsigned cp)
{
    if (cp < 0x80) s += (char)cp;
    else if (cp < 0x800) { s += (char)(0xC0 | (cp >> 6)); s += (char)(0x80 | (cp & 0x3F)); }
    else if (cp < 0x10000) { s += (char)(0xE0 | (cp >> 12)); s += (char)(0x80 | ((cp >> 6) & 0x3F)); s += (char)(0x80 | (cp & 0x3F)); }
    else { s += (char)(0xF0 | (cp >> 18)); s += (char)(0x80 | ((cp >> 12) & 0x3F)); s += (char)(0x80 | ((cp >> 6) & 0x3F)); s += (char)(0x80 | (cp & 0x3F)); }
}

bool parseMatteJson(const std::string& j, std::string& out)
{
    size_t k = j.find("\"matte\"");
    if (k == std::string::npos) return false;
    k = j.find(':', k);
    if (k == std::string::npos) return false;
    k = j.find('"', k);
    if (k == std::string::npos) return false;
    out.clear();
    for (size_t i = k + 1; i < j.size(); ++i) {
        char c = j[i];
        if (c == '"') return true;
        if (c != '\\') { out += c; continue; }
        if (++i >= j.size()) return false;
        switch (j[i]) {
        case 'n': out += '\n'; break;
        case 't': out += '\t'; break;
        case 'r': out += '\r'; break;
        case 'b': out += '\b'; break;
        case 'f': out += '\f'; break;
        case 'u': {
            if (i + 4 >= j.size()) return false;
            unsigned cp = (unsigned)std::strtoul(j.substr(i + 1, 4).c_str(), nullptr, 16);
            i += 4;
            if (cp >= 0xD800 && cp <= 0xDBFF && i + 6 < j.size() && j[i + 1] == '\\' && j[i + 2] == 'u') {
                unsigned lo = (unsigned)std::strtoul(j.substr(i + 3, 4).c_str(), nullptr, 16);
                cp = 0x10000 + ((cp - 0xD800) << 10) + (lo - 0xDC00);
                i += 6;
            }
            appendUtf8(out, cp);
            break;
        }
        default: out += j[i];
        }
    }
    return false;
}

static std::string findBrowser()
{
#ifdef _WIN32
    const wchar_t* env = _wgetenv(L"MATTEFLOW_BROWSER");
    if (env && *env) {
        auto s = fs::path(env).u8string();
        return std::string(s.begin(), s.end());
    }
    const char* exe = "MatteFlowBrowser.exe";
#else
    if (const char* env = std::getenv("MATTEFLOW_BROWSER")) return env;
    const char* exe = "MatteFlowBrowser";
#endif
    fs::path dir = fs::u8path(pluginDirectory());
    for (fs::path cand : {dir / "MatteFlowBrowser" / exe, dir / exe, dir.parent_path() / "Resources" / "MatteFlowBrowser" / exe}) {
        std::error_code ec;
        if (fs::is_regular_file(cand, ec)) {
            auto s = cand.u8string();
            return std::string(s.begin(), s.end());
        }
    }
    return {};
}

static std::string readFile(const fs::path& p)
{
    std::ifstream f(p, std::ios::binary);
    std::stringstream ss;
    ss << f.rdbuf();
    return ss.str();
}

#ifdef _WIN32
static std::wstring widen(const std::string& s)
{
    int n = MultiByteToWideChar(CP_UTF8, 0, s.c_str(), -1, nullptr, 0);
    std::wstring w(n > 0 ? n - 1 : 0, L'\0');
    if (n > 1) MultiByteToWideChar(CP_UTF8, 0, s.c_str(), -1, w.data(), n);
    return w;
}

// Quote one argument for CreateProcess (MSVC argv rules).
static std::wstring quoteArg(const std::wstring& a)
{
    std::wstring o = L"\"";
    size_t bs = 0;
    for (wchar_t c : a) {
        if (c == L'\\') { ++bs; continue; }
        if (c == L'"') o.append(bs * 2 + 1, L'\\');
        else o.append(bs, L'\\');
        bs = 0;
        o += c;
    }
    o.append(bs * 2, L'\\');
    return o + L"\"";
}
#endif

PickResult pickMatte(const std::string& current)
{
    PickResult r;
    const std::string exe = findBrowser();
    if (exe.empty()) {
        r.error = "MatteFlow Browser wasn't found next to the plugin. Reinstall MatteFlow.";
        return r;
    }
    std::error_code ec;
    fs::path resultFile = fs::temp_directory_path(ec) / ("matteflow_pick_" + std::to_string(std::rand()) + "_" +
                                                         std::to_string((long long)std::time(nullptr)) + ".json");
    fs::remove(resultFile, ec);
    auto rs = resultFile.u8string();
    std::string resultPath(rs.begin(), rs.end());

#ifdef _WIN32
    std::wstring cmd = quoteArg(widen(exe)) + L" --pick --result " + quoteArg(widen(resultPath));
    if (!current.empty()) cmd += L" --current " + quoteArg(widen(current));
    STARTUPINFOW si = {};
    si.cb = sizeof(si);
    PROCESS_INFORMATION pi = {};
    if (!CreateProcessW(nullptr, cmd.data(), nullptr, nullptr, FALSE, 0, nullptr, nullptr, &si, &pi)) {
        r.error = "Couldn't start MatteFlow Browser (error " + std::to_string(GetLastError()) + ").";
        return r;
    }
    r.launched = true;
    CloseHandle(pi.hThread);
    AllowSetForegroundWindow(pi.dwProcessId);

    // Behave like a modal dialog: disable Resolve's window and keep its message queue moving
    // so it doesn't show "Not Responding" while the browser is open.
    HWND owner = GetActiveWindow();
    if (!owner) owner = GetForegroundWindow();
    DWORD ownerPid = 0;
    if (owner) GetWindowThreadProcessId(owner, &ownerPid);
    if (ownerPid != GetCurrentProcessId()) owner = nullptr;
    if (owner) EnableWindow(owner, FALSE);
    for (;;) {
        DWORD w = MsgWaitForMultipleObjects(1, &pi.hProcess, FALSE, INFINITE, QS_ALLINPUT);
        if (w == WAIT_OBJECT_0) break;
        MSG msg;
        while (PeekMessageW(&msg, nullptr, 0, 0, PM_REMOVE)) {
            if (msg.message == WM_QUIT) { PostQuitMessage((int)msg.wParam); goto done; }
            TranslateMessage(&msg);
            DispatchMessageW(&msg);
        }
    }
done:
    if (owner) { EnableWindow(owner, TRUE); SetForegroundWindow(owner); }
    CloseHandle(pi.hProcess);
#else
    std::string cmd = "'" + exe + "' --pick --result '" + resultPath + "'";
    if (!current.empty()) cmd += " --current '" + current + "'";
    int rc = std::system(cmd.c_str());
    if (rc == -1) { r.error = "Couldn't start MatteFlow Browser."; return r; }
    r.launched = true;
#endif

    if (fs::exists(resultFile, ec)) {
        r.picked = parseMatteJson(readFile(resultFile), r.matte) && !r.matte.empty();
        fs::remove(resultFile, ec);
    }
    return r;
}

} // namespace mf
