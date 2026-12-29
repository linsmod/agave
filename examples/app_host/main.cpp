/*
 * agave_app - generic application runtime host (Electron-style app shell).
 *
 * Usage: agave_app.exe [appDir]
 *
 * With no appDir argument the host looks for an app next to itself / in the
 * current directory at resource\app, resources\app, then app (package.json
 * must exist).
 * The host owns:
 *   - the native frameless window + one AgaveWebView child control
 *   - a DOM-less Ant engine (the App Realm) running the app's main entry
 *   - the preload injection point (view_bridge.js + app preload.js)
 *   - the tiny Electron-compatible host surface used by the app's main.js:
 *     window lifecycle, ipcMain <-> ipcRenderer transport, clipboard, shell,
 *     file icons and app metadata.
 *
 * All UI state and both JS engines live on the UI thread. The view's engine
 * runs on its own renderer thread inside libagave; callbacks are delivered back
 * to this thread by the control, and view evals are queued/thread-safe.
 */

#define NOMINMAX
#include <windows.h>
#include <wincrypt.h>
#include <bcrypt.h>
#include <tlhelp32.h>
#include <objidl.h>
#include <gdiplus.h>
#include <shlobj.h>
#include <shobjidl.h>
#include <shellapi.h>
#include <shlwapi.h>
#include <psapi.h>

#include <algorithm>
#include <atomic>
#include <cstdarg>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <deque>
#include <list>
#include <memory>
#include <mutex>
#include <string>
#include <thread>
#include <unordered_map>
#include <vector>

#include "agave_webview.h"
#include "AntBridge.h"
#include "app_json.h"
#include "app_manifest.h"

using namespace Gdiplus;

/* Must match IDI_AGAVE_APP in examples/app_host/agave_app.rc. */
#define IDI_AGAVE_APP 101

/* ------------------------------------------------------------------------- */
/* logging                                                                   */
/* ------------------------------------------------------------------------- */

static FILE* g_logFile = NULL;
static bool g_debugConsole = false;
static std::string g_earlyLogBuffer;

static void setupDebugConsole()
{
    bool attached = AttachConsole(ATTACH_PARENT_PROCESS) != FALSE;

    if (!attached)
        attached = AllocConsole() != FALSE;

    if (!attached)
        return;

    SetConsoleOutputCP(CP_UTF8);
    SetConsoleCP(CP_UTF8);
    freopen("CONOUT$", "w", stdout);
    freopen("CONOUT$", "w", stderr);
    freopen("CONIN$", "r", stdin);
    g_debugConsole = true;
}

static void appLog(const char* fmt, ...)
{
    SYSTEMTIME st;
    char message[4096];
    char line[4600];
    va_list ap;

    va_start(ap, fmt);
    _vsnprintf(message, sizeof(message) - 1, fmt, ap);
    va_end(ap);
    message[sizeof(message) - 1] = 0;

    GetLocalTime(&st);
    _snprintf(line, sizeof(line) - 1, "%02d:%02d:%02d.%03d %s\n",
              st.wHour, st.wMinute, st.wSecond, st.wMilliseconds, message);
    line[sizeof(line) - 1] = 0;

    OutputDebugStringA(line);

    if (g_debugConsole) {
        fputs(line, stderr);
        fflush(stderr);
    }

    if (g_logFile) {
        fputs(line, g_logFile);
        fflush(g_logFile);
    } else if (g_earlyLogBuffer.size() < 131072) {
        g_earlyLogBuffer.append(line);
    }
}

/* ------------------------------------------------------------------------- */
/* UTF-8 / UTF-16 and file helpers                                           */
/* ------------------------------------------------------------------------- */

static std::wstring utf8ToWide(const std::string& s)
{
    if (s.empty())
        return std::wstring();

    int n = MultiByteToWideChar(CP_UTF8, 0, s.data(), (int)s.size(), NULL, 0);

    if (n <= 0)
        return std::wstring();

    std::wstring w((size_t)n, L'\0');
    MultiByteToWideChar(CP_UTF8, 0, s.data(), (int)s.size(), &w[0], n);
    return w;
}

static std::string wideToUtf8(const std::wstring& w)
{
    if (w.empty())
        return std::string();

    int n = WideCharToMultiByte(CP_UTF8, 0, w.data(), (int)w.size(), NULL, 0, NULL, NULL);

    if (n <= 0)
        return std::string();

    std::string s((size_t)n, '\0');
    WideCharToMultiByte(CP_UTF8, 0, w.data(), (int)w.size(), &s[0], n, NULL, NULL);
    return s;
}

static bool readFileWide(const std::wstring& path, std::string* out)
{
    FILE* f = _wfopen(path.c_str(), L"rb");

    if (!f)
        return false;

    fseek(f, 0, SEEK_END);
    long size = ftell(f);
    fseek(f, 0, SEEK_SET);

    if (size < 0) {
        fclose(f);
        return false;
    }

    out->assign((size_t)size, '\0');

    if (size > 0) {
        size_t got = fread(&(*out)[0], 1, (size_t)size, f);

        out->resize(got);
    }

    fclose(f);
    return true;
}

static bool readFileAnsi(const std::string& path, std::string* out)
{
    return readFileWide(utf8ToWide(path), out);
}

static bool writeFileWide(const std::wstring& path, const std::string& data)
{
    HANDLE h = CreateFileW(path.c_str(), GENERIC_WRITE, FILE_SHARE_READ, NULL,
                           CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, NULL);

    if (h == INVALID_HANDLE_VALUE)
        return false;

    size_t off = 0;
    bool ok = true;

    while (off < data.size()) {
        size_t remain = data.size() - off;
        DWORD chunk = (DWORD)(remain > (1u << 20) ? (1u << 20) : remain);
        DWORD written = 0;

        if (!WriteFile(h, data.data() + off, chunk, &written, NULL) || written == 0) {
            ok = false;
            break;
        }

        off += written;
    }

    CloseHandle(h);
    return ok && off == data.size();
}

static std::string joinPath(const std::string& a, const std::string& b)
{
    if (a.empty())
        return b;
    if (b.empty())
        return a;

    char last = a[a.size() - 1];

    if (last == '\\' || last == '/')
        return a + b;

    return a + "\\" + b;
}

static std::string normalizeSlashes(std::string s)
{
    for (size_t i = 0; i < s.size(); ++i) {
        if (s[i] == '\\')
            s[i] = '/';
    }
    return s;
}

static std::string fileUrlFromPath(const std::string& utf8Path)
{
    std::string p = normalizeSlashes(utf8Path);
    std::string url = "file:///";
    static const char* hex = "0123456789ABCDEF";

    for (size_t i = 0; i < p.size(); ++i) {
        unsigned char c = (unsigned char)p[i];
        bool keep = (c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z') ||
                    (c >= '0' && c <= '9') || c == '-' || c == '_' ||
                    c == '.' || c == '~' || c == '/' || c == ':';

        if (keep) {
            url.push_back((char)c);
        } else {
            url.push_back('%');
            url.push_back(hex[(c >> 4) & 15]);
            url.push_back(hex[c & 15]);
        }
    }

    return url;
}

static std::string canonicalPathLower(const std::string& utf8Path)
{
    std::wstring w = utf8ToWide(utf8Path);
    if (w.empty())
        return std::string();
    wchar_t buf[MAX_PATH * 4];
    DWORD n = GetFullPathNameW(w.c_str(), MAX_PATH * 4, buf, NULL);
    if (n == 0 || n >= MAX_PATH * 4)
        return std::string();
    std::wstring full(buf, n);
    for (size_t i = 0; i < full.size(); ++i) {
        if (full[i] == L'/')
            full[i] = L'\\';
        if (full[i] >= L'A' && full[i] <= L'Z')
            full[i] = (wchar_t)(full[i] - L'A' + L'a');
    }
    while (full.size() > 3 && full.back() == L'\\')
        full.pop_back();
    return normalizeSlashes(wideToUtf8(full));
}

static std::string percentDecode(const std::string& s)
{
    std::string out;
    out.reserve(s.size());
    for (size_t i = 0; i < s.size(); ++i) {
        if (s[i] == '%' && i + 2 < s.size()) {
            char a = s[i + 1], b = s[i + 2];
            int hi = (a >= '0' && a <= '9') ? a - '0'
                   : (a >= 'a' && a <= 'f') ? a - 'a' + 10
                   : (a >= 'A' && a <= 'F') ? a - 'A' + 10 : -1;
            int lo = (b >= '0' && b <= '9') ? b - '0'
                   : (b >= 'a' && b <= 'f') ? b - 'a' + 10
                   : (b >= 'A' && b <= 'F') ? b - 'A' + 10 : -1;
            if (hi >= 0 && lo >= 0) {
                out.push_back((char)((hi << 4) | lo));
                i += 2;
                continue;
            }
        }
        out.push_back(s[i]);
    }
    return out;
}

/* New-style navigation boundary: only the app's own resource root (file:///
 * under appDir) plus about:blank may load in a top-level app view. */
static bool isUrlInsideAppRoot(const char* url, const std::string& rootDir)
{
    if (!url || !url[0])
        return false;
    std::string u(url);
    if (u == "about:blank")
        return true;
    if (u.compare(0, 8, "file:///") != 0)
        return false;
    std::string p = percentDecode(u.substr(8));
    for (size_t i = 0; i < p.size(); ++i) {
        if (p[i] == '/')
            p[i] = '\\';
    }
    std::string target = canonicalPathLower(p);
    std::string root = canonicalPathLower(rootDir);
    if (target.empty() || root.empty())
        return false;
    if (target == root)
        return true;
    if (target.size() > root.size() + 1 &&
        target.compare(0, root.size(), root) == 0 &&
        (target[root.size()] == '/' || target[root.size()] == '\\'))
        return true;
    return false;
}

/* ------------------------------------------------------------------------- */
/* minimal JSON helpers (only for host<->shim control payloads)              */
/* ------------------------------------------------------------------------- */

static void appendJsonEscaped(std::string* out, const std::string& s)
{
    static const char* hex = "0123456789abcdef";

    out->push_back('"');

    for (size_t i = 0; i < s.size(); ++i) {
        unsigned char c = (unsigned char)s[i];

        switch (c) {
        case '\\': out->append("\\\\"); break;
        case '"': out->append("\\\""); break;
        case '\b': out->append("\\b"); break;
        case '\f': out->append("\\f"); break;
        case '\n': out->append("\\n"); break;
        case '\r': out->append("\\r"); break;
        case '\t': out->append("\\t"); break;
        default:
            if (c < 0x20) {
                out->append("\\u00");
                out->push_back(hex[(c >> 4) & 15]);
                out->push_back(hex[c & 15]);
            } else if (c == 0xE2 && i + 2 < s.size() &&
                       (unsigned char)s[i + 1] == 0x80 &&
                       ((unsigned char)s[i + 2] == 0xA8 || (unsigned char)s[i + 2] == 0xA9)) {
                out->append((unsigned char)s[i + 2] == 0xA8 ? "\\u2028" : "\\u2029");
                i += 2;
            } else {
                out->push_back((char)c);
            }
            break;
        }
    }

    out->push_back('"');
}

static std::string jsQuote(const std::string& s)
{
    std::string out;
    appendJsonEscaped(&out, s);
    return out;
}

static size_t findJsonKey(const std::string& json, const char* key, size_t from = 0)
{
    std::string pat = "\"";
    pat += key;
    pat += "\"";

    size_t pos = json.find(pat, from);

    if (pos == std::string::npos)
        return pos;

    size_t colon = json.find(':', pos + pat.size());

    if (colon == std::string::npos)
        return std::string::npos;

    size_t i = colon + 1;

    while (i < json.size() && (json[i] == ' ' || json[i] == '\t' || json[i] == '\r' || json[i] == '\n'))
        ++i;

    return i;
}

static int hexDigit(char c)
{
    if (c >= '0' && c <= '9') return c - '0';
    if (c >= 'a' && c <= 'f') return c - 'a' + 10;
    if (c >= 'A' && c <= 'F') return c - 'A' + 10;
    return -1;
}

static void appendUtf8Codepoint(std::string* out, unsigned cp)
{
    if (cp <= 0x7F) {
        out->push_back((char)cp);
    } else if (cp <= 0x7FF) {
        out->push_back((char)(0xC0 | (cp >> 6)));
        out->push_back((char)(0x80 | (cp & 0x3F)));
    } else if (cp <= 0xFFFF) {
        out->push_back((char)(0xE0 | (cp >> 12)));
        out->push_back((char)(0x80 | ((cp >> 6) & 0x3F)));
        out->push_back((char)(0x80 | (cp & 0x3F)));
    } else {
        out->push_back((char)(0xF0 | (cp >> 18)));
        out->push_back((char)(0x80 | ((cp >> 12) & 0x3F)));
        out->push_back((char)(0x80 | ((cp >> 6) & 0x3F)));
        out->push_back((char)(0x80 | (cp & 0x3F)));
    }
}

static bool parseJsonStringAt(const std::string& json, size_t i, std::string* out)
{
    if (i >= json.size() || json[i] != '"')
        return false;

    ++i;
    std::string s;

    while (i < json.size()) {
        char c = json[i++];

        if (c == '"') {
            *out = s;
            return true;
        }

        if (c != '\\') {
            s.push_back(c);
            continue;
        }

        if (i >= json.size())
            return false;

        char e = json[i++];

        switch (e) {
        case '"': s.push_back('"'); break;
        case '\\': s.push_back('\\'); break;
        case '/': s.push_back('/'); break;
        case 'b': s.push_back('\b'); break;
        case 'f': s.push_back('\f'); break;
        case 'n': s.push_back('\n'); break;
        case 'r': s.push_back('\r'); break;
        case 't': s.push_back('\t'); break;
        case 'u': {
            if (i + 4 > json.size())
                return false;

            unsigned cp = 0;

            for (int k = 0; k < 4; ++k) {
                int d = hexDigit(json[i + k]);

                if (d < 0)
                    return false;
                cp = (cp << 4) | (unsigned)d;
            }

            i += 4;

            if (cp >= 0xD800 && cp <= 0xDBFF && i + 6 <= json.size() &&
                json[i] == '\\' && json[i + 1] == 'u') {
                unsigned lo = 0;
                bool ok = true;

                for (int k = 0; k < 4; ++k) {
                    int d = hexDigit(json[i + 2 + k]);

                    if (d < 0) {
                        ok = false;
                        break;
                    }
                    lo = (lo << 4) | (unsigned)d;
                }

                if (ok && lo >= 0xDC00 && lo <= 0xDFFF) {
                    cp = 0x10000 + ((cp - 0xD800) << 10) + (lo - 0xDC00);
                    i += 6;
                }
            }

            appendUtf8Codepoint(&s, cp);
            break;
        }
        default:
            s.push_back(e);
            break;
        }
    }

    return false;
}

static bool jsonString(const std::string& json, const char* key, std::string* out)
{
    size_t i = findJsonKey(json, key);

    if (i == std::string::npos || i >= json.size())
        return false;

    return parseJsonStringAt(json, i, out);
}

static bool jsonNumber(const std::string& json, const char* key, double* out)
{
    size_t i = findJsonKey(json, key);

    if (i == std::string::npos || i >= json.size())
        return false;

    const char* p = json.c_str() + i;
    char* end = NULL;
    double v = strtod(p, &end);

    if (end == p)
        return false;

    *out = v;
    return true;
}

static bool jsonBool(const std::string& json, const char* key, bool* out)
{
    size_t i = findJsonKey(json, key);

    if (i == std::string::npos)
        return false;

    if (json.compare(i, 4, "true") == 0) {
        *out = true;
        return true;
    }

    if (json.compare(i, 5, "false") == 0) {
        *out = false;
        return true;
    }

    return false;
}

/* ------------------------------------------------------------------------- */
/* base64 + file icon cache (400 entries, LRU)                               */
/* ------------------------------------------------------------------------- */

static std::string base64Encode(const unsigned char* data, size_t len)
{
    static const char* tab = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";
    std::string out;

    out.reserve(((len + 2) / 3) * 4);

    for (size_t i = 0; i < len; i += 3) {
        unsigned v = (unsigned)data[i] << 16;
        int have = 1;

        if (i + 1 < len) {
            v |= (unsigned)data[i + 1] << 8;
            ++have;
        }
        if (i + 2 < len) {
            v |= (unsigned)data[i + 2];
            ++have;
        }

        out.push_back(tab[(v >> 18) & 63]);
        out.push_back(tab[(v >> 12) & 63]);
        out.push_back(have >= 2 ? tab[(v >> 6) & 63] : '=');
        out.push_back(have >= 3 ? tab[v & 63] : '=');
    }

    return out;
}

static bool base64Decode(const std::string& in, std::string* out)
{
    static signed char table[256];
    static bool ready = false;

    if (!ready) {
        memset(table, -1, sizeof(table));
        const char* tab = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";
        for (int i = 0; i < 64; ++i)
            table[(unsigned char)tab[i]] = (signed char)i;
        ready = true;
    }

    out->clear();
    int val = 0, bits = 0;

    for (unsigned char c : in) {
        if (c == '=')
            break;
        if (c == ' ' || c == '\r' || c == '\n' || c == '\t')
            continue;
        signed char d = table[c];
        if (d < 0)
            return false;
        val = (val << 6) | d;
        bits += 6;
        if (bits >= 8) {
            bits -= 8;
            out->push_back((char)((val >> bits) & 0xFF));
        }
    }
    return true;
}

/* ------------------------------------------------------------------------- */
/* safeStorage (Electron-compatible, Windows DPAPI current-user scope)       */
/* ------------------------------------------------------------------------- */

static const char* kSafeStorageEntropy = "agave.app_host.safeStorage.v1";

static bool dpapiProtect(const std::string& plain, std::string* outB64, std::string* error)
{
    DATA_BLOB input;
    DATA_BLOB entropy;
    DATA_BLOB output;
    input.pbData = (BYTE*)plain.data();
    input.cbData = (DWORD)plain.size();
    entropy.pbData = (BYTE*)kSafeStorageEntropy;
    entropy.cbData = (DWORD)strlen(kSafeStorageEntropy);

    if (!CryptProtectData(&input, L"agave_app", &entropy, NULL, NULL,
                          CRYPTPROTECT_UI_FORBIDDEN, &output)) {
        if (error)
            *error = "CryptProtectData failed (" + std::to_string((unsigned long)GetLastError()) + ")";
        return false;
    }
    *outB64 = base64Encode((const unsigned char*)output.pbData, (size_t)output.cbData);
    SecureZeroMemory(output.pbData, output.cbData);
    LocalFree(output.pbData);
    return true;
}

static bool dpapiUnprotect(const std::string& b64, std::string* plain, std::string* error)
{
    std::string raw;
    if (!base64Decode(b64, &raw)) {
        if (error)
            *error = "ciphertext is not valid base64";
        return false;
    }
    DATA_BLOB input;
    DATA_BLOB entropy;
    DATA_BLOB output;
    input.pbData = (BYTE*)raw.data();
    input.cbData = (DWORD)raw.size();
    entropy.pbData = (BYTE*)kSafeStorageEntropy;
    entropy.cbData = (DWORD)strlen(kSafeStorageEntropy);

    if (!CryptUnprotectData(&input, NULL, &entropy, NULL, NULL,
                            CRYPTPROTECT_UI_FORBIDDEN, &output)) {
        if (error)
            *error = "CryptUnprotectData failed (" + std::to_string((unsigned long)GetLastError()) + ")";
        return false;
    }
    plain->assign((const char*)output.pbData, (size_t)output.cbData);
    SecureZeroMemory(output.pbData, output.cbData);
    LocalFree(output.pbData);
    return true;
}

class IconCache {
public:
    bool get(const std::string& key, std::string* value)
    {
        auto it = map_.find(key);

        if (it == map_.end())
            return false;

        order_.splice(order_.begin(), order_, it->second);
        *value = it->second->second;
        return true;
    }

    void put(const std::string& key, const std::string& value)
    {
        auto it = map_.find(key);

        if (it != map_.end()) {
            it->second->second = value;
            order_.splice(order_.begin(), order_, it->second);
            return;
        }

        order_.push_front(std::make_pair(key, value));
        map_[key] = order_.begin();

        while (order_.size() > 400) {
            auto back = order_.end();
            --back;
            map_.erase(back->first);
            order_.pop_back();
        }
    }

private:
    std::list<std::pair<std::string, std::string>> order_;
    std::unordered_map<std::string, std::list<std::pair<std::string, std::string>>::iterator> map_;
};

static IconCache g_iconCache;

static int getEncoderClsid(const WCHAR* mime, CLSID* clsid)
{
    UINT count = 0;
    UINT size = 0;

    if (GetImageEncodersSize(&count, &size) != Ok || size == 0)
        return -1;

    std::vector<unsigned char> buf(size);
    ImageCodecInfo* info = (ImageCodecInfo*)&buf[0];

    if (GetImageEncoders(count, size, info) != Ok)
        return -1;

    for (UINT i = 0; i < count; ++i) {
        if (wcscmp(info[i].MimeType, mime) == 0) {
            *clsid = info[i].Clsid;
            return (int)i;
        }
    }

    return -1;
}

static int systemDpi();

static std::string getFileIconDataUrl(const std::string& utf8Path, int logicalSize = 32)
{
    if (utf8Path.empty())
        return std::string();

    if (logicalSize < 8 || logicalSize > 512)
        logicalSize = 32;

    int targetPx = MulDiv(logicalSize, systemDpi(), 96);
    if (targetPx < 8)
        targetPx = 8;

    std::wstring wpath = utf8ToWide(utf8Path);
    std::wstring key;

    for (size_t i = 0; i < wpath.size(); ++i)
        key.push_back((wchar_t)towlower(wpath[i]));

    std::string keyUtf8 = wideToUtf8(key) + "#" + std::to_string(targetPx);
    std::string cached;

    if (g_iconCache.get(keyUtf8, &cached))
        return cached;

    if (GetFileAttributesW(wpath.c_str()) == INVALID_FILE_ATTRIBUTES)
        return std::string();

    SHFILEINFOW sfi;
    memset(&sfi, 0, sizeof(sfi));
    DWORD flags = SHGFI_ICON | (targetPx <= 16 ? SHGFI_SMALLICON : SHGFI_LARGEICON);

    if (!SHGetFileInfoW(wpath.c_str(), 0, &sfi, sizeof(sfi), flags) || !sfi.hIcon)
        return std::string();

    Bitmap* bmp = Bitmap::FromHICON(sfi.hIcon);
    DestroyIcon(sfi.hIcon);

    if (!bmp)
        return std::string();

    if ((int)bmp->GetWidth() != targetPx || (int)bmp->GetHeight() != targetPx) {
        Bitmap* scaled = new Bitmap(targetPx, targetPx, PixelFormat32bppARGB);
        if (scaled) {
            Graphics g(scaled);
            g.SetInterpolationMode(InterpolationModeHighQualityBicubic);
            g.SetSmoothingMode(SmoothingModeHighQuality);
            g.DrawImage(bmp, 0, 0, targetPx, targetPx);
            delete bmp;
            bmp = scaled;
        }
    }

    std::string url;
    CLSID pngClsid;

    if (getEncoderClsid(L"image/png", &pngClsid) >= 0) {
        IStream* stream = NULL;

        if (SUCCEEDED(CreateStreamOnHGlobal(NULL, TRUE, &stream)) && stream) {
            if (bmp->Save(stream, &pngClsid, NULL) == Ok) {
                HGLOBAL hglobal = NULL;

                if (SUCCEEDED(GetHGlobalFromStream(stream, &hglobal)) && hglobal) {
                    SIZE_T size = GlobalSize(hglobal);
                    void* data = GlobalLock(hglobal);

                    if (data && size > 0) {
                        url = "data:image/png;base64,";
                        url += base64Encode((const unsigned char*)data, (size_t)size);
                    }

                    if (data)
                        GlobalUnlock(hglobal);
                }
            }

            stream->Release();
        }
    }

    delete bmp;

    if (!url.empty())
        g_iconCache.put(keyUtf8, url);

    return url;
}

/* ------------------------------------------------------------------------- */
/* clipboard / shell                                                         */
/* ------------------------------------------------------------------------- */

static bool clipboardWriteText(const std::string& utf8, HWND owner)
{
    std::wstring w = utf8ToWide(utf8);
    bool opened = false;

    for (int attempt = 0; attempt < 5; ++attempt) {
        if (OpenClipboard(owner)) {
            opened = true;
            break;
        }
        Sleep(5);
    }

    if (!opened)
        return false;

    if (!EmptyClipboard()) {
        CloseClipboard();
        return false;
    }

    size_t bytes = (w.size() + 1) * sizeof(wchar_t);
    HGLOBAL h = GlobalAlloc(GMEM_MOVEABLE, bytes);

    if (!h) {
        CloseClipboard();
        return false;
    }

    void* dst = GlobalLock(h);

    if (!dst) {
        GlobalFree(h);
        CloseClipboard();
        return false;
    }

    memcpy(dst, w.c_str(), bytes);
    GlobalUnlock(h);

    if (!SetClipboardData(CF_UNICODETEXT, h))
        GlobalFree(h);

    CloseClipboard();
    return true;
}

static bool shellRevealPath(const std::string& utf8Path)
{
    if (utf8Path.empty())
        return false;

    std::wstring w = utf8ToWide(utf8Path);

    if (GetFileAttributesW(w.c_str()) == INVALID_FILE_ATTRIBUTES)
        return false;

    PIDLIST_ABSOLUTE pidl = NULL;

    if (SUCCEEDED(SHParseDisplayName(w.c_str(), NULL, &pidl, 0, NULL)) && pidl) {
        HRESULT hr = SHOpenFolderAndSelectItems(pidl, 0, NULL, 0);

        CoTaskMemFree(pidl);

        if (SUCCEEDED(hr))
            return true;
    }

    std::wstring args = L"/select,\"" + w + L"\"";
    HINSTANCE r = ShellExecuteW(NULL, L"open", L"explorer.exe", args.c_str(), NULL, SW_SHOWNORMAL);

    return (INT_PTR)r > 32;
}

static bool isHttpUrl(const std::string& url)
{
    if (url.size() < 7)
        return false;

    std::string head = url.substr(0, 8);

    for (size_t i = 0; i < head.size(); ++i)
        head[i] = (char)tolower((unsigned char)head[i]);

    return head.compare(0, 7, "http://") == 0 || head.compare(0, 8, "https://") == 0;
}

static bool shellOpenExternal(const std::string& url)
{
    if (!isHttpUrl(url))
        return false;

    std::wstring w = utf8ToWide(url);
    HINSTANCE r = ShellExecuteW(NULL, L"open", w.c_str(), NULL, NULL, SW_SHOWNORMAL);

    return (INT_PTR)r > 32;
}

/* Paths accepted by host.shell.reveal / getFileIcon are local drive-absolute
 * paths (C:\...); URLs, relative paths and UNC shares are rejected. */
static bool isLocalAbsolutePath(const std::string& path)
{
    if (path.size() < 3 || path.find('\0') != std::string::npos)
        return false;
    unsigned char c = (unsigned char)path[0];
    bool alpha = (c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z');
    if (!alpha || path[1] != ':')
        return false;
    return path[2] == '\\' || path[2] == '/';
}

static bool clipboardOpenWithRetry(HWND owner)
{
    for (int attempt = 0; attempt < 5; ++attempt) {
        if (OpenClipboard(owner))
            return true;
        Sleep(5);
    }
    return false;
}

static std::string clipboardReadText(HWND owner)
{
    std::string text;
    if (!clipboardOpenWithRetry(owner))
        return text;
    HANDLE h = GetClipboardData(CF_UNICODETEXT);
    if (h) {
        const wchar_t* p = (const wchar_t*)GlobalLock(h);
        if (p) {
            text = wideToUtf8(std::wstring(p));
            GlobalUnlock(h);
        }
    }
    CloseClipboard();
    return text;
}

static bool clipboardWriteFiles(const std::vector<std::string>& paths, HWND owner)
{
    if (paths.empty())
        return false;
    std::wstring payload;
    for (size_t i = 0; i < paths.size(); ++i) {
        if (!isLocalAbsolutePath(paths[i]))
            return false;
        std::wstring w = utf8ToWide(paths[i]);
        payload.append(w);
        payload.push_back(L'\0');
    }
    payload.push_back(L'\0');
    size_t bytes = sizeof(DROPFILES) + payload.size() * sizeof(wchar_t);
    if (!clipboardOpenWithRetry(owner))
        return false;
    if (!EmptyClipboard()) {
        CloseClipboard();
        return false;
    }
    HGLOBAL h = GlobalAlloc(GMEM_MOVEABLE | GMEM_ZEROINIT, bytes);
    if (!h) {
        CloseClipboard();
        return false;
    }
    DROPFILES* df = (DROPFILES*)GlobalLock(h);
    if (!df) {
        GlobalFree(h);
        CloseClipboard();
        return false;
    }
    df->pFiles = sizeof(DROPFILES);
    df->fWide = TRUE;
    memcpy((unsigned char*)df + sizeof(DROPFILES), payload.data(),
           payload.size() * sizeof(wchar_t));
    GlobalUnlock(h);
    if (!SetClipboardData(CF_HDROP, h))
        GlobalFree(h);
    CloseClipboard();
    return true;
}

static std::vector<std::string> clipboardReadFiles(HWND owner)
{
    std::vector<std::string> out;
    if (!clipboardOpenWithRetry(owner))
        return out;
    HANDLE h = GetClipboardData(CF_HDROP);
    if (h) {
        UINT n = DragQueryFileW((HDROP)h, 0xFFFFFFFF, NULL, 0);
        for (UINT i = 0; i < n; ++i) {
            UINT len = DragQueryFileW((HDROP)h, i, NULL, 0);
            if (!len)
                continue;
            std::wstring w(len + 1, L'\0');
            if (DragQueryFileW((HDROP)h, i, &w[0], len + 1) == 0)
                continue;
            w.resize(len);
            std::string u = wideToUtf8(w);
            if (isLocalAbsolutePath(u))
                out.push_back(u);
        }
    }
    CloseClipboard();
    return out;
}

static bool shellOpenPath(const std::string& path)
{
    if (!isLocalAbsolutePath(path))
        return false;
    std::wstring w = utf8ToWide(path);
    if (GetFileAttributesW(w.c_str()) == INVALID_FILE_ATTRIBUTES)
        return false;
    HINSTANCE r = ShellExecuteW(NULL, L"open", w.c_str(), NULL, NULL, SW_SHOWNORMAL);
    return (INT_PTR)r > 32;
}

/* ------------------------------------------------------------------------- */
/* host state                                                                */
/* ------------------------------------------------------------------------- */

struct DragRect {
    int l = 0;
    int t = 0;
    int r = 0;
    int b = 0;
};

struct WindowShape {
    bool systemFrame = false;
    bool resizable = true;
    bool minimizable = true;
    bool maximizable = true;
    bool closable = true;
};

static const char* windowFrameName(const WindowShape& shape)
{
    return shape.systemFrame ? "system" : "custom";
}

struct AppWindow {
    int id = 0;
    HWND hwnd = NULL;
    AgaveWebView* view = NULL;
    WindowShape shape;
    int width = 800;
    int height = 600;
    int minWidth = 0;
    int minHeight = 0;
    bool shown = false;
    bool showPending = false;
    DWORD showDeadline = 0;
    DWORD lastFrameRequestTick = 0;
    bool readySent = false;
    bool hostReady = false;
    bool loadFinished = false;
    int lastMaximized = 0;
    bool minimized = false;
    bool fullscreen = false;
    bool focused = false;
    bool closingPending = false;
    int closeRequestId = 0;
    DWORD closeDeadline = 0;
    LONG savedStyle = 0;
    LONG savedExStyle = 0;
    RECT savedRect = { 0, 0, 0, 0 };
    std::string title;
    bool titleExplicit = false;
    std::string iconPath;
    HICON hIcon = NULL;
    bool hasBackgroundColor = false;
    COLORREF backgroundColor = 0;
    HBRUSH backgroundBrush = NULL;
    std::string preloadBundle;
    /* New-style app windows: capability set projected to this window (JSON
     * object with the same shape as manifest.capabilities). The host checks
     * this for every broker request; page-reported identities/capabilities are
     * never trusted. */
    std::string capabilitiesJson;
    std::vector<DragRect> dragRects;
    std::vector<DragRect> noDragRects;
};

struct BrokerInboxItem {
    bool appRealm = false;
    int windowId = 0;
    std::string raw;
};

struct PendingBrokerTask {
    bool appRealm = false;
    int windowId = 0;
    int id = 0;
    DWORD due = 0;
    int ms = 0;
    std::string module;
    std::string method;
};

struct AppEvent {
    std::string fn;
    std::string arg;
};

struct HostEvent {
    bool appRealm = false;
    int windowId = 0;
    std::string name;
    std::string payloadJson;
};

struct FsHandle {
    int id = 0;
    bool appRealm = false;
    int windowId = 0;
    std::string kind;         /* "file" | "directory" */
    std::string rootCanon;    /* canonical \\?\ path used for escape checks */
    std::string displayPath;  /* user-facing absolute path */
    std::string name;
    bool readOnly = false;     /* package root handle: mutations rejected */
    bool closed = false;
    bool watching = false;
    bool watchPrimed = false;
    DWORD lastWatchTick = 0;
    std::string watchSnapshot;
};

struct PendingFsOp {
    bool appRealm = false;
    int windowId = 0;
    int id = 0;
    std::string op;           /* readText | readBytes | write | append */
    int handleId = 0;
    HANDLE file = INVALID_HANDLE_VALUE;
    std::string data;         /* read accumulator / write payload */
    size_t offset = 0;
    LONGLONG originalSize = 0;
    bool truncateOnCancel = false;
    bool failed = false;
};

struct FsJobMsg {
    bool appRealm = false;
    int windowId = 0;
    int id = 0;
    std::string kind;         /* progress | done | error */
    std::string op;           /* copy | move | remove */
    std::string phase;        /* scan | copy | remove */
    long long done = 0;
    long long total = 0;
    long long bytesDone = 0;
    long long bytesTotal = 0;
    std::string current;
    std::string code;
    std::string message;
    std::string resultJson;
};

static std::mutex g_fsJobMsgMu;
static std::vector<FsJobMsg> g_fsJobMsgs;

static void pushFsJobMsg(const FsJobMsg& m)
{
    std::lock_guard<std::mutex> lock(g_fsJobMsgMu);
    g_fsJobMsgs.push_back(m);
}

struct FsJobShared {
    bool appRealm = false;
    int windowId = 0;
    int id = 0;
    std::string op;
    std::string rootDisplay;
    std::atomic<bool> cancelFlag{false};
    long long done = 0;
    long long total = 0;
    long long bytesDone = 0;
    long long bytesTotal = 0;
    ULONGLONG lastReport = 0;
    std::string lastPhase;

    bool canceled() const { return cancelFlag.load(); }

    std::string relOf(const std::string& p) const
    {
        if (rootDisplay.empty())
            return std::string();
        if (p.size() == rootDisplay.size() && p.compare(0, rootDisplay.size(), rootDisplay) == 0)
            return std::string();
        if (p.size() > rootDisplay.size() && p.compare(0, rootDisplay.size(), rootDisplay) == 0) {
            size_t off = rootDisplay.size();
            if (p[off] == '\\' || p[off] == '/')
                ++off;
            return p.substr(off);
        }
        size_t pos = p.find_last_of("\\/");
        return pos == std::string::npos ? p : p.substr(pos + 1);
    }

    void report(const std::string& phase, const std::string& current, bool force = false)
    {
        ULONGLONG now = GetTickCount64();
        if (!force && lastReport != 0 && now - lastReport < 50 && phase == lastPhase)
            return;
        lastReport = now;
        lastPhase = phase;
        FsJobMsg m;
        m.appRealm = appRealm;
        m.windowId = windowId;
        m.id = id;
        m.kind = "progress";
        m.op = op;
        m.phase = phase;
        m.done = done;
        m.total = total;
        m.bytesDone = bytesDone;
        m.bytesTotal = bytesTotal;
        m.current = relOf(current);
        pushFsJobMsg(m);
    }
};

struct TreeJobState {
    int id = 0;
    std::shared_ptr<FsJobShared> job;
};

struct PendingServiceCall {
    int callId = 0;
    bool appRealm = false;
    int windowId = 0;
    int viewId = 0;
    std::string service;
    std::string method;
    DWORD deadline = 0;       /* 0 = no timeout */
};

struct PendingServiceEvent {
    std::string service;
    std::string event;
    std::string payloadJson;
    bool coalesce = false;
};

struct PendingWebRoute {
    unsigned long long id = 0;
    DWORD deadline = 0;
};

enum QuitState {
    QuitRunning = 0,
    QuitQuitting = 1,
    QuitWaitingTasks = 2,
    QuitDestroying = 3,
    QuitExited = 4
};

struct AppState {
    HINSTANCE instance = NULL;
    std::string exeDir;
    std::string resourceDir;
    std::string runtimeDir;
    std::string appDir;
    std::string mainPath;
    std::string version = "0.0.0";
    std::string name = "app";
    std::string logPath;

    bool newStyle = false;
    bool hostTestApi = false;

    /* Virtual app origin (M10): manifest web.root hosted at this fixed origin
     * through the engine's virtual-origin hook; static files first, then
     * App Realm host.web routes. */
    bool webEnabled = false;
    std::string webRootDir;
    std::string webOrigin;
    DWORD uiThreadId = 0;
    std::vector<PendingWebRoute> pendingWebRoutes;

    apphost::HostManifest manifest;
    std::deque<BrokerInboxItem> brokerInbox;
    std::vector<PendingBrokerTask> pendingBrokerTasks;
    std::deque<HostEvent> pendingHostEvents;
    int nextCloseRequestId = 1;
    std::string pathsRoot;
    bool pathsReady = false;
    std::vector<std::string> launchArgs;
    std::vector<FsHandle> fsHandles;
    int nextFsHandleId = 1;
    std::vector<PendingFsOp> pendingFsOps;
    std::vector<TreeJobState> treeJobs;
    bool dialogActive = false;
    std::vector<PendingServiceCall> pendingServiceCalls;
    int nextServiceCallId = 1;
    std::vector<PendingServiceEvent> pendingServiceEvents;

    struct HostTaskRecord {
        std::string id;
        std::string name;
        std::string status;
    };
    std::vector<HostTaskRecord> hostTasks;
    bool quitTasksCancelSent = false;

    AntbEngine* appEngine = NULL;
    std::vector<AppWindow*> windows;
    int nextWindowId = 1;

    std::deque<AppEvent> appEvents;
    std::deque<std::string> viewOutbox;
    std::string latestSample;
    DWORD lastWindowClosedTick = 0;
    bool quitPosted = false;
    bool quitting = false;

    QuitState quitState = QuitRunning;
    std::string quitReason;
    int quitRequestId = 1;
    DWORD quitDeadline = 0;
    std::vector<int> quitPendingSources;
    std::deque<std::string> pendingSecondInstance;
    std::string instanceKey;
    HANDLE instanceMutex = NULL;
    HWND instanceWnd = NULL;
    ULONG_PTR gdiplusToken = 0;
    bool gdiplusStarted = false;
    int systemDpi = 96;
};

static AppState g;

static void invalidateWindowFsResources(int windowId);
static void invalidateWindowServiceResources(int windowId);
static bool windowCapabilityAllows(const AppWindow* w, const std::string& module,
                                   const std::string& method);

/* ------------------------------------------------------------------------- */
/* virtual app origin: static hosting + route hand-off (M10)                  */
/* ------------------------------------------------------------------------- */

static const char kVirtualOrigin[] = "https://appassets.agave.invalid";
#define WM_AGAVE_WEB_REQUEST (WM_APP + 0x120)

static std::string lowerAsciiString(const std::string& s)
{
    std::string out = s;
    for (size_t i = 0; i < out.size(); ++i)
        out[i] = (char)tolower((unsigned char)out[i]);
    return out;
}

static bool isEntryInsideWebRoot(const std::string& entryRel)
{
    if (!g.manifest.hasWeb)
        return true;
    std::string e = lowerAsciiString(entryRel);
    std::string r = lowerAsciiString(g.manifest.webRoot);
    if (e.size() <= r.size() + 1)
        return false;
    return e.compare(0, r.size(), r) == 0 && e[r.size()] == '/';
}

static std::string percentEncodeUrlPath(const std::string& path)
{
    static const char* hex = "0123456789ABCDEF";
    std::string out;
    for (size_t i = 0; i < path.size(); ++i) {
        unsigned char c = (unsigned char)path[i];
        bool keep = (c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z') ||
                    (c >= '0' && c <= '9') || c == '-' || c == '_' ||
                    c == '.' || c == '~' || c == '/';
        if (keep) {
            out.push_back((char)c);
        } else {
            out.push_back('%');
            out.push_back(hex[(c >> 4) & 15]);
            out.push_back(hex[c & 15]);
        }
    }
    return out;
}

static std::string virtualUrlForEntry(const std::string& entryRel)
{
    std::string rel = entryRel;
    if (g.manifest.hasWeb) {
        std::string low = lowerAsciiString(entryRel);
        std::string root = lowerAsciiString(g.manifest.webRoot);
        if (low.size() > root.size() + 1 && low.compare(0, root.size(), root) == 0 &&
            low[root.size()] == '/')
            rel = entryRel.substr(root.size() + 1);
    }
    if (rel.empty())
        rel = "index.html";
    std::string origin = g.webOrigin.empty() ? std::string(kVirtualOrigin) : g.webOrigin;
    return origin + "/" + percentEncodeUrlPath(rel);
}

/* Maps an absolute local file path inside web.root to a virtual-origin URL.
 * Returns false when the path escapes the web root (symlinks/junctions are
 * resolved by the canonical prefix check). */
static bool virtualUrlForLocalFile(const std::string& localPath, std::string* out)
{
    if (!g.webEnabled || g.webRootDir.empty())
        return false;
    std::string canon = canonicalPathLower(localPath);
    std::string root = canonicalPathLower(g.webRootDir);
    if (canon.size() <= root.size() || root.empty() ||
        canon.compare(0, root.size(), root) != 0)
        return false;
    if (canon[root.size()] != '/' && canon[root.size()] != '\\')
        return false;
    std::string rel = canon.substr(root.size() + 1);
    std::string origin = g.webOrigin.empty() ? std::string(kVirtualOrigin) : g.webOrigin;
    *out = origin + "/" + percentEncodeUrlPath(rel);
    return true;
}

/* True when url is an absolute https URL whose origin is the fixed virtual
 * origin (explicit default port :443 is accepted and normalized). */
static bool isUrlOnVirtualOrigin(const char* url)
{
    if (!url || !url[0])
        return false;
    std::string u(url);
    size_t sep = u.find("://");
    if (sep == std::string::npos)
        return false;
    if (lowerAsciiString(u.substr(0, sep)) != "https")
        return false;
    size_t authStart = sep + 3;
    size_t authEnd = u.find_first_of("/?#", authStart);
    std::string authority = authEnd == std::string::npos ? u.substr(authStart)
                                                         : u.substr(authStart, authEnd - authStart);
    if (authority.empty() || authority.find('@') != std::string::npos)
        return false;
    std::string lower = lowerAsciiString(authority);
    if (lower == "appassets.agave.invalid:443")
        lower = "appassets.agave.invalid";
    return lower == "appassets.agave.invalid";
}

static bool parseWebRequestTarget(const std::string& url, std::string* path,
                                  std::string* query)
{
    size_t sep = url.find("://");
    if (sep == std::string::npos)
        return false;
    size_t slash = url.find('/', sep + 3);
    std::string p = "/";
    std::string q;
    if (slash != std::string::npos) {
        size_t hash = url.find('#', slash);
        size_t qmark = url.find('?', slash);
        if (qmark != std::string::npos && (hash == std::string::npos || qmark < hash)) {
            size_t pend = hash == std::string::npos ? url.size() : hash;
            p = url.substr(slash, qmark - slash);
            q = url.substr(qmark + 1, pend - qmark - 1);
        } else {
            size_t pend = hash == std::string::npos ? url.size() : hash;
            p = url.substr(slash, pend - slash);
        }
    } else {
        size_t qmark = url.find('?', sep + 3);
        if (qmark != std::string::npos) {
            size_t hash = url.find('#', qmark);
            size_t pend = hash == std::string::npos ? url.size() : hash;
            q = url.substr(qmark + 1, pend - qmark - 1);
        }
    }
    if (p.empty())
        p = "/";
    if (p[0] != '/')
        p = "/" + p;
    if (path)
        *path = p;
    if (query)
        *query = q;
    return true;
}

static const char* webMimeTypeForPath(const std::string& path)
{
    size_t dot = path.rfind('.');
    std::string ext = dot == std::string::npos ? std::string() : path.substr(dot + 1);
    ext = lowerAsciiString(ext);
    if (ext == "html" || ext == "htm") return "text/html";
    if (ext == "js" || ext == "mjs") return "application/javascript";
    if (ext == "css") return "text/css";
    if (ext == "json") return "application/json";
    if (ext == "map") return "application/json";
    if (ext == "png") return "image/png";
    if (ext == "jpg" || ext == "jpeg") return "image/jpeg";
    if (ext == "gif") return "image/gif";
    if (ext == "webp") return "image/webp";
    if (ext == "svg") return "image/svg+xml";
    if (ext == "ico") return "image/x-icon";
    if (ext == "bmp") return "image/bmp";
    if (ext == "txt") return "text/plain";
    if (ext == "xml") return "text/xml";
    if (ext == "pdf") return "application/pdf";
    if (ext == "wasm") return "application/wasm";
    if (ext == "ttf") return "font/ttf";
    if (ext == "otf") return "font/otf";
    if (ext == "woff") return "font/woff";
    if (ext == "woff2") return "font/woff2";
    if (ext == "mp3") return "audio/mpeg";
    if (ext == "wav") return "audio/wav";
    if (ext == "ogg") return "audio/ogg";
    if (ext == "mp4") return "video/mp4";
    if (ext == "webm") return "video/webm";
    return "application/octet-stream";
}

enum WebStaticResult {
    WebStaticFound = 0,
    WebStaticForbidden = 1,
    WebStaticNotFound = 2,
    WebStaticError = 3
};

static const unsigned long long kWebStaticMaxBytes = 64ull * 1024ull * 1024ull;
static const unsigned long long kWebRouteMaxRequestBytes = 1024ull * 1024ull;
static const unsigned long long kWebRouteMaxResponseBytes = 8ull * 1024ull * 1024ull;

/* Resolves a URL path inside web.root without ever following a reparse point
 * or escaping the directory. Directories map to index.html; no listing. */
static WebStaticResult webReadStatic(const std::string& rawPath, bool wantBody,
                                     std::string* body, std::string* mime,
                                     unsigned long long* length)
{
    body->clear();
    mime->clear();
    *length = 0;
    if (!g.webEnabled || g.webRootDir.empty())
        return WebStaticNotFound;

    std::string decoded = percentDecode(rawPath);
    if (decoded.empty())
        decoded = "/";
    if (decoded[0] != '/')
        return WebStaticForbidden;
    for (size_t i = 0; i < decoded.size(); ++i) {
        unsigned char c = (unsigned char)decoded[i];
        if (c < 0x20 || c == 0x7f || c == '\\' || c == ':' || c == '<' ||
            c == '>' || c == '"' || c == '|' || c == '?' || c == '*')
            return WebStaticForbidden;
    }

    bool endedSlash = decoded.size() > 1 && decoded.back() == '/';
    std::vector<std::string> segs;
    size_t pos = 1;
    while (pos <= decoded.size()) {
        size_t slash = decoded.find('/', pos);
        std::string seg = slash == std::string::npos ? decoded.substr(pos)
                                                     : decoded.substr(pos, slash - pos);
        if (!seg.empty() && seg != ".") {
            if (seg == "..")
                return WebStaticForbidden;
            if (seg.back() == '.' || seg.back() == ' ')
                return WebStaticForbidden; /* Windows strips trailing dots/spaces */
            segs.push_back(seg);
        }
        if (slash == std::string::npos)
            break;
        pos = slash + 1;
    }
    bool rootDir = segs.empty();
    if (rootDir)
        segs.push_back("index.html");

    std::string rootWide = g.webRootDir;
    DWORD rootAttr = GetFileAttributesW(utf8ToWide(rootWide).c_str());
    if (rootAttr == INVALID_FILE_ATTRIBUTES || !(rootAttr & FILE_ATTRIBUTE_DIRECTORY))
        return WebStaticNotFound;
    if (rootAttr & FILE_ATTRIBUTE_REPARSE_POINT)
        return WebStaticForbidden;

    std::string cur = rootWide;
    for (size_t i = 0; i < segs.size(); ++i) {
        cur = joinPath(cur, segs[i]);
        DWORD attr = GetFileAttributesW(utf8ToWide(cur).c_str());
        if (attr == INVALID_FILE_ATTRIBUTES)
            return WebStaticNotFound;
        if (attr & FILE_ATTRIBUTE_REPARSE_POINT)
            return WebStaticForbidden;
        bool last = i + 1 == segs.size();
        if (!last) {
            if (!(attr & FILE_ATTRIBUTE_DIRECTORY))
                return WebStaticNotFound;
        } else {
            if (attr & FILE_ATTRIBUTE_DIRECTORY) {
                cur = joinPath(cur, "index.html");
                attr = GetFileAttributesW(utf8ToWide(cur).c_str());
                if (attr == INVALID_FILE_ATTRIBUTES)
                    return WebStaticNotFound;
                if (attr & FILE_ATTRIBUTE_REPARSE_POINT)
                    return WebStaticForbidden;
                if (attr & FILE_ATTRIBUTE_DIRECTORY)
                    return WebStaticNotFound;
            } else if (endedSlash && !rootDir) {
                return WebStaticNotFound; /* "/file/" is not a directory */
            }
        }
    }

    std::string canon = canonicalPathLower(cur);
    std::string rootCanon = canonicalPathLower(rootWide);
    if (canon.empty() || rootCanon.empty() || canon.size() <= rootCanon.size() ||
        canon.compare(0, rootCanon.size(), rootCanon) != 0 ||
        (canon[rootCanon.size()] != '/' && canon[rootCanon.size()] != '\\'))
        return WebStaticForbidden;

    HANDLE h = CreateFileW(utf8ToWide(cur).c_str(), GENERIC_READ,
                           FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE,
                           NULL, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, NULL);
    if (h == INVALID_HANDLE_VALUE)
        return WebStaticNotFound;
    LARGE_INTEGER size;
    if (!GetFileSizeEx(h, &size) || size.QuadPart < 0) {
        CloseHandle(h);
        return WebStaticError;
    }
    unsigned long long total = (unsigned long long)size.QuadPart;
    if (total > kWebStaticMaxBytes) {
        CloseHandle(h);
        return WebStaticError;
    }
    if (wantBody && total > 0) {
        body->resize((size_t)total);
        size_t got = 0;
        while (got < body->size()) {
            DWORD chunk = 0;
            DWORD want = (DWORD)((body->size() - got) > 65536 ? 65536 : (body->size() - got));
            if (!ReadFile(h, &(*body)[got], want, &chunk, NULL) || chunk == 0) {
                CloseHandle(h);
                body->clear();
                return WebStaticError;
            }
            got += chunk;
        }
    }
    CloseHandle(h);
    *length = total;
    *mime = webMimeTypeForPath(cur);
    return WebStaticFound;
}

struct WebOriginSyncStorage {
    std::vector<std::string> names;
    std::vector<std::string> values;
    std::vector<AgaveOriginHeader> headers;
    std::string body;
};
static thread_local WebOriginSyncStorage t_webSync;

static void webFillSyncResponse(AgaveOriginResponse* resp, int status,
                                const char* statusText,
                                const std::vector<std::pair<std::string, std::string> >& headers,
                                const std::string& body)
{
    t_webSync.names.clear();
    t_webSync.values.clear();
    t_webSync.headers.clear();
    t_webSync.names.reserve(headers.size());
    t_webSync.values.reserve(headers.size());
    for (size_t i = 0; i < headers.size(); ++i) {
        t_webSync.names.push_back(headers[i].first);
        t_webSync.values.push_back(headers[i].second);
    }
    t_webSync.headers.reserve(headers.size());
    for (size_t i = 0; i < headers.size(); ++i) {
        AgaveOriginHeader h;
        h.name = t_webSync.names[i].c_str();
        h.value = t_webSync.values[i].c_str();
        t_webSync.headers.push_back(h);
    }
    t_webSync.body = body;
    resp->status = status;
    resp->status_text = statusText;
    resp->headers = t_webSync.headers.empty() ? NULL : &t_webSync.headers[0];
    resp->header_count = (int)t_webSync.headers.size();
    resp->body = t_webSync.body.empty()
        ? NULL : reinterpret_cast<const unsigned char*>(t_webSync.body.data());
    resp->body_length = (unsigned long long)t_webSync.body.size();
}

static void webFillTextResponse(AgaveOriginResponse* resp, int status,
                                const char* statusText, const std::string& text)
{
    std::vector<std::pair<std::string, std::string> > headers;
    headers.push_back(std::make_pair(std::string("Content-Type"),
                                     std::string("text/plain; charset=utf-8")));
    char len[32];
    _snprintf(len, sizeof(len) - 1, "%u", (unsigned)text.size());
    len[sizeof(len) - 1] = 0;
    headers.push_back(std::make_pair(std::string("Content-Length"), std::string(len)));
    headers.push_back(std::make_pair(std::string("Cache-Control"), std::string("no-cache")));
    webFillSyncResponse(resp, status, statusText, headers, text);
}

struct WebOriginRequestData {
    unsigned long long id = 0;
    std::string method;
    std::string url;
    std::string path;
    std::string query;
    std::vector<std::pair<std::string, std::string> > headers;
    std::string body;
};

/* Engine-thread callback for the registered virtual origin. Static files are
 * answered synchronously here; everything else is posted to the UI thread so
 * the App Realm can run a host.web.route handler asynchronously. */
static int onVirtualOriginRequest(const AgaveOriginRequest* req,
                                  AgaveOriginResponse* sync, void* user)
{
    (void)user;
    if (!req || !sync || !req->url)
        return 0;

    std::string method = req->method && req->method[0] ? req->method : "GET";
    std::string upperMethod = method;
    for (size_t i = 0; i < upperMethod.size(); ++i)
        upperMethod[i] = (char)toupper((unsigned char)upperMethod[i]);
    std::string url(req->url);
    std::string path, query;
    if (!parseWebRequestTarget(url, &path, &query)) {
        webFillTextResponse(sync, 400, "Bad Request", "Bad Request");
        return 1;
    }

    if (upperMethod == "GET" || upperMethod == "HEAD") {
        std::string body, mime;
        unsigned long long length = 0;
        WebStaticResult sr = webReadStatic(path, upperMethod == "GET", &body, &mime, &length);
        if (sr == WebStaticFound) {
            std::vector<std::pair<std::string, std::string> > headers;
            headers.push_back(std::make_pair(std::string("Content-Type"), mime));
            char len[32];
            _snprintf(len, sizeof(len) - 1, "%llu", length);
            len[sizeof(len) - 1] = 0;
            headers.push_back(std::make_pair(std::string("Content-Length"), std::string(len)));
            headers.push_back(std::make_pair(std::string("Cache-Control"), std::string("no-cache")));
            webFillSyncResponse(sync, 200, "OK", headers,
                                upperMethod == "GET" ? body : std::string());
            return 1;
        }
        if (sr == WebStaticForbidden) {
            webFillTextResponse(sync, 403, "Forbidden", "Forbidden");
            return 1;
        }
        if (sr == WebStaticError) {
            webFillTextResponse(sync, 500, "Internal Server Error",
                                "Static resource unavailable");
            return 1;
        }
    }

    if (req->body_length > kWebRouteMaxRequestBytes) {
        webFillTextResponse(sync, 413, "Payload Too Large", "Payload Too Large");
        return 1;
    }
    if (!g.newStyle || !g.appEngine) {
        webFillTextResponse(sync, 404, "Not Found", "Not Found");
        return 1;
    }

    WebOriginRequestData* data = new WebOriginRequestData();
    data->id = req->id;
    data->method = method;
    data->url = url;
    data->path = path;
    data->query = query;
    if (req->headers) {
        for (int i = 0; i < req->header_count; ++i) {
            std::string name = req->headers[i].name ? lowerAsciiString(req->headers[i].name) : "";
            std::string value = req->headers[i].value ? req->headers[i].value : "";
            if (!name.empty()) {
                bool replaced = false;
                for (size_t k = 0; k < data->headers.size(); ++k) {
                    if (data->headers[k].first == name) {
                        data->headers[k].second = value;
                        replaced = true;
                        break;
                    }
                }
                if (!replaced)
                    data->headers.push_back(std::make_pair(name, value));
            }
        }
    }
    if (req->body && req->body_length)
        data->body.assign(reinterpret_cast<const char*>(req->body), (size_t)req->body_length);

    if (!g.uiThreadId ||
        !PostThreadMessageW(g.uiThreadId, WM_AGAVE_WEB_REQUEST, 0, (LPARAM)data)) {
        delete data;
        webFillTextResponse(sync, 500, "Internal Server Error", "Cannot reach app host");
        return 1;
    }
    return 2;
}

static AppWindow* findWindow(int id)
{
    for (size_t i = 0; i < g.windows.size(); ++i) {
        if (g.windows[i] && g.windows[i]->id == id)
            return g.windows[i];
    }
    return NULL;
}

static void invalidateWindowFsResources(int windowId)
{
    for (size_t i = 0; i < g.fsHandles.size(); ++i) {
        FsHandle& h = g.fsHandles[i];
        if (!h.appRealm && h.windowId == windowId) {
            h.closed = true;
            h.watching = false;
            h.watchPrimed = false;
            h.watchSnapshot.clear();
        }
    }
    for (size_t i = 0; i < g.treeJobs.size();) {
        TreeJobState& t = g.treeJobs[i];
        if (!t.job->appRealm && t.job->windowId == windowId) {
            t.job->cancelFlag.store(true);
            g.treeJobs.erase(g.treeJobs.begin() + (long)i);
        } else {
            ++i;
        }
    }
    for (size_t i = 0; i < g.pendingFsOps.size();) {
        PendingFsOp& op = g.pendingFsOps[i];
        if (!op.appRealm && op.windowId == windowId) {
            if (op.file != INVALID_HANDLE_VALUE) {
                CloseHandle(op.file);
                op.file = INVALID_HANDLE_VALUE;
            }
            g.pendingFsOps.erase(g.pendingFsOps.begin() + (long)i);
        } else {
            ++i;
        }
    }
}

static int windowDpi(HWND hwnd)
{
    typedef UINT(WINAPI* GetDpiForWindowFn)(HWND);
    static GetDpiForWindowFn fn = NULL;
    static bool resolved = false;

    if (!resolved) {
        HMODULE user32 = GetModuleHandleW(L"user32.dll");
        fn = user32 ? (GetDpiForWindowFn)GetProcAddress(user32, "GetDpiForWindow") : NULL;
        resolved = true;
    }

    if (fn && hwnd) {
        UINT dpi = fn(hwnd);

        if (dpi >= 48)
            return (int)dpi;
    }

    HDC dc = GetDC(NULL);
    int dpi = dc ? GetDeviceCaps(dc, LOGPIXELSX) : 96;

    if (dc)
        ReleaseDC(NULL, dc);

    return dpi >= 48 ? dpi : 96;
}

static int systemDpi()
{
    return windowDpi(NULL);
}

static void enableDpiAwareness(void)
{
    typedef BOOL(WINAPI* SetProcessDpiAwarenessContextFn)(DPI_AWARENESS_CONTEXT);
    HMODULE user32 = GetModuleHandleW(L"user32.dll");
    SetProcessDpiAwarenessContextFn fn = user32
        ? (SetProcessDpiAwarenessContextFn)GetProcAddress(user32, "SetProcessDpiAwarenessContext")
        : NULL;

    if (fn && fn(DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2))
        return;

    SetProcessDPIAware();
}

struct DwmMargins {
    int left;
    int right;
    int top;
    int bottom;
};

static void prepareDwmFrame(HWND hwnd)
{
    if (getenv("AGB_NO_DWM"))
        return;
    typedef HRESULT(WINAPI* DwmExtendFrameIntoClientAreaFn)(HWND, const DwmMargins*);
    typedef HRESULT(WINAPI* DwmSetWindowAttributeFn)(HWND, DWORD, LPCVOID, DWORD);
    HMODULE dwm = LoadLibraryW(L"dwmapi.dll");

    if (!dwm)
        return;

    DwmExtendFrameIntoClientAreaFn extend =
        (DwmExtendFrameIntoClientAreaFn)GetProcAddress(dwm, "DwmExtendFrameIntoClientArea");
    DwmSetWindowAttributeFn setAttr =
        (DwmSetWindowAttributeFn)GetProcAddress(dwm, "DwmSetWindowAttribute");

    if (extend) {
        DwmMargins margins = { 1, 1, 1, 1 };
        extend(hwnd, &margins);
    }

    if (setAttr) {
        int corner = 2;              /* DWMWCP_ROUND */
        DWORD border = 0xFFFFFFFEu;  /* DWMWA_COLOR_NONE */
        BOOL noTransitions = TRUE;

        setAttr(hwnd, 33u, &corner, sizeof(corner));
        setAttr(hwnd, 34u, &border, sizeof(border));
        setAttr(hwnd, 3u, &noTransitions, sizeof(noTransitions));
    }

    /* Keep the module loaded: the attributes outlive this call. */
}

/* ------------------------------------------------------------------------- */
/* view callbacks (all on the UI thread except on_new_window)                */
/* ------------------------------------------------------------------------- */

static void queueAppEvent(const std::string& fn, const std::string& arg)
{
    AppEvent ev;
    ev.fn = fn;
    ev.arg = arg;
    g.appEvents.push_back(ev);
}

static void queueViewEnvelope(const std::string& envelope)
{
    /* The renderer's sample stream is latest-wins: one sample can be large and
     * a slow frame should not build a backlog of stale samples. */
    if (envelope.find("\"t\":\"event\"") != std::string::npos &&
        envelope.find("\"channel\":\"sample\"") != std::string::npos) {
        g.latestSample = envelope;
        return;
    }

    g.viewOutbox.push_back(envelope);
}

static void onViewTitle(AgaveWebView* view, const char* title, void* user)
{
    AppWindow* w = (AppWindow*)user;
    (void)view;

    if (!w || !title || !title[0])
        return;

    /* Once the app/host has set an explicit window title, a late document-title
       callback must not clobber it. */
    if (w->titleExplicit)
        return;

    w->title = title;

    if (w->hwnd)
        SetWindowTextW(w->hwnd, utf8ToWide(w->title).c_str());
}

static void onViewUrl(AgaveWebView* view, const char* url, void* user)
{
    (void)view;
    (void)user;
    appLog("[view] url %s", url ? url : "");
}

static void onViewProgress(AgaveWebView* view, int percent, int finished, void* user)
{
    AppWindow* w = (AppWindow*)user;
    (void)view;

    if (!w)
        return;

    if (finished) {
        appLog("[view] load finished (%d%%)", percent);
        w->loadFinished = true;

        if (w->showPending && w->view)
            agave_webview_request_frame(w->view);

        if (!w->readySent) {
            w->readySent = true;
            char json[128];
            _snprintf(json, sizeof(json) - 1, "{\"type\":\"ready-to-show\",\"id\":%d}", w->id);
            json[sizeof(json) - 1] = 0;
            queueAppEvent("__agaveAppOnWindowEvent", json);
        }
    }
}

static void onViewStatus(AgaveWebView* view, const char* text, void* user)
{
    (void)view;
    (void)text;
    (void)user;
}

static int onViewNewWindow(AgaveWebView* view, AgaveWebView* newView, const char* url, void* user)
{
    (void)view;
    (void)newView;
    (void)user;
    appLog("[view] blocked window.open: %s", url ? url : "");
    return 0;
}

static void onViewError(AgaveWebView* view, int code, const char* url, void* user)
{
    AppWindow* w = (AppWindow*)user;

    (void)view;
    appLog("[view] navigation error %d: %s (window=%d)", code, url ? url : "", w ? w->id : -1);
}

static void onViewCrashed(AgaveWebView* view, int code, const char* report, void* user)
{
    (void)view;
    (void)user;
    appLog("[view] crashed code=%d report=%s", code, report ? report : "");
}

static void onViewDownload(AgaveWebView* view, const MC_DOWNLOAD_INFO* info, void* user)
{
    (void)view;
    (void)info;
    (void)user;
}

/* Parse the compact drag-region line produced by view_bridge.js:
 *   __agb_drag_rects:drag=l,t,r,b;l,t,r,b|nodrag=l,t,r,b
 * Coordinates are CSS pixels relative to the page viewport. */
static void parseDragRectList(const char* start, const char* end, std::vector<DragRect>* out)
{
    out->clear();
    const char* p = start;

    while (p && p < end) {
        DragRect rc;
        int used = 0;

        if (sscanf(p, "%d,%d,%d,%d%n", &rc.l, &rc.t, &rc.r, &rc.b, &used) != 4 || used <= 0)
            break;
        if (rc.r > rc.l && rc.b > rc.t)
            out->push_back(rc);
        p += used;
        if (p < end && *p == ';')
            ++p;
        else
            break;
    }
}

static void applyDragRegionMessage(AppWindow* w, const char* message)
{
    static const char prefix[] = "__agb_drag_rects:";
    const char* payload = message + sizeof(prefix) - 1;
    const char* dragStart = NULL;
    const char* dragEnd = NULL;
    const char* noDragStart = NULL;

    if (strncmp(payload, "drag=", 5) == 0) {
        dragStart = payload + 5;
        dragEnd = strchr(dragStart, '|');
        if (!dragEnd)
            dragEnd = dragStart + strlen(dragStart);
    }
    const char* noDrag = strstr(payload, "nodrag=");
    if (noDrag)
        noDragStart = noDrag + 7;

    if (dragStart)
        parseDragRectList(dragStart, dragEnd, &w->dragRects);
    else
        w->dragRects.clear();

    if (noDragStart)
        parseDragRectList(noDragStart, noDragStart + strlen(noDragStart), &w->noDragRects);
    else
        w->noDragRects.clear();

    appLog("[drag] regions drag=%u nodrag=%u",
           (unsigned)w->dragRects.size(), (unsigned)w->noDragRects.size());
    if (getenv("AGB_DRAG_DEBUG")) {
        for (size_t i = 0; i < w->dragRects.size(); ++i)
            appLog("[drag] D%d=%d,%d,%d,%d", (int)i, w->dragRects[i].l, w->dragRects[i].t,
                   w->dragRects[i].r, w->dragRects[i].b);
        for (size_t i = 0; i < w->noDragRects.size(); ++i)
            appLog("[drag] N%d=%d,%d,%d,%d", (int)i, w->noDragRects[i].l, w->noDragRects[i].t,
                   w->noDragRects[i].r, w->noDragRects[i].b);
    }
}

static void onViewMessage(AgaveWebView* view, const char* message, void* user)
{
    AppWindow* w = (AppWindow*)user;
    (void)view;

    if (!w || !message)
        return;

    if (getenv("AGB_DRAG_DEBUG"))
        appLog("[drag] msg: %s", message);

    if (strncmp(message, "__agb_drag_rects:", 17) == 0) {
        applyDragRegionMessage(w, message);
        return;
    }

    /* Engine-internal notifications (e.g. __agb_dcl__) share this channel. */
    if (strncmp(message, "__agb_", 6) == 0)
        return;

    /* Diagnostic snapshots evaluated into the view (AGB_MEM_STATS); logged
     * here because page console.log is not wired to the host log. */
    if (strncmp(message, "[VSTATS]", 8) == 0) {
        appLog("%s", message);
        return;
    }

    if (g.newStyle) {
        /* New-style views talk to the host through the broker envelope on
         * agavePostMessage; the callback's `user` pointer (this AppWindow) is
         * the authoritative source view identity. Non-envelope strings are
         * diagnostics, not app/main ipc. */
        const char* p = message;
        while (*p == ' ' || *p == '\t' || *p == '\r' || *p == '\n')
            ++p;
        if (*p == '{') {
            BrokerInboxItem item;
            item.appRealm = false;
            item.windowId = w->id;
            item.raw = message;
            g.brokerInbox.push_back(item);
        } else {
            appLog("[view-msg w=%d] %s", w->id, message);
        }
        return;
    }

    queueAppEvent("__agaveAppOnViewMessage", message);
}

static int onNewStyleBeforeNavigate(AgaveWebView* view, const char* url,
                                    int isRedirect, void* user)
{
    AppWindow* w = (AppWindow*)user;
    (void)view;

    bool allowed = false;
    if (g.manifest.hasWeb) {
        allowed = isUrlOnVirtualOrigin(url) ||
                  (url && strcmp(url, "about:blank") == 0);
    } else {
        allowed = isUrlInsideAppRoot(url, g.appDir);
    }
    if (allowed)
        return 1;

    appLog("[nav] rejected by host: %s (window=%d redirect=%d)",
           url ? url : "", w ? w->id : -1, isRedirect ? 1 : 0);
    return 0;
}

static int onViewDialog(AgaveWebView* view, int type, const char* message,
                        const char* defaultValue, char* result, int resultSize, void* user)
{
    (void)view;
    (void)defaultValue;
    (void)user;

    if (result && resultSize > 0)
        result[0] = 0;

    appLog("[view] dialog(%d): %s", type, message ? message : "");
    return type == 2 ? 0 : 1;
}

static void onViewContextMenu(AgaveWebView* view, int x, int y, const char* link,
                              const char* image, const char* text, void* user)
{
    (void)view;
    (void)x;
    (void)y;
    (void)link;
    (void)image;
    (void)text;
    (void)user;
}

static void onViewCloseWindow(AgaveWebView* view, void* user)
{
    AppWindow* w = (AppWindow*)user;
    (void)view;

    if (w && w->hwnd)
        PostMessageW(w->hwnd, WM_CLOSE, 0, 0);
}

static void onViewUnresponsive(AgaveWebView* view, const char* reason,
                               unsigned int busyMs, const char* stackPath, void* user)
{
    (void)view;
    (void)user;
    appLog("[view] unresponsive: %s busy=%ums stack=%s", reason ? reason : "",
           busyMs, stackPath ? stackPath : "");
}

static void onViewActivate(AgaveWebView* view, void* user)
{
    (void)view;
    (void)user;
}

static void onViewCommandDropped(AgaveWebView* view, const char* kind,
                                 const char* reason, void* user)
{
    (void)view;
    (void)user;
    appLog("[view] command dropped kind=%s reason=%s", kind ? kind : "", reason ? reason : "");
}

/* ------------------------------------------------------------------------- */
/* app window procedure                                                      */
/* ------------------------------------------------------------------------- */

static int frameBorder(HWND hwnd)
{
    int dpi = windowDpi(hwnd);
    int b = MulDiv(7, dpi, 96);
    return b < 4 ? 4 : b;
}

static void queueHostEvent(bool appRealm, int windowId, const std::string& name,
                           const std::string& payloadJson)
{
    HostEvent ev;
    ev.appRealm = appRealm;
    ev.windowId = windowId;
    ev.name = name;
    ev.payloadJson = payloadJson;
    g.pendingHostEvents.push_back(ev);
}

static void queueWindowEventData(AppWindow* w, const char* type,
                                 const apphost::Json* extra)
{
    if (!w)
        return;
    if (!g.newStyle) {
        char json[160];
        _snprintf(json, sizeof(json) - 1, "{\"type\":\"%s\",\"id\":%d}", type, w->id);
        json[sizeof(json) - 1] = 0;
        queueAppEvent("__agaveAppOnWindowEvent", json);
        return;
    }

    apphost::Json payload = apphost::Json::makeObject();
    payload.set("windowId", apphost::Json::makeNumber(w->id));
    payload.set("type", apphost::Json::makeString(type));
    if (extra && extra->isObject()) {
        for (size_t i = 0; i < extra->props.size(); ++i)
            payload.set(extra->props[i].first, extra->props[i].second);
    }
    std::string name = std::string("window.") + type;
    std::string pj = payload.dump();
    if (g.appEngine)
        queueHostEvent(true, 0, name, pj);
    if (w->view)
        queueHostEvent(false, w->id, name, pj);
}

static void queueWindowEvent(AppWindow* w, const char* type)
{
    queueWindowEventData(w, type, NULL);
}

static void requestCloseWindow(AppWindow* w)
{
    if (!w || !w->hwnd)
        return;

    if (!g.newStyle) {
        DestroyWindow(w->hwnd);
        return;
    }
    if (w->closingPending)
        return;

    if (!w->view) {
        DestroyWindow(w->hwnd);
        return;
    }

    w->closingPending = true;
    w->closeRequestId = g.nextCloseRequestId++;
    w->closeDeadline = GetTickCount() + 5000;

    apphost::Json payload = apphost::Json::makeObject();
    payload.set("windowId", apphost::Json::makeNumber(w->id));
    payload.set("type", apphost::Json::makeString("closing"));
    payload.set("requestId", apphost::Json::makeNumber(w->closeRequestId));
    queueHostEvent(false, w->id, "window.closing", payload.dump());
    appLog("[window] closing request id=%d window=%d", w->closeRequestId, w->id);
}

/* ------------------------------------------------------------------------- */
/* M6a: explicit quit state machine + single-instance forwarding             */
/* ------------------------------------------------------------------------- */

static const char* quitStateName(QuitState s)
{
    switch (s) {
    case QuitRunning: return "running";
    case QuitQuitting: return "quitting";
    case QuitWaitingTasks: return "waiting-tasks";
    case QuitDestroying: return "destroying";
    case QuitExited: return "exited";
    }
    return "?";
}

static int quitTimeoutMs()
{
    return g.manifest.quitTimeoutMs > 0 ? g.manifest.quitTimeoutMs : 5000;
}

static bool quitSourcePending(int source)
{
    for (size_t i = 0; i < g.quitPendingSources.size(); ++i) {
        if (g.quitPendingSources[i] == source)
            return true;
    }
    return false;
}

static void quitRemovePendingSource(int source)
{
    for (size_t i = 0; i < g.quitPendingSources.size(); ++i) {
        if (g.quitPendingSources[i] == source) {
            g.quitPendingSources.erase(g.quitPendingSources.begin() + (long)i);
            return;
        }
    }
}

static void quitTargetBeforeQuit(int source, const std::string& payloadJson)
{
    if (!quitSourcePending(source))
        g.quitPendingSources.push_back(source);
    if (source < 0)
        queueHostEvent(true, 0, "lifecycle.before-quit", payloadJson);
    else
        queueHostEvent(false, source, "lifecycle.before-quit", payloadJson);
}

static void requestQuit(const char* reason)
{
    if (!g.newStyle) {
        g.quitting = true;
        if (!g.quitPosted) {
            g.quitPosted = true;
            PostQuitMessage(0);
        }
        return;
    }
    if (g.quitState != QuitRunning) {
        appLog("[lifecycle] quit ignored reason=%s state=%s",
               reason ? reason : "unknown", quitStateName(g.quitState));
        return;
    }

    g.quitReason = reason ? reason : "unknown";
    appLog("[lifecycle] state running->quitting reason=%s", g.quitReason.c_str());
    g.quitState = QuitQuitting;
    g.quitPendingSources.clear();
    g.quitTasksCancelSent = false;
    g.quitRequestId++;
    g.quitDeadline = GetTickCount() + (DWORD)quitTimeoutMs();

    apphost::Json payload = apphost::Json::makeObject();
    payload.set("reason", apphost::Json::makeString(g.quitReason));
    payload.set("requestId", apphost::Json::makeNumber(g.quitRequestId));
    std::string pj = payload.dump();

    if (g.appEngine)
        quitTargetBeforeQuit(-1, pj);
    for (size_t i = 0; i < g.windows.size(); ++i) {
        AppWindow* w = g.windows[i];
        if (w && w->view && w->hostReady &&
            windowCapabilityAllows(w, "lifecycle", "before-quit"))
            quitTargetBeforeQuit(w->id, pj);
    }
    if (g.quitPendingSources.empty()) {
        appLog("[lifecycle] no before-quit listeners; continuing");
    }
}

static int activeHostTaskCount()
{
    int n = 0;
    for (size_t i = 0; i < g.hostTasks.size(); ++i) {
        if (g.hostTasks[i].status == "running")
            ++n;
    }
    return n;
}

static void advanceQuitState()
{
    if (!g.newStyle)
        return;
    DWORD now = GetTickCount();

    if (g.quitState == QuitQuitting) {
        if (!g.quitPendingSources.empty()) {
            if ((LONG)(now - g.quitDeadline) < 0)
                return;
            appLog("[lifecycle] warn before-quit timeout after %dms; continuing quit",
                   quitTimeoutMs());
            g.quitPendingSources.clear();
        }
        appLog("[lifecycle] state quitting->waiting-tasks");
        g.quitState = QuitWaitingTasks;
        g.quitTasksCancelSent = false;
        g.quitDeadline = GetTickCount() + (DWORD)quitTimeoutMs();
    }

    if (g.quitState == QuitWaitingTasks) {
        int active = activeHostTaskCount();
        if (!g.quitTasksCancelSent) {
            g.quitTasksCancelSent = true;
            if (active > 0) {
                apphost::Json payload = apphost::Json::makeObject();
                payload.set("reason", apphost::Json::makeString(g.quitReason));
                payload.set("timeoutMs", apphost::Json::makeNumber(quitTimeoutMs()));
                queueHostEvent(true, 0, "lifecycle.tasks-cancel", payload.dump());
                appLog("[lifecycle] waiting-tasks cancel requested active=%d", active);
            } else {
                appLog("[lifecycle] waiting-tasks active=0");
            }
        }
        if (active > 0) {
            if ((LONG)(now - g.quitDeadline) < 0)
                return;
            appLog("[lifecycle] warn task wait timeout after %dms active=%d; continuing quit",
                   quitTimeoutMs(), active);
        }
        appLog("[lifecycle] state waiting-tasks->destroying");
        g.quitState = QuitDestroying;
        g.quitTasksCancelSent = false;
    }

    if (g.quitState == QuitDestroying) {
        std::vector<AppWindow*> copy = g.windows;
        for (size_t i = 0; i < copy.size(); ++i) {
            if (copy[i] && copy[i]->hwnd)
                DestroyWindow(copy[i]->hwnd);
        }
        appLog("[lifecycle] state destroying->exited");
        g.quitState = QuitExited;
        PostQuitMessage(0);
    }
}

static const wchar_t* kInstanceWindowClass = L"AgaveAppHostInstanceWindow";

static LRESULT CALLBACK instanceWndProc(HWND hwnd, UINT message, WPARAM wParam, LPARAM lParam)
{
    if (message == WM_COPYDATA) {
        COPYDATASTRUCT* cds = (COPYDATASTRUCT*)lParam;
        if (cds && cds->lpData && cds->cbData > 0) {
            g.pendingSecondInstance.push_back(
                std::string((const char*)cds->lpData, (size_t)cds->cbData));
            return TRUE;
        }
        return FALSE;
    }
    return DefWindowProcW(hwnd, message, wParam, lParam);
}

static std::string makeInstanceKey()
{
    std::string dir = g.appDir;
    for (size_t i = 0; i < dir.size(); ++i) {
        if (dir[i] >= 'A' && dir[i] <= 'Z')
            dir[i] = (char)(dir[i] - 'A' + 'a');
        else if (dir[i] == '/')
            dir[i] = '\\';
    }
    std::string seed = g.manifest.id + "|" + dir;
    unsigned long long h = 1469598103934665603ULL;
    for (size_t i = 0; i < seed.size(); ++i) {
        h ^= (unsigned char)seed[i];
        h *= 1099511628211ULL;
    }
    char buf[64];
    snprintf(buf, sizeof(buf), "AgaveAppHost-%016llx", h);
    return std::string(buf);
}

static bool forwardToFirstInstance()
{
    std::string payload;
    {
        apphost::Json o = apphost::Json::makeObject();
        apphost::Json arr = apphost::Json::makeArray();
        for (size_t i = 0; i < g.launchArgs.size(); ++i)
            arr.items.push_back(apphost::Json::makeString(g.launchArgs[i]));
        o.set("args", arr);
        wchar_t cwdBuf[MAX_PATH * 2];
        DWORD n = GetCurrentDirectoryW(MAX_PATH * 2, cwdBuf);
        o.set("cwd", apphost::Json::makeString(
            n > 0 ? wideToUtf8(std::wstring(cwdBuf, n)) : std::string()));
        payload = o.dump();
    }

    std::wstring title = utf8ToWide(g.instanceKey);
    for (int attempt = 0; attempt < 30; ++attempt) {
        HWND h = FindWindowExW(HWND_MESSAGE, NULL, kInstanceWindowClass, title.c_str());
        if (h) {
            COPYDATASTRUCT cds;
            memset(&cds, 0, sizeof(cds));
            cds.dwData = 0x41474156u;
            cds.cbData = (DWORD)payload.size();
            cds.lpData = (void*)payload.data();
            DWORD_PTR result = 0;
            LRESULT sent = SendMessageTimeoutW(h, WM_COPYDATA, 0, (LPARAM)&cds,
                                               SMTO_ABORTIFHUNG | SMTO_BLOCK, 2000, &result);
            if (sent && result) {
                appLog("[single-instance] forwarded args/cwd to existing instance");
                return true;
            }
        }
        Sleep(100);
    }
    appLog("[single-instance] warn existing lock found but first instance window unreachable");
    return false;
}

/* Returns false when this process is a second instance and should exit 0. */
static bool setupSingleInstance()
{
    if (!g.newStyle || !g.manifest.singleInstance)
        return true;

    g.instanceKey = makeInstanceKey();
    std::wstring mutexName = L"Local\\" + utf8ToWide(g.instanceKey);
    HANDLE mutex = CreateMutexW(NULL, TRUE, mutexName.c_str());
    DWORD err = GetLastError();
    if (mutex && err == ERROR_ALREADY_EXISTS) {
        CloseHandle(mutex);
        forwardToFirstInstance();
        return false;
    }
    if (!mutex) {
        appLog("[single-instance] warn CreateMutex failed err=%lu; continuing without lock",
               (unsigned long)err);
        return true;
    }
    g.instanceMutex = mutex;

    WNDCLASSEXW wc;
    memset(&wc, 0, sizeof(wc));
    wc.cbSize = sizeof(wc);
    wc.lpfnWndProc = instanceWndProc;
    wc.hInstance = g.instance;
    wc.lpszClassName = kInstanceWindowClass;
    if (!RegisterClassExW(&wc) && GetLastError() != ERROR_CLASS_ALREADY_EXISTS) {
        appLog("[single-instance] warn RegisterClass failed err=%lu",
               (unsigned long)GetLastError());
    }
    std::wstring keyW = utf8ToWide(g.instanceKey);
    g.instanceWnd = CreateWindowExW(0, kInstanceWindowClass, keyW.c_str(), 0,
                                    0, 0, 0, 0, HWND_MESSAGE, NULL, g.instance, NULL);
    if (!g.instanceWnd) {
        appLog("[single-instance] warn message window create failed err=%lu",
               (unsigned long)GetLastError());
    } else {
        appLog("[single-instance] acquired lock key=%s", g.instanceKey.c_str());
    }
    return true;
}

static void cleanupSingleInstance()
{
    if (g.instanceWnd) {
        DestroyWindow(g.instanceWnd);
        g.instanceWnd = NULL;
    }
    if (g.instanceMutex) {
        ReleaseMutex(g.instanceMutex);
        CloseHandle(g.instanceMutex);
        g.instanceMutex = NULL;
    }
}

static void pumpSecondInstance()
{
    while (!g.pendingSecondInstance.empty()) {
        std::string payload = g.pendingSecondInstance.front();
        g.pendingSecondInstance.pop_front();
        appLog("[single-instance] received second-instance event");
        if (g.appEngine && g.manifest.capabilities.allows("lifecycle", "second-instance"))
            queueHostEvent(true, 0, "app.second-instance", payload);
        for (size_t i = 0; i < g.windows.size(); ++i) {
            AppWindow* w = g.windows[i];
            if (w && w->view && w->hostReady &&
                windowCapabilityAllows(w, "lifecycle", "second-instance"))
                queueHostEvent(false, w->id, "app.second-instance", payload);
        }
    }
}

/* The webview child covers the entire client area (including the custom
 * titlebar), so Windows sends WM_NCHITTEST to the child before the host
 * window.  Evaluate the host's resize/drag hit test here and return
 * HTTRANSPARENT for non-client hits so the top-level window can turn them into
 * HTCAPTION / resize borders; otherwise the child would swallow every hit as
 * HTCLIENT and the frameless window could not be moved or resized. */
static LRESULT appWindowHitTest(AppWindow* w, HWND hwnd, int screenX, int screenY)
{
    POINT screen = { screenX, screenY };
    RECT window;
    int border;
    int x, y, width, height;
    int dpi = windowDpi(hwnd);
    int left, right, top, bottom;

    GetWindowRect(hwnd, &window);
    border = frameBorder(hwnd);
    x = screen.x - window.left;
    y = screen.y - window.top;
    width = window.right - window.left;
    height = window.bottom - window.top;

    if (!w || w->shape.systemFrame)
        return HTCLIENT;

    /* 页面 drag/no-drag 矩形用 ScreenToClient 换算：最大化后客户区原点是
     * rcWork，和窗口矩形不同，不能拿 screen - window.left/top 当客户区坐标。
     * no-drag 是显式声明的交互控件（含贴边/贴顶的窗口按钮），优先于边框
     * 缩放热区返回 HTCLIENT，否则自定义窗框右上角的关闭按钮顶部和右侧
     * 几像素会被边框吞掉。 */
    bool haveRegions = w->shown && !w->dragRects.empty();
    bool inDrag = false;
    bool inNoDrag = false;
    int cx = 0;
    int cy = 0;
    RECT clientRect;

    memset(&clientRect, 0, sizeof(clientRect));
    if (w->shown) {
        POINT clientPoint = { screen.x, screen.y };
        ScreenToClient(hwnd, &clientPoint);
        GetClientRect(hwnd, &clientRect);
        cx = MulDiv(clientPoint.x, 96, dpi);
        cy = MulDiv(clientPoint.y, 96, dpi);

        if (haveRegions) {
            for (size_t i = 0; i < w->dragRects.size(); ++i) {
                const DragRect& rc = w->dragRects[i];
                if (cx >= rc.l && cx < rc.r && cy >= rc.t && cy < rc.b) {
                    inDrag = true;
                    break;
                }
            }
            if (inDrag) {
                for (size_t i = 0; i < w->noDragRects.size(); ++i) {
                    const DragRect& rc = w->noDragRects[i];
                    if (cx >= rc.l && cx < rc.r && cy >= rc.t && cy < rc.b) {
                        inNoDrag = true;
                        break;
                    }
                }
            }
            if (getenv("AGB_DRAG_DEBUG"))
                appLog("[drag] hit x=%d y=%d cx=%d cy=%d dpi=%d drag=%u nodrag=%u in=%d/%d",
                       x, y, cx, cy, dpi,
                       (unsigned)w->dragRects.size(), (unsigned)w->noDragRects.size(),
                       inDrag, inNoDrag);
            if (inNoDrag)
                return HTCLIENT;
        }
    }

    if (!IsZoomed(hwnd) && w->shape.resizable) {
        left = x < border;
        right = x >= width - border;
        top = y < border;
        bottom = y >= height - border;

        if (left && top) return HTTOPLEFT;
        if (right && top) return HTTOPRIGHT;
        if (left && bottom) return HTBOTTOMLEFT;
        if (right && bottom) return HTBOTTOMRIGHT;
        if (left) return HTLEFT;
        if (right) return HTRIGHT;
        if (top) return HTTOP;
        if (bottom) return HTBOTTOM;
    }

    /* 最大化后仍要允许从标题栏拖拽还原。没有页面矩形报告时退回固定
     * 顶部 40px 条（避开搜索框和窗口按钮区）。 */
    if (w->shown) {
        if (haveRegions) {
            if (inDrag && !inNoDrag)
                return HTCAPTION;
        } else if (cy < 40) {
            int cw = MulDiv(clientRect.right - clientRect.left, 96, dpi);
            int inSearch = cx >= cw / 2 - 235 && cx <= cw / 2 + 235;
            int inButtons = cx >= cw - 190;

            if (!inSearch && !inButtons)
                return HTCAPTION;
        }
    }

    return HTCLIENT;
}

static std::unordered_map<HWND, WNDPROC> g_viewOldProcs;

static LRESULT CALLBACK appViewWndProc(HWND hwnd, UINT message, WPARAM wParam, LPARAM lParam)
{
    WNDPROC oldProc = NULL;
    std::unordered_map<HWND, WNDPROC>::iterator it = g_viewOldProcs.find(hwnd);

    if (it != g_viewOldProcs.end())
        oldProc = it->second;

    if (message == WM_NCHITTEST) {
        HWND parent = GetParent(hwnd);
        AppWindow* w = parent ? (AppWindow*)GetWindowLongPtrW(parent, GWLP_USERDATA) : NULL;

        if (w && !w->shape.systemFrame && w->shown) {
            LRESULT hit = appWindowHitTest(w, parent, (short)LOWORD(lParam), (short)HIWORD(lParam));

            if (hit != HTCLIENT)
                return HTTRANSPARENT;
        }
    } else if (message == WM_NCDESTROY && oldProc) {
        SetWindowLongPtrW(hwnd, GWLP_WNDPROC, (LONG_PTR)oldProc);
        g_viewOldProcs.erase(hwnd);
        oldProc = NULL;
    }

    if (oldProc)
        return CallWindowProcW(oldProc, hwnd, message, wParam, lParam);

    return DefWindowProcW(hwnd, message, wParam, lParam);
}

static void attachViewHitTest(AgaveWebView* view)
{
    HWND viewHwnd = view ? (HWND)agave_webview_hwnd(view) : NULL;

    if (!viewHwnd || g_viewOldProcs.find(viewHwnd) != g_viewOldProcs.end())
        return;

    SetLastError(0);
    LONG_PTR oldProc = SetWindowLongPtrW(viewHwnd, GWLP_WNDPROC, (LONG_PTR)appViewWndProc);

    if (oldProc)
        g_viewOldProcs[viewHwnd] = (WNDPROC)oldProc;
    else if (GetLastError())
        appLog("view hit-test subclass failed: %lu", (unsigned long)GetLastError());
}

static LRESULT CALLBACK appWndProc(HWND hwnd, UINT message, WPARAM wParam, LPARAM lParam)
{
    AppWindow* w = (AppWindow*)GetWindowLongPtrW(hwnd, GWLP_USERDATA);

    switch (message) {
    case WM_NCCREATE: {
        CREATESTRUCTW* cs = (CREATESTRUCTW*)lParam;

        if (cs && cs->lpCreateParams) {
            w = (AppWindow*)cs->lpCreateParams;
            w->hwnd = hwnd;
            SetWindowLongPtrW(hwnd, GWLP_USERDATA, (LONG_PTR)w);
        }
        return TRUE;
    }

    case WM_NCCALCSIZE: {
        if (w && w->shape.systemFrame)
            return DefWindowProcW(hwnd, message, wParam, lParam);

        if (wParam) {
            NCCALCSIZE_PARAMS* params = (NCCALCSIZE_PARAMS*)lParam;

            if (IsZoomed(hwnd)) {
                HMONITOR monitor = MonitorFromWindow(hwnd, MONITOR_DEFAULTTONEAREST);
                MONITORINFO info;

                memset(&info, 0, sizeof(info));
                info.cbSize = sizeof(info);

                if (monitor && GetMonitorInfoW(monitor, &info))
                    params->rgrc[0] = info.rcWork;
            }
            return 0;
        } else {
            RECT* client = (RECT*)lParam;
            RECT window;

            GetWindowRect(hwnd, &window);
            *client = window;
            return 0;
        }
    }

    case WM_NCACTIVATE:
        if (w && w->shape.systemFrame)
            return DefWindowProcW(hwnd, message, wParam, lParam);
        return TRUE;

    case WM_NCHITTEST:
        if (w && w->shape.systemFrame)
            return DefWindowProcW(hwnd, message, wParam, lParam);
        return appWindowHitTest(w, hwnd, (short)LOWORD(lParam), (short)HIWORD(lParam));

    case WM_GETMINMAXINFO: {
        MINMAXINFO* info = (MINMAXINFO*)lParam;

        if (info && w) {
            int dpi = windowDpi(hwnd);
            int mw = w->minWidth > 0 ? w->minWidth : 200;
            int mh = w->minHeight > 0 ? w->minHeight : 120;

            info->ptMinTrackSize.x = MulDiv(mw, dpi, 96);
            info->ptMinTrackSize.y = MulDiv(mh, dpi, 96);
        }
        break;
    }

    case WM_SIZE: {
        if (!w)
            return 0;

        if (wParam == SIZE_MINIMIZED) {
            if (!w->minimized) {
                w->minimized = true;
                if (g.newStyle)
                    queueWindowEvent(w, "minimize");
            }
            if (w->view)
                agave_webview_set_visible(w->view, 0);
            return 0;
        }

        if (w->minimized) {
            w->minimized = false;
            if (g.newStyle)
                queueWindowEvent(w, "restore");
        }

        if (!w->view)
            return 0;

        {
            int width = LOWORD(lParam);
            int height = HIWORD(lParam);

            if (width > 0 && height > 0) {
                int dpi = windowDpi(hwnd);
                w->width = MulDiv(width, 96, dpi);
                w->height = MulDiv(height, 96, dpi);
                agave_webview_set_rect(w->view, 0, 0, width, height);

                if (w->shown)
                    agave_webview_set_visible(w->view, 1);

                if (g.newStyle && w->shown) {
                    apphost::Json extra = apphost::Json::makeObject();
                    extra.set("width", apphost::Json::makeNumber(w->width));
                    extra.set("height", apphost::Json::makeNumber(w->height));
                    queueWindowEventData(w, "resize", &extra);
                }
            }
        }

        {
            int nowMax = IsZoomed(hwnd) ? 1 : 0;

            if (w->shown && nowMax != w->lastMaximized) {
                w->lastMaximized = nowMax;
                queueWindowEvent(w, nowMax ? "maximize" : "unmaximize");
            } else {
                w->lastMaximized = nowMax;
            }
        }
        return 0;
    }

    case WM_ACTIVATE: {
        if (w) {
            bool active = (LOWORD(wParam) != WA_INACTIVE);
            if (active != w->focused) {
                w->focused = active;
                if (g.newStyle)
                    queueWindowEvent(w, active ? "focus" : "blur");
            }
        }
        break;
    }

    case WM_SETFOCUS:
        if (w && w->view)
            agave_webview_set_focus(w->view);
        return 0;

    case WM_DPICHANGED: {
        int dpi = HIWORD(wParam);
        RECT* suggested = (RECT*)lParam;

        if (w && suggested) {
            SetWindowPos(hwnd, NULL, suggested->left, suggested->top,
                         suggested->right - suggested->left,
                         suggested->bottom - suggested->top,
                         SWP_NOZORDER | SWP_NOACTIVATE);
        }

        if (w && w->view && dpi >= 48)
            agave_webview_set_device_scale(w->view, MulDiv(dpi, 100, 96));

        return 0;
    }

    case WM_ERASEBKGND: {
        if (w && w->backgroundBrush) {
            RECT rc;
            GetClientRect(hwnd, &rc);
            FillRect((HDC)wParam, &rc, w->backgroundBrush);
        }
        return 1;
    }

    case WM_PAINT: {
        PAINTSTRUCT ps;

        HDC dc = BeginPaint(hwnd, &ps);
        if (w && w->backgroundBrush && dc)
            FillRect(dc, &ps.rcPaint, w->backgroundBrush);
        EndPaint(hwnd, &ps);
        return 0;
    }

    case WM_SYSCOMMAND:
        if (w) {
            UINT cmd = (UINT)(wParam & 0xFFF0);
            if ((cmd == SC_SIZE && !w->shape.resizable) ||
                (cmd == SC_MINIMIZE && !w->shape.minimizable) ||
                (cmd == SC_MAXIMIZE && !w->shape.maximizable) ||
                (cmd == SC_CLOSE && !w->shape.closable))
                return 0;
        }
        break;

    case WM_CLOSE:
        if (w) {
            if (!w->shape.closable && g.quitState == QuitRunning && !g.quitting)
                return 0;
            requestCloseWindow(w);
        } else {
            DestroyWindow(hwnd);
        }
        return 0;

    case WM_QUERYENDSESSION:
        if (g.newStyle) {
            appLog("[lifecycle] WM_QUERYENDSESSION");
            if (g.quitState == QuitRunning)
                requestQuit("wm-queryendsession");
        }
        return TRUE;

    case WM_ENDSESSION:
        if (g.newStyle && wParam) {
            appLog("[lifecycle] WM_ENDSESSION end=%lu", (unsigned long)wParam);
            if (g.quitState == QuitRunning)
                requestQuit("wm-endsession");
        }
        return 0;

    case WM_DESTROY:
        if (w) {
            w->closingPending = false;
            if (w->view) {
                agave_webview_destroy(w->view);
                w->view = NULL;
            }

            w->hwnd = NULL;
            if (w->hIcon) {
                DestroyIcon(w->hIcon);
                w->hIcon = NULL;
            }
            if (w->backgroundBrush) {
                DeleteObject(w->backgroundBrush);
                w->backgroundBrush = NULL;
            }
            invalidateWindowFsResources(w->id);
            invalidateWindowServiceResources(w->id);
            queueWindowEvent(w, "closed");
            if (g.newStyle) {
                if (g.quitState == QuitQuitting)
                    quitRemovePendingSource(w->id);
                if (g.quitState == QuitRunning) {
                    bool anyAlive = false;
                    for (size_t i = 0; i < g.windows.size(); ++i) {
                        if (g.windows[i] && g.windows[i]->hwnd) {
                            anyAlive = true;
                            break;
                        }
                    }
                    if (!anyAlive)
                        requestQuit("last-window-closed");
                }
            } else {
                g.lastWindowClosedTick = GetTickCount();
            }
        }
        return 0;

    default:
        break;
    }

    return DefWindowProcW(hwnd, message, wParam, lParam);
}

/* ------------------------------------------------------------------------- */
/* preload bundle                                                            */
/* ------------------------------------------------------------------------- */

static bool buildPreloadBundle(const std::string& appPreloadUtf8, std::string* outBundle)
{
    std::string bridge;
    std::string appPreload;

    if (!readFileAnsi(joinPath(g.runtimeDir, "view_bridge.js"), &bridge) || bridge.empty()) {
        appLog("runtime view_bridge.js missing");
        return false;
    }

    if (!appPreloadUtf8.empty()) {
        if (!readFileWide(utf8ToWide(appPreloadUtf8), &appPreload) || appPreload.empty()) {
            appLog("app preload not readable: %s", appPreloadUtf8.c_str());
            return false;
        }
    }

    std::string bundle = bridge;
    bundle += "\n;\n";
    bundle += appPreload;
    bundle += "\n";

    /* Keep the merged bootstrap in memory and hand it to the view directly;
     * writing it to %TEMP% (or the install dir as fallback) made startup depend
     * on a writable filesystem and was observed failing with access denied. */
    *outBundle = bundle;
    return true;
}

/* ------------------------------------------------------------------------- */
/* native API host runtime injection                                         */
/* ------------------------------------------------------------------------- */

static std::string makeHostConfigJson(const std::string& realm, int windowId,
                                      const apphost::CapabilitySet& caps,
                                      const AppWindow* win = NULL)
{
    using apphost::Json;

    Json cfg = Json::makeObject();
    cfg.set("realm", Json::makeString(realm));
    if (windowId > 0)
        cfg.set("windowId", Json::makeNumber(windowId));
    Json app = Json::makeObject();
    app.set("id", Json::makeString(g.manifest.id));
    app.set("name", Json::makeString(g.manifest.name));
    app.set("version", Json::makeString(g.manifest.version));
    app.set("apiVersion", Json::makeNumber(g.manifest.apiVersion));
    app.set("singleInstance", Json::makeBool(g.manifest.singleInstance));
    Json args = Json::makeArray();
    for (size_t i = 0; i < g.launchArgs.size(); ++i)
        args.push(Json::makeString(g.launchArgs[i]));
    app.set("args", args);
    cfg.set("app", app);
    if (win && windowId > 0) {
        Json w = Json::makeObject();
        w.set("id", Json::makeNumber(win->id));
        w.set("title", Json::makeString(win->title));
        w.set("width", Json::makeNumber(win->width));
        w.set("height", Json::makeNumber(win->height));
        w.set("frame", Json::makeString(windowFrameName(win->shape)));
        Json st = Json::makeObject();
        st.set("minimized", Json::makeBool(win->minimized));
        st.set("maximized", Json::makeBool(win->hwnd ? IsZoomed(win->hwnd) != 0
                                                     : win->lastMaximized != 0));
        st.set("fullscreen", Json::makeBool(win->fullscreen));
        st.set("focused", Json::makeBool(win->focused));
        st.set("visible", Json::makeBool(win->shown));
        st.set("closed", Json::makeBool(false));
        w.set("state", st);
        cfg.set("window", w);
    }
    cfg.set("capabilities", caps.raw);
    if (g.manifest.hasWeb) {
        Json web = Json::makeObject();
        web.set("origin", Json::makeString(g.webOrigin.empty()
            ? std::string(kVirtualOrigin) : g.webOrigin));
        cfg.set("web", web);
    }
    cfg.set("testApi", Json::makeBool(g.hostTestApi));
    return cfg.dump();
}

static bool injectHostIntoView(AppWindow* w)
{
    if (!w || !w->view)
        return false;

    std::string hostJs;
    std::string hostPath = joinPath(g.runtimeDir, "host\\host.js");
    if (!readFileAnsi(hostPath, &hostJs) || hostJs.empty()) {
        appLog("runtime host/host.js missing: %s", hostPath.c_str());
        return false;
    }

    apphost::CapabilitySet caps;
    std::string capsJson = w->capabilitiesJson.empty()
        ? g.manifest.capabilities.raw.dump() : w->capabilitiesJson;
    std::string perr;
    if (!apphost::parseJson(capsJson, &caps.raw, &perr) || !caps.raw.isObject()) {
        appLog("window %d capability JSON invalid: %s", w->id, perr.c_str());
        return false;
    }

    std::string source = "globalThis.__agaveHostConfig = " +
        makeHostConfigJson("view", w->id, caps, w) + ";\n" + hostJs;
    int rc = agave_webview_set_preload_source(w->view, source.c_str(), 1);
    if (rc != AGW_CMD_OK) {
        appLog("window %d host preload not queued (%d)", w->id, rc);
        return false;
    }
    appLog("host runtime injected window=%d caps=%s", w->id, capsJson.c_str());
    return true;
}

/* ------------------------------------------------------------------------- */
/* per-app private paths (M2)                                                */
/* ------------------------------------------------------------------------- */

static bool ensureDirExists(const std::string& dir)
{
    std::wstring wide = utf8ToWide(dir);
    if (wide.empty())
        return false;
    int rc = SHCreateDirectoryExW(NULL, wide.c_str(), NULL);
    if (rc == ERROR_SUCCESS || rc == ERROR_ALREADY_EXISTS || rc == ERROR_FILE_EXISTS)
        return true;
    appLog("cannot create directory %s (err=%d)", dir.c_str(), rc);
    return false;
}

static bool prepareAppPaths(std::string* error)
{
    if (g.pathsReady)
        return true;

    std::string base;
    const char* overrideRoot = getenv("AGAVE_HOST_PATHS_ROOT");
    if (overrideRoot && overrideRoot[0]) {
        base = overrideRoot;
    } else {
        wchar_t* known = NULL;
        HRESULT hr = SHGetKnownFolderPath(FOLDERID_LocalAppData, KF_FLAG_CREATE, NULL, &known);
        if (FAILED(hr) || !known) {
            if (error)
                *error = "cannot resolve LocalAppData for host.paths";
            if (known)
                CoTaskMemFree(known);
            return false;
        }
        base = wideToUtf8(known);
        CoTaskMemFree(known);
    }

    std::string root = joinPath(base, g.manifest.id);
    static const char* subdirs[] = { "data", "cache", "logs", "temp", "resources" };
    for (size_t i = 0; i < sizeof(subdirs) / sizeof(subdirs[0]); ++i) {
        if (!ensureDirExists(joinPath(root, subdirs[i]))) {
            if (error)
                *error = "cannot create host.paths directory: " + joinPath(root, subdirs[i]);
            return false;
        }
    }

    std::string probe = joinPath(root, ".write_probe");
    HANDLE f = CreateFileW(utf8ToWide(probe).c_str(), GENERIC_WRITE, 0, NULL,
                           CREATE_ALWAYS, FILE_ATTRIBUTE_TEMPORARY, NULL);
    if (f == INVALID_HANDLE_VALUE) {
        if (error)
            *error = "host.paths directory is not writable: " + root;
        return false;
    }
    DWORD written = 0;
    WriteFile(f, "ok", 2, &written, NULL);
    CloseHandle(f);
    DeleteFileW(utf8ToWide(probe).c_str());

    g.pathsRoot = root;
    g.pathsReady = true;
    appLog("host.paths root=%s", root.c_str());
    return true;
}

static std::string appPathFor(const std::string& name)
{
    if (!g.pathsReady || g.pathsRoot.empty())
        return std::string();
    return joinPath(g.pathsRoot, name);
}

static apphost::Json windowStateJson(const AppWindow* w)
{
    using apphost::Json;
    Json st = Json::makeObject();
    st.set("id", Json::makeNumber(w->id));
    st.set("title", Json::makeString(w->title));
    st.set("width", Json::makeNumber(w->width));
    st.set("height", Json::makeNumber(w->height));
    st.set("frame", Json::makeString(windowFrameName(w->shape)));
    st.set("minimized", Json::makeBool(w->minimized));
    st.set("maximized", Json::makeBool(w->hwnd ? IsZoomed(w->hwnd) != 0
                                               : w->lastMaximized != 0));
    st.set("fullscreen", Json::makeBool(w->fullscreen));
    st.set("focused", Json::makeBool(w->focused));
    st.set("visible", Json::makeBool(w->shown));
    st.set("closed", Json::makeBool(w->hwnd == NULL));
    return st;
}

static apphost::Json windowHandleDescriptor(const AppWindow* w)
{
    using apphost::Json;
    Json d = Json::makeObject();
    d.set("id", Json::makeNumber(w->id));
    d.set("windowId", Json::makeNumber(w->id));
    d.set("title", Json::makeString(w->title));
    d.set("frame", Json::makeString(windowFrameName(w->shape)));
    d.set("state", windowStateJson(w));
    return d;
}

static void setWindowFullscreen(AppWindow* w, bool enable)
{
    if (!w || !w->hwnd || w->fullscreen == enable)
        return;

    if (enable) {
        w->savedStyle = (LONG)GetWindowLongPtrW(w->hwnd, GWL_STYLE);
        w->savedExStyle = (LONG)GetWindowLongPtrW(w->hwnd, GWL_EXSTYLE);
        GetWindowRect(w->hwnd, &w->savedRect);

        HMONITOR monitor = MonitorFromWindow(w->hwnd, MONITOR_DEFAULTTONEAREST);
        MONITORINFO mi;
        memset(&mi, 0, sizeof(mi));
        mi.cbSize = sizeof(mi);
        if (!monitor || !GetMonitorInfoW(monitor, &mi))
            return;

        LONG newStyle = (w->savedStyle & ~(WS_OVERLAPPEDWINDOW | WS_CAPTION | WS_THICKFRAME |
                                           WS_MINIMIZEBOX | WS_MAXIMIZEBOX | WS_SYSMENU)) | WS_POPUP;
        SetWindowLongPtrW(w->hwnd, GWL_STYLE, newStyle);
        SetWindowPos(w->hwnd, HWND_TOP, mi.rcMonitor.left, mi.rcMonitor.top,
                     mi.rcMonitor.right - mi.rcMonitor.left,
                     mi.rcMonitor.bottom - mi.rcMonitor.top,
                     SWP_NOOWNERZORDER | SWP_FRAMECHANGED);
        w->fullscreen = true;
        queueWindowEvent(w, "enter-fullscreen");
    } else {
        SetWindowLongPtrW(w->hwnd, GWL_STYLE, w->savedStyle);
        SetWindowLongPtrW(w->hwnd, GWL_EXSTYLE, w->savedExStyle);
        SetWindowPos(w->hwnd, NULL, w->savedRect.left, w->savedRect.top,
                     w->savedRect.right - w->savedRect.left,
                     w->savedRect.bottom - w->savedRect.top,
                     SWP_NOZORDER | SWP_NOACTIVATE | SWP_FRAMECHANGED);
        w->fullscreen = false;
        queueWindowEvent(w, "leave-fullscreen");
    }
}

static void setWindowTitle(AppWindow* w, const std::string& title)
{
    if (!w || !w->hwnd)
        return;
    w->title = title;
    w->titleExplicit = true;
    SetWindowTextW(w->hwnd, utf8ToWide(title).c_str());
    apphost::Json extra = apphost::Json::makeObject();
    extra.set("title", apphost::Json::makeString(title));
    queueWindowEventData(w, "title", &extra);
}

/* ------------------------------------------------------------------------- */
/* host.secrets (M3): DPAPI-wrapped per-app key + AES-256-GCM entries        */
/* ------------------------------------------------------------------------- */

static bool readFileBytesAt(const std::string& path, std::vector<unsigned char>* out,
                            bool* exists)
{
    if (exists)
        *exists = false;
    HANDLE f = CreateFileW(utf8ToWide(path).c_str(), GENERIC_READ,
                           FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE,
                           NULL, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, NULL);
    if (f == INVALID_HANDLE_VALUE) {
        DWORD err = GetLastError();
        if (err == ERROR_FILE_NOT_FOUND || err == ERROR_PATH_NOT_FOUND)
            return true;
        return false;
    }
    if (exists)
        *exists = true;
    LARGE_INTEGER size;
    if (!GetFileSizeEx(f, &size) || size.QuadPart < 0 || size.QuadPart > 8 * 1024 * 1024) {
        CloseHandle(f);
        return false;
    }
    out->resize((size_t)size.QuadPart);
    size_t got = 0;
    while (got < out->size()) {
        DWORD chunk = 0;
        DWORD want = (DWORD)((out->size() - got) > 65536 ? 65536 : (out->size() - got));
        if (!ReadFile(f, &(*out)[got], want, &chunk, NULL) || chunk == 0)
            break;
        got += chunk;
    }
    CloseHandle(f);
    out->resize(got);
    return true;
}

static bool writeFileAtomicWide(const std::string& path,
                                const std::vector<unsigned char>& data)
{
    std::string tmp = path + ".tmp." + std::to_string((unsigned long)GetCurrentProcessId());
    HANDLE f = CreateFileW(utf8ToWide(tmp).c_str(), GENERIC_WRITE, 0, NULL,
                           CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, NULL);
    if (f == INVALID_HANDLE_VALUE)
        return false;
    size_t off = 0;
    bool ok = true;
    while (off < data.size()) {
        DWORD want = (DWORD)((data.size() - off) > 65536 ? 65536 : (data.size() - off));
        DWORD written = 0;
        if (!WriteFile(f, &data[off], want, &written, NULL) || written == 0) {
            ok = false;
            break;
        }
        off += written;
    }
    if (ok)
        ok = FlushFileBuffers(f) != 0;
    CloseHandle(f);
    if (!ok) {
        DeleteFileW(utf8ToWide(tmp).c_str());
        return false;
    }
    if (!MoveFileExW(utf8ToWide(tmp).c_str(), utf8ToWide(path).c_str(),
                     MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH)) {
        DeleteFileW(utf8ToWide(tmp).c_str());
        return false;
    }
    return true;
}

static bool writeFileAtomicString(const std::string& path, const std::string& text)
{
    std::vector<unsigned char> bytes(text.begin(), text.end());
    return writeFileAtomicWide(path, bytes);
}

static bool randomBytes(size_t count, std::vector<unsigned char>* out)
{
    out->resize(count);
    if (count == 0)
        return true;
    return BCryptGenRandom(NULL, out->data(), (ULONG)count,
                           BCRYPT_USE_SYSTEM_PREFERRED_RNG) == 0;
}

static std::string bytesToBase64(const std::vector<unsigned char>& data)
{
    static const char tbl[] = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";
    std::string out;
    size_t i = 0;
    while (i + 2 < data.size()) {
        unsigned v = ((unsigned)data[i] << 16) | ((unsigned)data[i + 1] << 8) | data[i + 2];
        out.push_back(tbl[(v >> 18) & 63]);
        out.push_back(tbl[(v >> 12) & 63]);
        out.push_back(tbl[(v >> 6) & 63]);
        out.push_back(tbl[v & 63]);
        i += 3;
    }
    if (i < data.size()) {
        unsigned v = (unsigned)data[i] << 16;
        if (i + 1 < data.size())
            v |= (unsigned)data[i + 1] << 8;
        out.push_back(tbl[(v >> 18) & 63]);
        out.push_back(tbl[(v >> 12) & 63]);
        out.push_back(i + 1 < data.size() ? tbl[(v >> 6) & 63] : '=');
        out.push_back('=');
    }
    return out;
}

static bool bytesFromBase64(const std::string& text, std::vector<unsigned char>* out)
{
    out->clear();
    int buf[4];
    int n = 0;
    for (size_t i = 0; i < text.size(); ++i) {
        char c = text[i];
        if (c == '=' || c == '\r' || c == '\n' || c == ' ' || c == '\t')
            continue;
        int v = -1;
        if (c >= 'A' && c <= 'Z') v = c - 'A';
        else if (c >= 'a' && c <= 'z') v = c - 'a' + 26;
        else if (c >= '0' && c <= '9') v = c - '0' + 52;
        else if (c == '+') v = 62;
        else if (c == '/') v = 63;
        if (v < 0)
            return false;
        buf[n++] = v;
        if (n == 4) {
            unsigned x = ((unsigned)buf[0] << 18) | ((unsigned)buf[1] << 12) |
                         ((unsigned)buf[2] << 6) | (unsigned)buf[3];
            out->push_back((unsigned char)((x >> 16) & 0xff));
            out->push_back((unsigned char)((x >> 8) & 0xff));
            out->push_back((unsigned char)(x & 0xff));
            n = 0;
        }
    }
    if (n == 1)
        return false;
    if (n == 2) {
        out->push_back((unsigned char)((buf[0] << 2) | (buf[1] >> 4)));
    } else if (n == 3) {
        out->push_back((unsigned char)((buf[0] << 2) | (buf[1] >> 4)));
        out->push_back((unsigned char)(((buf[1] & 15) << 4) | (buf[2] >> 2)));
    }
    return true;
}

static bool dpapiProtectBytes(const std::vector<unsigned char>& in,
                              const std::string& entropyText,
                              std::vector<unsigned char>* out)
{
    std::vector<unsigned char> entropy(entropyText.begin(), entropyText.end());
    DATA_BLOB dataIn;
    dataIn.pbData = in.empty() ? NULL : (BYTE*)&in[0];
    dataIn.cbData = (DWORD)in.size();
    DATA_BLOB ent;
    ent.pbData = entropy.empty() ? NULL : (BYTE*)&entropy[0];
    ent.cbData = (DWORD)entropy.size();
    DATA_BLOB outBlob;
    memset(&outBlob, 0, sizeof(outBlob));
    if (!CryptProtectData(&dataIn, L"agave app_host secret key", &ent, NULL, NULL,
                          CRYPTPROTECT_UI_FORBIDDEN, &outBlob))
        return false;
    out->assign(outBlob.pbData, outBlob.pbData + outBlob.cbData);
    LocalFree(outBlob.pbData);
    return true;
}

static bool dpapiUnprotectBytes(const std::vector<unsigned char>& in,
                                const std::string& entropyText,
                                std::vector<unsigned char>* out)
{
    DATA_BLOB dataIn;
    dataIn.pbData = in.empty() ? NULL : (BYTE*)&in[0];
    dataIn.cbData = (DWORD)in.size();
    std::vector<unsigned char> entropy(entropyText.begin(), entropyText.end());
    DATA_BLOB ent;
    ent.pbData = entropy.empty() ? NULL : (BYTE*)&entropy[0];
    ent.cbData = (DWORD)entropy.size();
    DATA_BLOB outBlob;
    memset(&outBlob, 0, sizeof(outBlob));
    if (!CryptUnprotectData(&dataIn, NULL, &ent, NULL, NULL,
                            CRYPTPROTECT_UI_FORBIDDEN, &outBlob))
        return false;
    out->assign(outBlob.pbData, outBlob.pbData + outBlob.cbData);
    LocalFree(outBlob.pbData);
    return true;
}

static std::string secretsDirPath()
{
    return joinPath(appPathFor("data"), "secrets");
}

static std::string secretsKeyPath()
{
    return joinPath(secretsDirPath(), "key.dat");
}

static std::string secretsStorePath()
{
    return joinPath(secretsDirPath(), "secrets.v1.json");
}

static bool loadSecretsKeyIfExists(std::vector<unsigned char>* key, bool* exists,
                                   std::string* errMsg)
{
    *exists = false;
    std::vector<unsigned char> raw;
    bool present = false;
    std::string path = secretsKeyPath();
    if (!readFileBytesAt(path, &raw, &present)) {
        if (errMsg) *errMsg = "cannot read secrets key";
        return false;
    }
    if (!present)
        return true;
    *exists = true;
    if (raw.size() < 5 || memcmp(raw.data(), "AGK1", 4) != 0) {
        if (errMsg) *errMsg = "secrets key file is malformed";
        return false;
    }
    std::vector<unsigned char> blob(raw.begin() + 4, raw.end());
    std::string entropy = "AgaveAppSecrets|" + g.manifest.id;
    if (!dpapiUnprotectBytes(blob, entropy, key) || key->size() != 32) {
        if (errMsg) *errMsg = "secrets key cannot be decrypted for this user/app";
        return false;
    }
    return true;
}

static bool createSecretsKey(std::vector<unsigned char>* key, std::string* errMsg)
{
    if (!ensureDirExists(secretsDirPath())) {
        if (errMsg) *errMsg = "cannot create secrets directory";
        return false;
    }
    if (!randomBytes(32, key)) {
        if (errMsg) *errMsg = "cannot generate secrets key";
        return false;
    }
    std::string entropy = "AgaveAppSecrets|" + g.manifest.id;
    std::vector<unsigned char> blob;
    if (!dpapiProtectBytes(*key, entropy, &blob)) {
        if (errMsg) *errMsg = "DPAPI protect failed";
        return false;
    }
    std::vector<unsigned char> fileBytes;
    fileBytes.push_back('A'); fileBytes.push_back('G'); fileBytes.push_back('K'); fileBytes.push_back('1');
    fileBytes.insert(fileBytes.end(), blob.begin(), blob.end());
    if (!writeFileAtomicWide(secretsKeyPath(), fileBytes)) {
        if (errMsg) *errMsg = "cannot write secrets key";
        return false;
    }
    return true;
}

static bool loadSecretsStoreIfExists(apphost::Json* root, bool* exists,
                                     std::string* errMsg)
{
    *exists = false;
    std::vector<unsigned char> raw;
    bool present = false;
    std::string path = secretsStorePath();
    if (!readFileBytesAt(path, &raw, &present)) {
        if (errMsg) *errMsg = "cannot read secrets store";
        return false;
    }
    if (!present) {
        *root = apphost::Json::makeObject();
        root->set("version", apphost::Json::makeNumber(1));
        root->set("appId", apphost::Json::makeString(g.manifest.id));
        root->set("entries", apphost::Json::makeObject());
        return true;
    }
    *exists = true;
    std::string text(raw.begin(), raw.end());
    apphost::Json parsed;
    std::string perr;
    if (!apphost::parseJson(text, &parsed, &perr) || !parsed.isObject()) {
        if (errMsg) *errMsg = "secrets store is not valid JSON";
        return false;
    }
    const apphost::Json* version = parsed.find("version");
    if (!version || !version->isNumber() || (int)version->number != 1) {
        if (errMsg) *errMsg = "unsupported secrets store version";
        return false;
    }
    const apphost::Json* appId = parsed.find("appId");
    if (!appId || !appId->isString() || appId->string != g.manifest.id) {
        if (errMsg) *errMsg = "secrets store belongs to another app";
        return false;
    }
    const apphost::Json* entries = parsed.find("entries");
    if (!entries || !entries->isObject()) {
        if (errMsg) *errMsg = "secrets store entries are malformed";
        return false;
    }
    *root = parsed;
    return true;
}

static bool saveSecretsStore(const apphost::Json& root, std::string* errMsg)
{
    if (!ensureDirExists(secretsDirPath())) {
        if (errMsg) *errMsg = "cannot create secrets directory";
        return false;
    }
    if (!writeFileAtomicString(secretsStorePath(), root.dump())) {
        if (errMsg) *errMsg = "cannot write secrets store";
        return false;
    }
    return true;
}

static bool aesGcmCrypt(bool encrypt, const std::vector<unsigned char>& key,
                        const std::vector<unsigned char>& nonce,
                        const std::vector<unsigned char>& aad,
                        const std::vector<unsigned char>& input,
                        std::vector<unsigned char>* outputWithTag)
{
    if (key.size() != 32 || nonce.size() != 12)
        return false;

    BCRYPT_ALG_HANDLE alg = NULL;
    if (BCryptOpenAlgorithmProvider(&alg, BCRYPT_AES_ALGORITHM, NULL, 0) != 0)
        return false;
    bool ok = false;
    BCRYPT_KEY_HANDLE hkey = NULL;
    std::vector<unsigned char> keyObject;
    do {
        if (BCryptSetProperty(alg, BCRYPT_CHAINING_MODE,
                              (PUCHAR)BCRYPT_CHAIN_MODE_GCM,
                              (ULONG)sizeof(BCRYPT_CHAIN_MODE_GCM), 0) != 0)
            break;
        ULONG objLen = 0, got = 0;
        if (BCryptGetProperty(alg, BCRYPT_OBJECT_LENGTH, (PUCHAR)&objLen,
                              sizeof(objLen), &got, 0) != 0)
            break;
        keyObject.resize(objLen);
        if (BCryptGenerateSymmetricKey(alg, &hkey, keyObject.empty() ? NULL : &keyObject[0],
                                       objLen, (PUCHAR)&key[0], (ULONG)key.size(), 0) != 0)
            break;

        const size_t tagLen = 16;
        if (encrypt) {
            std::vector<unsigned char> cipher(input.size() ? input.size() : 1, 0);
            std::vector<unsigned char> tag(tagLen, 0);
            BCRYPT_AUTHENTICATED_CIPHER_MODE_INFO info;
            BCRYPT_INIT_AUTH_MODE_INFO(info);
            info.pbNonce = (PUCHAR)&nonce[0];
            info.cbNonce = (ULONG)nonce.size();
            info.pbAuthData = aad.empty() ? NULL : (PUCHAR)&aad[0];
            info.cbAuthData = (ULONG)aad.size();
            info.pbTag = &tag[0];
            info.cbTag = (ULONG)tagLen;
            ULONG outLen = 0;
            NTSTATUS st = BCryptEncrypt(hkey, input.empty() ? NULL : (PUCHAR)&input[0],
                                        (ULONG)input.size(), &info, NULL, 0,
                                        &cipher[0], (ULONG)cipher.size(), &outLen, 0);
            if (st != 0)
                break;
            cipher.resize(input.empty() ? 0 : outLen);
            outputWithTag->assign(cipher.begin(), cipher.end());
            outputWithTag->insert(outputWithTag->end(), tag.begin(), tag.end());
            ok = true;
        } else {
            if (input.size() < tagLen)
                break;
            size_t ctLen = input.size() - tagLen;
            std::vector<unsigned char> cipher(input.begin(), input.begin() + ctLen);
            std::vector<unsigned char> tag(input.end() - tagLen, input.end());
            std::vector<unsigned char> plain(ctLen ? ctLen : 1, 0);
            BCRYPT_AUTHENTICATED_CIPHER_MODE_INFO info;
            BCRYPT_INIT_AUTH_MODE_INFO(info);
            info.pbNonce = (PUCHAR)&nonce[0];
            info.cbNonce = (ULONG)nonce.size();
            info.pbAuthData = aad.empty() ? NULL : (PUCHAR)&aad[0];
            info.cbAuthData = (ULONG)aad.size();
            info.pbTag = &tag[0];
            info.cbTag = (ULONG)tagLen;
            ULONG outLen = 0;
            NTSTATUS st = BCryptDecrypt(hkey, ctLen ? &cipher[0] : NULL, (ULONG)ctLen,
                                        &info, NULL, 0, &plain[0], (ULONG)plain.size(),
                                        &outLen, 0);
            if (st != 0)
                break;
            plain.resize(ctLen ? outLen : 0);
            *outputWithTag = plain;
            ok = true;
        }
    } while (0);
    if (hkey)
        BCryptDestroyKey(hkey);
    if (alg)
        BCryptCloseAlgorithmProvider(alg, 0);
    return ok;
}

static bool secretsKeyValid(const std::string& key, std::string* errMsg)
{
    if (key.empty() || key.size() > 512) {
        if (errMsg) *errMsg = "secret key must be a non-empty string (<= 512 bytes)";
        return false;
    }
    return true;
}

static std::string secretsAad(const std::string& entryKey)
{
    return std::string("agave-host-secrets:v1|") + g.manifest.id + "|" + entryKey;
}

static bool verifySecretsStoreEntries(const apphost::Json& store, bool keyExists,
                                      const std::vector<unsigned char>& key,
                                      std::string* errMsg)
{
    const apphost::Json* entries = store.find("entries");
    if (!entries || !entries->isObject()) {
        if (errMsg) *errMsg = "secrets store entries are malformed";
        return false;
    }
    for (size_t i = 0; i < entries->props.size(); ++i) {
        const std::string& entryKey = entries->props[i].first;
        const apphost::Json& entry = entries->props[i].second;
        if (!entry.isObject()) {
            if (errMsg) *errMsg = "secret entry is malformed";
            return false;
        }
        const apphost::Json* nonceB64 = entry.find("nonce");
        const apphost::Json* ctB64 = entry.find("ciphertext");
        std::vector<unsigned char> nonce, cipherWithTag, plain;
        if (!nonceB64 || !nonceB64->isString() || !ctB64 || !ctB64->isString() ||
            !bytesFromBase64(nonceB64->string, &nonce) ||
            !bytesFromBase64(ctB64->string, &cipherWithTag) || nonce.size() != 12) {
            if (errMsg) *errMsg = "secret entry encoding is malformed";
            return false;
        }
        if (!keyExists || key.size() != 32) {
            if (errMsg) *errMsg = "secrets key is missing for existing entries";
            return false;
        }
        std::string aad = secretsAad(entryKey);
        std::vector<unsigned char> aadBytes(aad.begin(), aad.end());
        if (!aesGcmCrypt(false, key, nonce, aadBytes, cipherWithTag, &plain)) {
            if (errMsg) *errMsg = "secret entry failed authentication";
            return false;
        }
    }
    return true;
}

/* ------------------------------------------------------------------------- */
/* host.dialog + host.fs (M4): native dialogs, sandboxed handles, watchers   */
/* ------------------------------------------------------------------------- */

static std::string fsLowerAscii(std::string s)
{
    for (size_t i = 0; i < s.size(); ++i) {
        if (s[i] == '/')
            s[i] = '\\';
        if (s[i] >= 'A' && s[i] <= 'Z')
            s[i] = (char)(s[i] - 'A' + 'a');
    }
    return s;
}

static bool fsPathWithinRoot(const std::string& canonTarget, const std::string& canonRoot,
                             bool allowEqual)
{
    std::string t = fsLowerAscii(canonTarget);
    std::string r = fsLowerAscii(canonRoot);
    while (r.size() > 1 && r[r.size() - 1] == '\\' && r.size() > 4)
        r.erase(r.size() - 1);
    if (t == r)
        return allowEqual;
    if (r.empty())
        return false;
    if (r[r.size() - 1] == '\\')
        return t.compare(0, r.size(), r) == 0;
    if (t.size() <= r.size())
        return false;
    return t.compare(0, r.size(), r) == 0 && t[r.size()] == '\\';
}

static bool fsFinalPathFromHandle(HANDLE h, std::string* out)
{
    std::wstring buf(1024, L'\0');
    for (;;) {
        DWORD n = GetFinalPathNameByHandleW(h, &buf[0], (DWORD)buf.size(),
                                            FILE_NAME_NORMALIZED | VOLUME_NAME_DOS);
        if (n == 0)
            return false;
        if (n < buf.size()) {
            buf.resize(n);
            *out = wideToUtf8(buf);
            return true;
        }
        if (n > 32768)
            return false;
        buf.resize((size_t)n + 1);
    }
}

static bool fsCanonicalExisting(const std::string& path, std::string* canonOut)
{
    HANDLE h = CreateFileW(utf8ToWide(path).c_str(), FILE_READ_ATTRIBUTES,
                           FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE,
                           NULL, OPEN_EXISTING, FILE_FLAG_BACKUP_SEMANTICS, NULL);
    if (h == INVALID_HANDLE_VALUE)
        return false;
    bool ok = fsFinalPathFromHandle(h, canonOut);
    CloseHandle(h);
    return ok;
}

static bool fsSplitParentLeaf(const std::string& path, std::string* parent, std::string* leaf)
{
    size_t pos = path.find_last_of("\\/");
    if (pos == std::string::npos || pos == 0)
        return false;
    std::string p = path.substr(0, pos);
    std::string l = path.substr(pos + 1);
    if (p.empty() || l.empty() || l == "." || l == "..")
        return false;
    *parent = p;
    *leaf = l;
    return true;
}

static bool fsCanonicalLoose(const std::string& path, std::string* canonOut)
{
    DWORD attr = GetFileAttributesW(utf8ToWide(path).c_str());
    if (attr != INVALID_FILE_ATTRIBUTES)
        return fsCanonicalExisting(path, canonOut);
    std::string parent, leaf;
    if (!fsSplitParentLeaf(path, &parent, &leaf))
        return false;
    std::string pcanon;
    if (!fsCanonicalExisting(parent, &pcanon))
        return false;
    if (!pcanon.empty() && pcanon[pcanon.size() - 1] == '\\')
        *canonOut = pcanon + leaf;
    else
        *canonOut = pcanon + "\\" + leaf;
    return true;
}

static FsHandle* findFsHandle(int id)
{
    for (size_t i = 0; i < g.fsHandles.size(); ++i) {
        if (g.fsHandles[i].id == id)
            return &g.fsHandles[i];
    }
    return NULL;
}

static FsHandle* fsAddHandle(bool appRealm, int windowId, const std::string& kind,
                             const std::string& displayPath, const std::string& rootCanon,
                             const std::string& name)
{
    FsHandle h;
    h.id = g.nextFsHandleId++;
    h.appRealm = appRealm;
    h.windowId = windowId;
    h.kind = kind;
    h.displayPath = displayPath;
    h.rootCanon = rootCanon;
    h.name = name;
    g.fsHandles.push_back(h);
    return &g.fsHandles.back();
}

static apphost::Json fsHandleDescriptor(const FsHandle& h)
{
    using apphost::Json;
    Json d = Json::makeObject();
    d.set("id", Json::makeNumber(h.id));
    d.set("kind", Json::makeString(h.kind));
    d.set("path", Json::makeString(h.displayPath));
    d.set("name", Json::makeString(h.name));
    d.set("readOnly", Json::makeBool(h.readOnly));
    return d;
}

enum FsResolveStatus {
    FS_RESOLVE_OK = 0,
    FS_RESOLVE_BAD_ARG,
    FS_RESOLVE_CAPABILITY,
    FS_RESOLVE_NOT_FOUND,
    FS_RESOLVE_IO
};

/* Resolves an optional relative path against a handle root. For a file handle
 * only the handle's own path is allowed. For a directory handle every resolved
 * target (including through junctions/symlinks) must stay inside the handle's
 * canonical root; ".." and absolute/drive paths are rejected before IO. */
static FsResolveStatus fsResolveTarget(const FsHandle& h, const apphost::Json* relArg,
                                       bool forWrite, std::string* displayOut,
                                       std::string* canonOut, std::string* relNormOut,
                                       std::string* errMsg)
{
    using apphost::Json;
    std::string rel;
    if (relArg && !relArg->isNull()) {
        if (!relArg->isString()) {
            if (errMsg) *errMsg = "relative path must be a string";
            return FS_RESOLVE_BAD_ARG;
        }
        rel = relArg->string;
    }
    if (relNormOut)
        relNormOut->clear();

    if (h.kind == "file") {
        if (!rel.empty()) {
            if (errMsg) *errMsg = "file handle does not accept a relative path";
            return FS_RESOLVE_BAD_ARG;
        }
        *displayOut = h.displayPath;
        *canonOut = h.rootCanon;
        return FS_RESOLVE_OK;
    }

    std::string relNorm;
    std::string segs;
    size_t start = 0;
    if (!rel.empty()) {
        if (rel[0] == '/' || rel[0] == '\\') {
            if (errMsg) *errMsg = "absolute path is not allowed";
            return FS_RESOLVE_CAPABILITY;
        }
    }
    while (start <= rel.size()) {
        size_t slash = rel.find_first_of("/\\", start);
        std::string seg = slash == std::string::npos ? rel.substr(start)
                                                     : rel.substr(start, slash - start);
        if (seg.find(':') != std::string::npos || seg.find('\0') != std::string::npos) {
            if (errMsg) *errMsg = "drive/stream paths are not allowed";
            return FS_RESOLVE_CAPABILITY;
        }
        if (seg == "..") {
            if (errMsg) *errMsg = "path escape ('..') is not allowed";
            return FS_RESOLVE_CAPABILITY;
        }
        if (!seg.empty() && seg != ".") {
            if (!relNorm.empty()) {
                relNorm.push_back('/');
                segs.push_back('\\');
            }
            relNorm += seg;
            segs += seg;
        }
        if (slash == std::string::npos)
            break;
        start = slash + 1;
    }

    if (relNorm.empty()) {
        /* Re-verify the root itself so swapping the selected directory for a
         * junction/symlink after the handle was issued cannot redirect IO. */
        std::string curRoot;
        if (!fsCanonicalExisting(h.displayPath, &curRoot) ||
            fsLowerAscii(curRoot) != fsLowerAscii(h.rootCanon)) {
            if (errMsg) *errMsg = "authorized root changed or is no longer accessible";
            return FS_RESOLVE_CAPABILITY;
        }
        *displayOut = h.displayPath;
        *canonOut = h.rootCanon;
        return FS_RESOLVE_OK;
    }

    std::string display = joinPath(h.displayPath, segs);
    DWORD attr = GetFileAttributesW(utf8ToWide(display).c_str());
    if (attr != INVALID_FILE_ATTRIBUTES) {
        std::string canon;
        if (!fsCanonicalExisting(display, &canon)) {
            if (errMsg) *errMsg = "cannot resolve path: " + relNorm;
            return FS_RESOLVE_IO;
        }
        if (!fsPathWithinRoot(canon, h.rootCanon, true)) {
            if (errMsg) *errMsg = "path escapes authorized root: " + relNorm;
            return FS_RESOLVE_CAPABILITY;
        }
        *displayOut = display;
        *canonOut = canon;
        if (relNormOut) *relNormOut = relNorm;
        return FS_RESOLVE_OK;
    }

    if (!forWrite) {
        if (errMsg) *errMsg = "file not found: " + relNorm;
        return FS_RESOLVE_NOT_FOUND;
    }

    std::string parent, leaf;
    if (!fsSplitParentLeaf(display, &parent, &leaf)) {
        if (errMsg) *errMsg = "invalid target path: " + relNorm;
        return FS_RESOLVE_IO;
    }
    std::string pcanon;
    if (!fsCanonicalExisting(parent, &pcanon)) {
        if (errMsg) *errMsg = "parent directory not found: " + relNorm;
        return FS_RESOLVE_NOT_FOUND;
    }
    if (!fsPathWithinRoot(pcanon, h.rootCanon, true)) {
        if (errMsg) *errMsg = "path escapes authorized root: " + relNorm;
        return FS_RESOLVE_CAPABILITY;
    }
    std::string canon = (!pcanon.empty() && pcanon[pcanon.size() - 1] == '\\')
        ? (pcanon + leaf) : (pcanon + "\\" + leaf);
    *displayOut = display;
    *canonOut = canon;
    if (relNormOut) *relNormOut = relNorm;
    return FS_RESOLVE_OK;
}

static bool fsOpenHandleStaysInRoot(HANDLE f, const FsHandle& h, std::string* errMsg)
{
    std::string finalPath;
    if (!fsFinalPathFromHandle(f, &finalPath)) {
        if (errMsg) *errMsg = "cannot verify opened file path";
        return false;
    }
    bool ok = (h.kind == "file")
        ? (fsLowerAscii(finalPath) == fsLowerAscii(h.rootCanon))
        : fsPathWithinRoot(finalPath, h.rootCanon, true);
    if (!ok && errMsg)
        *errMsg = "resolved path escapes authorized root";
    return ok;
}

static long long fsFiletimeToMs(const FILETIME& ft)
{
    ULONGLONG v = ((ULONGLONG)ft.dwHighDateTime << 32) | ft.dwLowDateTime;
    return (long long)(v / 10000ULL) - 11644473600000LL;
}

static const char* fsWinErrorCode(DWORD e)
{
    switch (e) {
    case ERROR_FILE_NOT_FOUND:
    case ERROR_PATH_NOT_FOUND:
    case ERROR_NO_MORE_FILES:
        return "E_NOT_FOUND";
    case ERROR_FILE_EXISTS:
    case ERROR_ALREADY_EXISTS:
        return "E_CONFLICT";
    case ERROR_ACCESS_DENIED:
    case ERROR_PRIVILEGE_NOT_HELD:
        return "E_ACCESS_DENIED";
    case ERROR_SHARING_VIOLATION:
    case ERROR_LOCK_VIOLATION:
        return "E_IN_USE";
    case ERROR_WRITE_PROTECT:
        return "E_READ_ONLY";
    case ERROR_DISK_FULL:
    case ERROR_HANDLE_DISK_FULL:
        return "E_NO_SPACE";
    case ERROR_INVALID_NAME:
    case ERROR_BAD_PATHNAME:
        return "E_INVALID_NAME";
    case ERROR_FILENAME_EXCED_RANGE:
        return "E_PATH_TOO_LONG";
    default:
        return "E_IO";
    }
}

static void fsSetAttrFields(apphost::Json* j, DWORD attrs)
{
    j->set("readonly", apphost::Json::makeBool((attrs & FILE_ATTRIBUTE_READONLY) != 0));
    j->set("hidden", apphost::Json::makeBool((attrs & FILE_ATTRIBUTE_HIDDEN) != 0));
    j->set("system", apphost::Json::makeBool((attrs & FILE_ATTRIBUTE_SYSTEM) != 0));
    j->set("reparse", apphost::Json::makeBool((attrs & FILE_ATTRIBUTE_REPARSE_POINT) != 0));
}

static bool fsStatJson(const std::string& displayPath, apphost::Json* out, std::string* errMsg)
{
    using apphost::Json;
    WIN32_FILE_ATTRIBUTE_DATA data;
    memset(&data, 0, sizeof(data));
    if (!GetFileAttributesExW(utf8ToWide(displayPath).c_str(), GetFileExInfoStandard, &data)) {
        if (errMsg) *errMsg = "cannot stat path";
        return false;
    }
    bool isDir = (data.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) != 0;
    ULONGLONG size = ((ULONGLONG)data.nFileSizeHigh << 32) | data.nFileSizeLow;
    Json j = Json::makeObject();
    j.set("kind", Json::makeString(isDir ? "directory" : "file"));
    j.set("size", Json::makeNumber((double)size));
    j.set("mtimeMs", Json::makeNumber((double)fsFiletimeToMs(data.ftLastWriteTime)));
    j.set("createdMs", Json::makeNumber((double)fsFiletimeToMs(data.ftCreationTime)));
    j.set("accessedMs", Json::makeNumber((double)fsFiletimeToMs(data.ftLastAccessTime)));
    fsSetAttrFields(&j, data.dwFileAttributes);
    *out = j;
    return true;
}

static bool fsListDirJson(const std::string& displayDir, const std::string& relNorm,
                          apphost::Json* out, std::string* errMsg)
{
    using apphost::Json;
    struct Ent {
        std::string name;
        bool isDir;
        double size;
        double mtime;
        double created;
        double accessed;
        DWORD attrs;
    };
    std::vector<Ent> rows;
    WIN32_FIND_DATAW fd;
    std::string pattern = joinPath(displayDir, "*");
    HANDLE find = FindFirstFileW(utf8ToWide(pattern).c_str(), &fd);
    if (find == INVALID_HANDLE_VALUE) {
        if (errMsg) *errMsg = "cannot list directory";
        return false;
    }
    do {
        std::wstring wn(fd.cFileName);
        if (wn == L"." || wn == L"..")
            continue;
        Ent e;
        e.name = wideToUtf8(wn);
        e.attrs = fd.dwFileAttributes;
        e.isDir = (fd.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) != 0;
        e.size = (double)(((ULONGLONG)fd.nFileSizeHigh << 32) | fd.nFileSizeLow);
        e.mtime = (double)fsFiletimeToMs(fd.ftLastWriteTime);
        e.created = (double)fsFiletimeToMs(fd.ftCreationTime);
        e.accessed = (double)fsFiletimeToMs(fd.ftLastAccessTime);
        rows.push_back(e);
    } while (FindNextFileW(find, &fd));
    FindClose(find);

    std::sort(rows.begin(), rows.end(), [](const Ent& a, const Ent& b) {
        return fsLowerAscii(a.name) < fsLowerAscii(b.name);
    });

    Json arr = Json::makeArray();
    for (size_t i = 0; i < rows.size(); ++i) {
        Json e = Json::makeObject();
        std::string relPath = relNorm.empty() ? rows[i].name : relNorm + "/" + rows[i].name;
        e.set("name", Json::makeString(rows[i].name));
        e.set("path", Json::makeString(relPath));
        e.set("kind", Json::makeString(rows[i].isDir ? "directory" : "file"));
        e.set("size", Json::makeNumber(rows[i].size));
        e.set("mtimeMs", Json::makeNumber(rows[i].mtime));
        e.set("createdMs", Json::makeNumber(rows[i].created));
        e.set("accessedMs", Json::makeNumber(rows[i].accessed));
        fsSetAttrFields(&e, rows[i].attrs);
        arr.push(e);
    }
    *out = arr;
    return true;
}

static std::string fsDirSnapshot(const std::string& canonDir)
{
    struct Line {
        std::string name;
        std::string meta;
    };
    std::vector<Line> rows;
    WIN32_FIND_DATAW fd;
    std::string pattern = joinPath(canonDir, "*");
    HANDLE find = FindFirstFileW(utf8ToWide(pattern).c_str(), &fd);
    if (find == INVALID_HANDLE_VALUE)
        return std::string("<missing>");
    do {
        std::wstring wn(fd.cFileName);
        if (wn == L"." || wn == L"..")
            continue;
        Line l;
        l.name = wideToUtf8(wn);
        char buf[128];
        snprintf(buf, sizeof(buf), "|%08lx%08lx|%08lx%08lx|%08lx",
                 (unsigned long)fd.nFileSizeHigh, (unsigned long)fd.nFileSizeLow,
                 (unsigned long)fd.ftLastWriteTime.dwHighDateTime,
                 (unsigned long)fd.ftLastWriteTime.dwLowDateTime,
                 (unsigned long)fd.dwFileAttributes);
        l.meta = buf;
        rows.push_back(l);
    } while (FindNextFileW(find, &fd));
    FindClose(find);
    std::sort(rows.begin(), rows.end(), [](const Line& a, const Line& b) {
        return a.name < b.name;
    });
    std::string snap;
    for (size_t i = 0; i < rows.size(); ++i)
        snap += rows[i].name + rows[i].meta + "\n";
    return snap;
}

static bool fsDecodeWriteData(const apphost::Json* arg, std::string* out, std::string* errMsg)
{
    using apphost::Json;
    if (!arg || !arg->isObject()) {
        if (errMsg) *errMsg = "write expects encoded data {value, encoding}";
        return false;
    }
    const Json* val = arg->find("value");
    const Json* enc = arg->find("encoding");
    if (!val || !val->isString()) {
        if (errMsg) *errMsg = "write data.value must be a string";
        return false;
    }
    std::string encoding = (enc && enc->isString()) ? enc->string : "utf8";
    if (encoding == "utf8") {
        *out = val->string;
    } else if (encoding == "base64") {
        std::vector<unsigned char> bytes;
        if (!bytesFromBase64(val->string, &bytes)) {
            if (errMsg) *errMsg = "write data.value is not valid base64";
            return false;
        }
        out->assign(bytes.begin(), bytes.end());
    } else {
        if (errMsg) *errMsg = "write encoding must be utf8 or base64";
        return false;
    }
    if (out->size() > 32u * 1024u * 1024u) {
        if (errMsg) *errMsg = "write payload exceeds 32MB limit";
        return false;
    }
    return true;
}

/* Native file/folder/save dialogs via IFileDialog (Explorer-style, owned by
 * the requesting window). In test-API runs AGAVE_HOST_TEST_DIALOG selects a
 * deterministic path (a directory, or "cancel") so contract tests do not need
 * to drive a modal UI. */
static bool showHostDialog(HWND owner, const std::string& method, const apphost::Json* opts,
                           std::string* outPath, bool* canceled, std::string* errMsg)
{
    using apphost::Json;
    *canceled = false;
    const char* testSpec = g.hostTestApi ? getenv("AGAVE_HOST_TEST_DIALOG") : NULL;
    if (testSpec && testSpec[0]) {
        if (strcmp(testSpec, "cancel") == 0) {
            *canceled = true;
            return true;
        }
        std::string base = testSpec;
        std::string p;
        if (method == "openFile")
            p = joinPath(base, "selected.txt");
        else if (method == "openFolder")
            p = joinPath(base, "picked");
        else
            p = joinPath(base, "saved.txt");
        if (method != "saveFile") {
            DWORD attr = GetFileAttributesW(utf8ToWide(p).c_str());
            if (attr == INVALID_FILE_ATTRIBUTES) {
                if (errMsg) *errMsg = "test dialog target does not exist: " + p;
                return false;
            }
        }
        *outPath = p;
        return true;
    }

    bool save = (method == "saveFile");
    bool folder = (method == "openFolder");
    IFileDialog* dlg = NULL;
    HRESULT hr = CoCreateInstance(save ? CLSID_FileSaveDialog : CLSID_FileOpenDialog,
                                  NULL, CLSCTX_INPROC_SERVER, IID_IFileDialog,
                                  (void**)&dlg);
    if (FAILED(hr) || !dlg) {
        if (errMsg) *errMsg = "cannot create system file dialog";
        return false;
    }

    bool ok = false;
    DWORD cookieOptions = 0;
    if (SUCCEEDED(dlg->GetOptions(&cookieOptions))) {
        cookieOptions |= FOS_FORCEFILESYSTEM | FOS_PATHMUSTEXIST;
        if (folder)
            cookieOptions |= FOS_PICKFOLDERS;
        else if (save)
            cookieOptions |= FOS_OVERWRITEPROMPT;
        else
            cookieOptions |= FOS_FILEMUSTEXIST;
        dlg->SetOptions(cookieOptions);
    }

    std::vector<std::wstring> filterNames;
    std::vector<std::wstring> filterSpecs;
    std::vector<COMDLG_FILTERSPEC> filterStructs;
    if (opts && opts->isObject()) {
        if (const Json* tv = opts->find("title")) {
            if (tv->isString() && !tv->string.empty())
                dlg->SetTitle(utf8ToWide(tv->string).c_str());
        }
        if (const Json* fv = opts->find("filters")) {
            if (fv->isArray() && !folder) {
                for (size_t i = 0; i < fv->items.size(); ++i) {
                    const Json& f = fv->items[i];
                    if (!f.isObject()) continue;
                    const Json* namev = f.find("name");
                    const Json* exts = f.find("extensions");
                    if (!namev || !namev->isString() || !exts || !exts->isArray())
                        continue;
                    std::string spec;
                    for (size_t k = 0; k < exts->items.size(); ++k) {
                        if (!exts->items[k].isString()) continue;
                        std::string ext = exts->items[k].string;
                        while (!ext.empty() && ext[0] == '.')
                            ext.erase(0, 1);
                        if (ext.empty()) continue;
                        if (!spec.empty()) spec += ";";
                        spec += "*." + ext;
                    }
                    if (spec.empty()) spec = "*.*";
                    filterNames.push_back(utf8ToWide(namev->string));
                    filterSpecs.push_back(utf8ToWide(spec));
                }
            }
        }
        std::string defaultPath;
        if (const Json* dv = opts->find("defaultPath")) {
            if (dv->isString()) defaultPath = dv->string;
        }
        if (!defaultPath.empty()) {
            std::wstring dw = utf8ToWide(defaultPath);
            DWORD attr = GetFileAttributesW(dw.c_str());
            std::wstring folderW;
            std::wstring nameW;
            if (attr != INVALID_FILE_ATTRIBUTES && (attr & FILE_ATTRIBUTE_DIRECTORY)) {
                folderW = dw;
            } else {
                size_t pos = dw.find_last_of(L"\\/");
                if (pos != std::wstring::npos && pos > 0) {
                    folderW = dw.substr(0, pos);
                    nameW = dw.substr(pos + 1);
                }
            }
            if (!folderW.empty()) {
                IShellItem* folderItem = NULL;
                if (SUCCEEDED(SHCreateItemFromParsingName(folderW.c_str(), NULL,
                                                          IID_IShellItem, (void**)&folderItem)) &&
                    folderItem) {
                    dlg->SetFolder(folderItem);
                    if (!folder && !nameW.empty())
                        dlg->SetFileName(nameW.c_str());
                    folderItem->Release();
                }
            }
        }
    }
    filterStructs.reserve(filterNames.size());
    for (size_t i = 0; i < filterNames.size(); ++i) {
        COMDLG_FILTERSPEC fs;
        fs.pszName = filterNames[i].c_str();
        fs.pszSpec = filterSpecs[i].c_str();
        filterStructs.push_back(fs);
    }
    if (!filterStructs.empty())
        dlg->SetFileTypes((UINT)filterStructs.size(), &filterStructs[0]);

    hr = dlg->Show(owner);
    if (hr == HRESULT_FROM_WIN32(ERROR_CANCELLED)) {
        *canceled = true;
        ok = true;
    } else if (SUCCEEDED(hr)) {
        IShellItem* item = NULL;
        hr = dlg->GetResult(&item);
        if (SUCCEEDED(hr) && item) {
            PWSTR psz = NULL;
            hr = item->GetDisplayName(SIGDN_FILESYSPATH, &psz);
            if (SUCCEEDED(hr) && psz) {
                *outPath = wideToUtf8(psz);
                CoTaskMemFree(psz);
                ok = true;
            }
            item->Release();
        }
    }
    if (!ok && errMsg && !*canceled)
        *errMsg = "system file dialog failed";
    dlg->Release();
    return ok;
}

/* ------------------------------------------------------------------------- */
/* window creation / view setup                                              */
/* ------------------------------------------------------------------------- */

static WindowShape windowShapeFromManifest(const apphost::HostManifest& m)
{
    WindowShape shape;
    shape.systemFrame = m.windowFrame == apphost::WindowFrameSystem;
    shape.resizable = m.windowResizable;
    shape.minimizable = m.windowMinimizable;
    shape.maximizable = m.windowMaximizable;
    shape.closable = m.windowClosable;
    return shape;
}

static bool parseWindowShapeOptions(const apphost::Json* opts,
                                    const WindowShape& base,
                                    WindowShape* out,
                                    std::string* error)
{
    WindowShape shape = base;
    if (opts) {
        if (const apphost::Json* frame = opts->find("frame")) {
            if (!frame->isString() ||
                (frame->string != "custom" && frame->string != "system")) {
                if (error)
                    *error = "window.open frame must be \"custom\" or \"system\"";
                return false;
            }
            shape.systemFrame = frame->string == "system";
        }
        struct ShapeBoolField {
            const char* name;
            bool* target;
        };
        ShapeBoolField fields[] = {
            { "resizable", &shape.resizable },
            { "minimizable", &shape.minimizable },
            { "maximizable", &shape.maximizable },
            { "closable", &shape.closable },
        };
        for (size_t i = 0; i < sizeof(fields) / sizeof(fields[0]); ++i) {
            if (const apphost::Json* v = opts->find(fields[i].name)) {
                if (!v->isBool()) {
                    if (error)
                        *error = std::string("window.open ") + fields[i].name +
                                 " must be a boolean";
                    return false;
                }
                *fields[i].target = v->boolean;
            }
        }
    }
    if (out)
        *out = shape;
    return true;
}

static bool createAppWindow(AppWindow* w)
{
    std::wstring title = utf8ToWide(w->title.empty() ? std::string("Agave App") : w->title);
    int dpi = g.systemDpi;
    int pw = MulDiv(w->width, dpi, 96);
    int ph = MulDiv(w->height, dpi, 96);

    DWORD style = WS_OVERLAPPEDWINDOW | WS_CLIPCHILDREN;
    if (w->shape.systemFrame) {
        if (!w->shape.resizable)
            style &= ~WS_THICKFRAME;
        if (!w->shape.minimizable)
            style &= ~WS_MINIMIZEBOX;
        if (!w->shape.maximizable)
            style &= ~WS_MAXIMIZEBOX;
        if (!w->shape.closable)
            style &= ~WS_SYSMENU;
    }

    w->hwnd = CreateWindowExW(WS_EX_APPWINDOW, L"AgaveAppWindow", title.c_str(),
                              style,
                              CW_USEDEFAULT, CW_USEDEFAULT, pw, ph,
                              NULL, NULL, g.instance, w);

    if (!w->hwnd) {
        appLog("CreateWindowExW failed: %lu", (unsigned long)GetLastError());
        return false;
    }

    if (!w->shape.systemFrame)
        prepareDwmFrame(w->hwnd);

    /* BrowserWindow({ icon }) is a PNG in Argus; WM_SETICON wants an HICON.
     * GDI+ already decodes PNG for app.getFileIcon(), so reuse it here so the
     * taskbar and Alt-Tab show the app icon instead of agave_app.exe's. */
    if (!w->iconPath.empty()) {
        std::wstring iconFile = utf8ToWide(w->iconPath);
        std::string low = w->iconPath;
        for (size_t i = 0; i < low.size(); ++i)
            low[i] = (char)tolower((unsigned char)low[i]);
        HICON icon = NULL;

        if (low.size() >= 4 && low.compare(low.size() - 4, 4, ".ico") == 0) {
            icon = (HICON)LoadImageW(NULL, iconFile.c_str(), IMAGE_ICON, 0, 0,
                                     LR_LOADFROMFILE | LR_DEFAULTSIZE);
            if (!icon)
                appLog("window icon load failed: %s", w->iconPath.c_str());
        } else {
            Bitmap iconBitmap(iconFile.c_str());

            if (iconBitmap.GetLastStatus() == Ok)
                iconBitmap.GetHICON(&icon);
            if (!icon)
                appLog("window icon decode failed: %s", w->iconPath.c_str());
        }

        if (icon) {
            SendMessageW(w->hwnd, WM_SETICON, ICON_BIG, (LPARAM)icon);
            SendMessageW(w->hwnd, WM_SETICON, ICON_SMALL, (LPARAM)icon);
            w->hIcon = icon;
        }
    }

    if (w->hasBackgroundColor && !w->backgroundBrush)
        w->backgroundBrush = CreateSolidBrush(w->backgroundColor);

    if (!g.newStyle && !w->preloadBundle.empty())
        macross_set_preload_script_source(w->preloadBundle.c_str());

    AgaveWebViewCallback cb;
    memset(&cb, 0, sizeof(cb));
    cb.on_title = onViewTitle;
    cb.on_url = onViewUrl;
    cb.on_progress = onViewProgress;
    cb.on_status = onViewStatus;
    cb.on_new_window = onViewNewWindow;
    cb.on_error = onViewError;
    cb.on_crashed = onViewCrashed;
    cb.on_download = onViewDownload;
    cb.on_message = onViewMessage;
    cb.on_dialog = onViewDialog;
    cb.on_context_menu = onViewContextMenu;
    cb.on_close_window = onViewCloseWindow;
    cb.on_unresponsive = onViewUnresponsive;
    cb.on_activate_view = onViewActivate;
    cb.on_command_dropped = onViewCommandDropped;
    if (g.newStyle)
        cb.on_before_navigate = onNewStyleBeforeNavigate;

    RECT rc;

    GetClientRect(w->hwnd, &rc);

    int cw = rc.right > 0 ? rc.right : pw;
    int ch = rc.bottom > 0 ? rc.bottom : ph;

    w->view = agave_webview_create(w->hwnd, 0, 0, cw, ch, &cb, w);

    if (!w->view) {
        appLog("agave_webview_create failed");
        DestroyWindow(w->hwnd);
        w->hwnd = NULL;
        return false;
    }

    if (!w->shape.systemFrame)
        attachViewHitTest(w->view);

    if (g.newStyle)
        injectHostIntoView(w);

    agave_webview_set_device_scale(w->view, MulDiv(windowDpi(w->hwnd), 100, 96));
    w->lastMaximized = IsZoomed(w->hwnd) ? 1 : 0;

    return true;
}

static void showAppWindow(AppWindow* w, bool focusOnly)
{
    if (!w || !w->hwnd)
        return;

    if (!w->shown) {
        w->shown = true;
        w->showPending = false;
        w->lastMaximized = IsZoomed(w->hwnd) ? 1 : 0;
        ShowWindow(w->hwnd, SW_SHOW);
        UpdateWindow(w->hwnd);
    }

    if (focusOnly) {
        SetForegroundWindow(w->hwnd);
        if (w->view)
            agave_webview_set_focus(w->view);
        return;
    }

    SetForegroundWindow(w->hwnd);

    if (w->view) {
        RECT rc;

        GetClientRect(w->hwnd, &rc);
        agave_webview_set_rect(w->view, 0, 0, rc.right, rc.bottom);
        agave_webview_set_visible(w->view, 1);
        agave_webview_set_focus(w->view);
    }
}

static const DWORD kShowFrameTimeoutMs = 1500;

static void finishPendingShow(AppWindow* w, const char* source)
{
    if (!w)
        return;
    if (w->shown) {
        w->showPending = false;
        return;
    }
    w->showPending = false;
    appLog("[window] show id=%d source=%s", w->id, source ? source : "explicit");
    if (w->hwnd)
        showAppWindow(w, false);
}

/* New-style windows are created hidden and revealed only when the first frame
 * exists (or after the timeout), so the first visible paint is not blank. */
static void scheduleWindowShow(AppWindow* w)
{
    if (!w || !w->hwnd)
        return;
    w->showPending = true;
    w->showDeadline = GetTickCount() + kShowFrameTimeoutMs;
    w->lastFrameRequestTick = 0;
    if (w->view)
        agave_webview_request_frame(w->view);
}

static void pumpWindowShows(void)
{
    if (!g.newStyle)
        return;
    DWORD now = GetTickCount();
    for (size_t i = 0; i < g.windows.size(); ++i) {
        AppWindow* w = g.windows[i];
        if (!w || !w->hwnd || !w->showPending)
            continue;
        if (w->loadFinished && w->view && agave_webview_has_frame(w->view)) {
            finishPendingShow(w, "frame");
            continue;
        }
        if ((LONG)(now - w->showDeadline) >= 0) {
            appLog("[window] warn first frame timeout id=%d after %lums",
                   w->id, (unsigned long)kShowFrameTimeoutMs);
            finishPendingShow(w, "timeout");
            continue;
        }
        if (w->view && (w->lastFrameRequestTick == 0 ||
                        (now - w->lastFrameRequestTick) >= 100)) {
            w->lastFrameRequestTick = now;
            agave_webview_request_frame(w->view);
        }
    }
}

/* Creates a native-API window with its capability set, queues its first show
 * (after the first frame or timeout) and navigates to an entry relative to the
 * app resource root. UI thread only. */
static AppWindow* createHostWindow(const std::string& entryRel,
                                   const std::string& title,
                                   int width, int height,
                                   const std::string& capsJson,
                                   bool show,
                                   const apphost::HostManifest* defaults = NULL,
                                   const WindowShape* shapeOverride = NULL)
{
    AppWindow* w = new AppWindow();

    w->id = g.nextWindowId++;
    w->title = title.empty() ? g.manifest.name : title;
    w->width = width >= 100 ? width : 800;
    w->height = height >= 100 ? height : 600;
    if (shapeOverride)
        w->shape = *shapeOverride;
    else if (defaults)
        w->shape = windowShapeFromManifest(*defaults);
    if (defaults) {
        if (defaults->minWidth > 0)
            w->minWidth = defaults->minWidth;
        if (defaults->minHeight > 0)
            w->minHeight = defaults->minHeight;
        if (w->minWidth > 0 && w->width < w->minWidth)
            w->width = w->minWidth;
        if (w->minHeight > 0 && w->height < w->minHeight)
            w->height = w->minHeight;
        if (!defaults->windowIcon.empty())
            w->iconPath = joinPath(g.appDir, defaults->windowIcon);
        if (!defaults->windowBackground.empty()) {
            unsigned long rgb = strtoul(defaults->windowBackground.c_str() + 1, NULL, 16);
            w->hasBackgroundColor = true;
            w->backgroundColor = RGB((rgb >> 16) & 0xFF, (rgb >> 8) & 0xFF, rgb & 0xFF);
        }
    }
    w->capabilitiesJson = capsJson.empty() ? g.manifest.capabilities.raw.dump() : capsJson;

    if (!createAppWindow(w)) {
        delete w;
        return NULL;
    }

    g.windows.push_back(w);
    appLog("host window created id=%d size=%dx%d entry=%s", w->id, w->width, w->height,
           entryRel.c_str());

    if (show)
        scheduleWindowShow(w);

    if (!entryRel.empty()) {
        if (g.manifest.hasWeb && !isEntryInsideWebRoot(entryRel)) {
            appLog("window %d entry outside web.root rejected: %s", w->id, entryRel.c_str());
            return w;
        }
        std::string entryPath = joinPath(g.appDir, entryRel);
        std::wstring wide = utf8ToWide(entryPath);
        DWORD attr = GetFileAttributesW(wide.c_str());
        if (attr == INVALID_FILE_ATTRIBUTES || (attr & FILE_ATTRIBUTE_DIRECTORY)) {
            appLog("window %d entry not found: %s", w->id, entryPath.c_str());
            return w;
        }
        std::string url = g.manifest.hasWeb ? virtualUrlForEntry(entryRel)
                                            : fileUrlFromPath(entryPath);
        appLog("window %d load %s -> %s", w->id,
               g.manifest.hasWeb ? "origin" : "file", url.c_str());
        agave_webview_navigate(w->view, url.c_str());
        if (w->view)
            agave_webview_request_frame(w->view);
    }

    return w;
}

/* ------------------------------------------------------------------------- */
/* app realm (native bridge)                                                 */
/* ------------------------------------------------------------------------- */

static std::string nativeHandle(const std::string& op, const std::string& arg)
{
    if (op == "log") {
        std::string text;

        if (jsonString(arg, "text", &text))
            appLog("[app] %s", text.c_str());
        return "{\"ok\":true}";
    }

    if (op == "window.create") {
        AppWindow* w = new AppWindow();
        double d;
        std::string s;
        bool b;

        w->id = g.nextWindowId++;

        if (jsonNumber(arg, "width", &d) && d >= 100)
            w->width = (int)d;
        if (jsonNumber(arg, "height", &d) && d >= 100)
            w->height = (int)d;
        if (jsonNumber(arg, "minWidth", &d) && d > 0)
            w->minWidth = (int)d;
        if (jsonNumber(arg, "minHeight", &d) && d > 0)
            w->minHeight = (int)d;
        if (jsonString(arg, "title", &s))
            w->title = s;
        if (jsonString(arg, "icon", &s))
            w->iconPath = s;

        std::string preload;

        if (jsonString(arg, "preload", &preload) && !preload.empty()) {
            if (!buildPreloadBundle(preload, &w->preloadBundle))
                appLog("preload bundle failed; continuing without app preload");
        }

        if (!createAppWindow(w)) {
            delete w;
            return "{\"ok\":false,\"error\":\"create window failed\"}";
        }

        g.windows.push_back(w);

        bool showNow = true;

        if (jsonBool(arg, "show", &b))
            showNow = b;

        appLog("window created id=%d size=%dx%d show=%d", w->id, w->width, w->height, showNow ? 1 : 0);

        if (showNow)
            showAppWindow(w, false);

        char res[128];
        _snprintf(res, sizeof(res) - 1, "{\"id\":%d}", w->id);
        res[sizeof(res) - 1] = 0;
        return res;
    }

    if (op == "window.loadFile" || op == "window.loadURL") {
        double id = 0;

        if (!jsonNumber(arg, "id", &id))
            return "{\"ok\":false,\"error\":\"missing id\"}";

        AppWindow* w = findWindow((int)id);

        if (!w || !w->view)
            return "{\"ok\":false,\"error\":\"no window\"}";

        if (op == "window.loadFile") {
            std::string path;

            if (!jsonString(arg, "path", &path))
                return "{\"ok\":false,\"error\":\"missing path\"}";

            if (g.manifest.hasWeb) {
                std::string vurl;
                if (!virtualUrlForLocalFile(path, &vurl))
                    return "{\"ok\":false,\"error\":\"file is outside web.root\"}";
                appLog("loadFile(web) -> %s", vurl.c_str());
                agave_webview_navigate(w->view, vurl.c_str());
            } else {
                std::string url = fileUrlFromPath(path);

                appLog("loadFile -> %s", url.c_str());
                agave_webview_navigate(w->view, url.c_str());
            }
        } else {
            std::string url;

            if (!jsonString(arg, "url", &url))
                return "{\"ok\":false,\"error\":\"missing url\"}";

            bool fileUrl = url.compare(0, 7, "file://") == 0;
            if (!isHttpUrl(url) && !fileUrl && url != "about:blank")
                return "{\"ok\":false,\"error\":\"unsupported url\"}";
            if (g.manifest.hasWeb && fileUrl)
                return "{\"ok\":false,\"error\":\"file:// navigation is disabled when web is configured\"}";

            appLog("loadURL -> %s", url.c_str());
            agave_webview_navigate(w->view, url.c_str());
        }

        return "{\"ok\":true}";
    }

    if (op == "window.reload") {
        double id = 0;

        if (!jsonNumber(arg, "id", &id))
            return "{\"ok\":false}";

        AppWindow* w = findWindow((int)id);

        if (w && w->view)
            agave_webview_reload(w->view);

        return "{\"ok\":true}";
    }

    if (op.rfind("window.", 0) == 0) {
        double id = 0;
        std::string sub = op.substr(7);

        if (!jsonNumber(arg, "id", &id))
            return "{\"ok\":false}";

        AppWindow* w = findWindow((int)id);

        if (sub == "isDestroyed")
            return (w && w->hwnd) ? "{\"destroyed\":false}" : "{\"destroyed\":true}";

        if (!w || !w->hwnd)
            return "{\"ok\":false,\"maximized\":false}";

        if (sub == "show") {
            showAppWindow(w, false);
            return "{\"ok\":true}";
        }

        if (sub == "hide") {
            ShowWindow(w->hwnd, SW_HIDE);
            if (w->view)
                agave_webview_set_visible(w->view, 0);
            w->shown = false;
            return "{\"ok\":true}";
        }

        if (sub == "minimize") {
            ShowWindow(w->hwnd, SW_MINIMIZE);
            return "{\"ok\":true}";
        }

        if (sub == "maximize") {
            ShowWindow(w->hwnd, SW_MAXIMIZE);
            return "{\"ok\":true}";
        }

        if (sub == "unmaximize") {
            ShowWindow(w->hwnd, SW_RESTORE);
            return "{\"ok\":true}";
        }

        if (sub == "close" || sub == "destroy") {
            PostMessageW(w->hwnd, WM_CLOSE, 0, 0);
            return "{\"ok\":true}";
        }

        if (sub == "isMaximized") {
            return IsZoomed(w->hwnd) ? "{\"maximized\":true}" : "{\"maximized\":false}";
        }

        if (sub == "setTitle") {
            std::string title;

            if (jsonString(arg, "title", &title)) {
                w->title = title;
                SetWindowTextW(w->hwnd, utf8ToWide(title).c_str());
            }
            return "{\"ok\":true}";
        }

        if (sub == "setBounds") {
            RECT r;
            double x, y, ww, hh;

            GetWindowRect(w->hwnd, &r);

            if (jsonNumber(arg, "x", &x) && jsonNumber(arg, "y", &y) &&
                jsonNumber(arg, "width", &ww) && jsonNumber(arg, "height", &hh)) {
                int dpi = windowDpi(w->hwnd);
                SetWindowPos(w->hwnd, NULL, (int)x, (int)y,
                             MulDiv((int)ww, dpi, 96), MulDiv((int)hh, dpi, 96),
                             SWP_NOZORDER | SWP_NOACTIVATE);
            }
            return "{\"ok\":true}";
        }

        if (sub == "getBounds") {
            RECT r;

            GetWindowRect(w->hwnd, &r);

            int dpi = windowDpi(w->hwnd);
            char out[160];

            _snprintf(out, sizeof(out) - 1, "{\"x\":%d,\"y\":%d,\"width\":%d,\"height\":%d}",
                      (int)r.left, (int)r.top, MulDiv((int)(r.right - r.left), 96, dpi),
                      MulDiv((int)(r.bottom - r.top), 96, dpi));
            out[sizeof(out) - 1] = 0;
            return out;
        }

        return "{\"ok\":false,\"error\":\"unknown window op\"}";
    }

    if (op == "view.send") {
        /* `arg` is the raw envelope JSON from the app realm. */
        if (!arg.empty())
            queueViewEnvelope(arg);
        return "{\"ok\":true}";
    }

    if (op == "app.quit") {
        if (g.newStyle) {
            requestQuit("app.quit");
            return "{\"ok\":true}";
        }
        g.quitting = true;

        if (!g.quitPosted) {
            g.quitPosted = true;
            appLog("app.quit");
            PostQuitMessage(0);
        }
        return "{\"ok\":true}";
    }

    if (op == "app.setAppUserModelId") {
        std::string id;

        if (jsonString(arg, "id", &id))
            appLog("AppUserModelId=%s", id.c_str());
        return "{\"ok\":true}";
    }

    if (op == "app.getVersion") {
        std::string out = "{\"version\":";
        appendJsonEscaped(&out, g.version);
        out += "}";
        return out;
    }

    if (op == "app.getName") {
        std::string out = "{\"name\":";
        appendJsonEscaped(&out, g.name);
        out += "}";
        return out;
    }

    if (op == "app.getPath") {
        std::string what;
        std::string p = g.appDir;

        if (jsonString(arg, "name", &what)) {
            if (what == "userData" || what == "appData" || what == "temp") {
                wchar_t tmp[MAX_PATH];

                if (GetTempPathW(MAX_PATH, tmp))
                    p = wideToUtf8(tmp);
            }
        }

        std::string out = "{\"path\":";
        appendJsonEscaped(&out, p);
        out += "}";
        return out;
    }

    if (op == "safeStorage.isAvailable") {
        return "{\"available\":true}";
    }

    if (op == "safeStorage.encrypt") {
        std::string text;
        std::string data;
        std::string err;

        if (!jsonString(arg, "text", &text))
            return "{\"ok\":false,\"error\":\"missing text\"}";
        if (!dpapiProtect(text, &data, &err)) {
            std::string out = "{\"ok\":false,\"error\":";
            appendJsonEscaped(&out, err);
            out += "}";
            return out;
        }
        std::string out = "{\"ok\":true,\"data\":\"";
        out += data;
        out += "\"}";
        return out;
    }

    if (op == "safeStorage.decrypt") {
        std::string data;
        std::string text;
        std::string err;

        if (!jsonString(arg, "data", &data))
            return "{\"ok\":false,\"error\":\"missing data\"}";
        if (!dpapiUnprotect(data, &text, &err)) {
            std::string out = "{\"ok\":false,\"error\":";
            appendJsonEscaped(&out, err);
            out += "}";
            return out;
        }
        std::string out = "{\"ok\":true,\"text\":";
        appendJsonEscaped(&out, text);
        out += "}";
        return out;
    }

    if (op == "app.getFileIcon") {
        std::string path;
        std::string url;

        if (jsonString(arg, "path", &path))
            url = getFileIconDataUrl(path);

        if (url.empty())
            return "{\"url\":null}";

        return "{\"url\":\"" + url + "\"}";
    }

    if (op == "clipboard.writeText") {
        std::string text;
        bool ok = false;

        if (jsonString(arg, "text", &text)) {
            HWND owner = NULL;

            for (size_t i = 0; i < g.windows.size(); ++i) {
                if (g.windows[i] && g.windows[i]->hwnd) {
                    owner = g.windows[i]->hwnd;
                    break;
                }
            }

            ok = clipboardWriteText(text, owner);
        }

        return ok ? "{\"ok\":true}" : "{\"ok\":false}";
    }

    if (op == "clipboard.readText") {
        std::string text;

        if (OpenClipboard(NULL)) {
            HANDLE h = GetClipboardData(CF_UNICODETEXT);

            if (h) {
                const wchar_t* p = (const wchar_t*)GlobalLock(h);

                if (p) {
                    text = wideToUtf8(std::wstring(p));
                    GlobalUnlock(h);
                }
            }
            CloseClipboard();
        }

        std::string out = "{\"text\":";
        appendJsonEscaped(&out, text);
        out += "}";
        return out;
    }

    if (op == "shell.showItemInFolder") {
        std::string path;
        bool ok = false;

        if (jsonString(arg, "path", &path))
            ok = shellRevealPath(path);

        return ok ? "{\"ok\":true}" : "{\"ok\":false}";
    }

    if (op == "shell.openExternal") {
        std::string url;
        bool ok = false;

        if (jsonString(arg, "url", &url))
            ok = shellOpenExternal(url);

        return ok ? "{\"ok\":true}" : "{\"ok\":false}";
    }

    return "{\"ok\":false,\"error\":\"unknown op\"}";
}

static int nativeCall(AntbEngine* engine, AntbValue* self, AntbValue** args,
                      int argc, AntbValue* out, void* user)
{
    std::string op;
    std::string arg;
    (void)self;
    (void)user;

    if (argc > 0 && args[0]) {
        char* s = antb_to_utf8(args[0]);

        if (s) {
            op = s;
            antb_free(s);
        }
    }

    if (argc > 1 && args[1]) {
        char* s = antb_to_utf8(args[1]);

        if (s) {
            arg = s;
            antb_free(s);
        }
    }

    std::string result;

    if (op == "view.send") {
        queueViewEnvelope(arg);
        result = "{\"ok\":true}";
    } else if (op == "host.broker") {
        BrokerInboxItem item;
        item.appRealm = true;
        item.windowId = 0;
        item.raw = arg;
        g.brokerInbox.push_back(item);
        result = "{\"ok\":true}";
    } else {
        result = nativeHandle(op, arg);
    }

    AntbValue* v = antb_make_string(engine, result.c_str());

    if (!v)
        return 0;

    antb_value_assign(out, v);
    antb_value_release(v);
    return 1;
}

/* ------------------------------------------------------------------------- */
/* app realm pump                                                            */
/* ------------------------------------------------------------------------- */

static bool evalInApp(const std::string& fn, const std::string& arg)
{
    if (!g.appEngine)
        return false;

    std::string script = fn + "(" + jsQuote(arg) + ");";
    char* err = NULL;

    AntbValue* r = antb_eval_script(g.appEngine, script.data(), (int)script.size(), &err);

    if (r) {
        antb_value_release(r);
        return true;
    }

    appLog("[app] eval %s failed: %s", fn.c_str(), err ? err : "unknown error");

    if (err)
        antb_free(err);

    return false;
}

static void pushEvalToView(const std::string& envelope)
{
    AppWindow* target = NULL;

    /* AGB_DROP_VIEW_EVAL=1 A/B probe: keep the whole host->view queue path
     * but skip the final script injection, to separate host-side retention
     * from engine-side eval cost during memory investigations. */
    if (getenv("AGB_DROP_VIEW_EVAL"))
        return;

    for (size_t i = 0; i < g.windows.size(); ++i) {
        if (g.windows[i] && g.windows[i]->view) {
            target = g.windows[i];
            break;
        }
    }

    if (!target)
        return;

    std::string script = "window.__agaveAppDeliver(" + jsQuote(envelope) + ");";
    int rc = agave_webview_eval(target->view, script.c_str());

    if (rc != AGW_CMD_OK)
        appLog("[view] eval not queued (%d)", rc);
}

/* Diagnostics: AGB_HEAP_TRIM=1 compacts every process heap once a second and
 * logs committed private bytes before/after. If private bytes fall after a
 * compact, growth is allocator free-page/fragmentation retention; if they stay
 * put, something is still live. Keep this flag for memory investigations. */
static void agbHeapTrimProbe(void)
{
    static DWORD last = 0;
    DWORD now;

    if (!getenv("AGB_HEAP_TRIM"))
        return;
    now = GetTickCount();
    if (last && now - last < 1000)
        return;
    last = now;

    PROCESS_MEMORY_COUNTERS_EX before, after;
    HANDLE heaps[64];
    DWORD count = GetProcessHeaps(64, heaps);
    DWORD i;

    memset(&before, 0, sizeof(before));
    memset(&after, 0, sizeof(after));
    K32GetProcessMemoryInfo(GetCurrentProcess(), (PROCESS_MEMORY_COUNTERS*)&before, sizeof(before));

    for (i = 0; i < count; i++)
        HeapCompact(heaps[i], 0);

    K32GetProcessMemoryInfo(GetCurrentProcess(), (PROCESS_MEMORY_COUNTERS*)&after, sizeof(after));
    appLog("[trim] heaps=%lu private %.1f -> %.1f MB ws %.1f -> %.1f MB",
           (unsigned long)count,
           before.PrivateUsage / (1024.0 * 1024.0), after.PrivateUsage / (1024.0 * 1024.0),
           before.WorkingSetSize / (1024.0 * 1024.0), after.WorkingSetSize / (1024.0 * 1024.0));
}

/* Diagnostics: AGB_MEM_MAP=1 walks this process's virtual address space once
 * (2s after startup) and sums committed bytes by region kind. Large (>1GB)
 * MEM_RESERVE regions are tracked separately: the Ant cage lives in one, so
 * "cage committed" shows up apart from ordinary private commits. */
static void agbMemMapProbe(void)
{
    static DWORD firstTick = 0;
    static DWORD lastTick = 0;

    if (!getenv("AGB_MEM_MAP"))
        return;

    DWORD now = GetTickCount();
    if (!firstTick)
        firstTick = now ? now : 1;
    const char* intervalEnv = getenv("AGB_MEM_MAP_INTERVAL_MS");
    DWORD interval = intervalEnv ? (DWORD)atoi(intervalEnv) : 0;
    if (lastTick) {
        if (!interval || now - lastTick < interval)
            return;
    } else if (now - firstTick < 3000) {
        return;
    }
    lastTick = now;

    typedef struct { uintptr_t base, end; uintptr_t tailBase; } BigReserve;
    BigReserve big[8];
    int bigCount = 0;
    size_t imageBytes = 0, mappedBytes = 0, privateOutside = 0;
    size_t privateInCage = 0, privateInBig = 0, privateHeap = 0, privateStack = 0, privateOther = 0;
    uintptr_t cageBase = 0;
    size_t cageSize = 0;
    int haveCage = antb_cage_bounds(&cageBase, &cageSize);
    size_t reserveBytes = 0, freeBytes = 0;
    struct { uintptr_t base; size_t size; DWORD type; DWORD protect; } top[48];
    int topCount = 0;
    struct { uintptr_t base; size_t size; DWORD type; DWORD protect; } smallTop[24];
    int smallTopCount = 0;
    struct { uintptr_t base; size_t size; } mapTop[16];
    int mapTopCount = 0;
    size_t mappedPrivateLike = 0;
    size_t histCount[5] = {0,0,0,0,0};
    size_t histBytes[5] = {0,0,0,0,0};
    uintptr_t addr;
    MEMORY_BASIC_INFORMATION mbi;
    static uintptr_t heapRegions[8192]; static size_t heapRegionSizes[8192];
    int heapRegionCount = 0;
    {
        HANDLE hs[64];
        DWORD hc = GetProcessHeaps(64, hs);
        for (DWORD hi = 0; hi < hc && hi < 64; hi++) {
            if (!HeapLock(hs[hi])) continue;
            PROCESS_HEAP_ENTRY he;
            memset(&he, 0, sizeof(he));
            size_t guard = 0;
            while (HeapWalk(hs[hi], &he) && guard++ < 4000000) {
                MEMORY_BASIC_INFORMATION bm;
                if (!VirtualQuery(he.lpData, &bm, sizeof(bm))) continue;
                uintptr_t hb = (uintptr_t)bm.BaseAddress;
                int found = 0;
                for (int k = 0; k < heapRegionCount; k++)
                    if (heapRegions[k] == hb) { found = 1; break; }
                if (!found && heapRegionCount < 8192) { heapRegions[heapRegionCount] = hb; heapRegionSizes[heapRegionCount] = bm.RegionSize; heapRegionCount++; }
            }
            HeapUnlock(hs[hi]);
        }
    }

    static uintptr_t stackLo[128], stackHi[128];
    int stackCount = 0;
    size_t stackCommitted = 0;
    {
        typedef LONG (NTAPI *PNtQueryInformationThreadFn)(HANDLE, ULONG, PVOID, ULONG, PULONG);
        HMODULE nt = GetModuleHandleA("ntdll.dll");
        PNtQueryInformationThreadFn pNtQ = nt ? (PNtQueryInformationThreadFn)(void*)GetProcAddress(nt, "NtQueryInformationThread") : NULL;
        HANDLE snap = CreateToolhelp32Snapshot(TH32CS_SNAPTHREAD, 0);
        if (snap != INVALID_HANDLE_VALUE) {
            THREADENTRY32 te;
            memset(&te, 0, sizeof(te));
            te.dwSize = sizeof(te);
            DWORD pid = GetCurrentProcessId();
            if (Thread32First(snap, &te)) {
                do {
                    if (te.th32OwnerProcessID != pid) continue;
                    HANDLE th = OpenThread(THREAD_QUERY_INFORMATION, FALSE, te.th32ThreadID);
                    if (!th) continue;
                    struct { LONG ExitStatus; PVOID Teb; struct { PVOID UniqueProcess; PVOID UniqueThread; } Cid; ULONG_PTR Affinity; LONG Priority; LONG BasePriority; } tbi;
                    memset(&tbi, 0, sizeof(tbi));
                    ULONG retlen = 0;
                    if (pNtQ && pNtQ(th, 0, &tbi, sizeof(tbi), &retlen) == 0 && tbi.Teb) {
                        uintptr_t* teb = (uintptr_t*)tbi.Teb;
                        uintptr_t sb = teb[1], sl = teb[2];
                        if (sb > sl && stackCount < 128) {
                            stackLo[stackCount] = sl;
                            stackHi[stackCount] = sb;
                            stackCount++;
                            for (uintptr_t a = sl; a < sb; ) {
                                MEMORY_BASIC_INFORMATION sm;
                                if (!VirtualQuery((LPCVOID)a, &sm, sizeof(sm))) break;
                                uintptr_t e2 = (uintptr_t)sm.BaseAddress + sm.RegionSize;
                                if (sm.State == MEM_COMMIT) stackCommitted += sm.RegionSize;
                                if (e2 <= a) break;
                                a = e2;
                            }
                        }
                    }
                    CloseHandle(th);
                } while (Thread32Next(snap, &te));
            }
            CloseHandle(snap);
        }
    }

    /* Pass 1: locate huge reservations (the 32GB Ant cage, the 4GB JIT heap).
     * A reservation that has committed pages is split into many VirtualQuery
     * regions: the large tail alone is >1GB, while earlier committed chunks
     * and smaller reserve fragments sit just below it. Walk backwards from
     * the tail over contiguous MEM_PRIVATE/MEM_RESERVE regions until a free
     * or non-private boundary, so the recorded span covers the whole cage. */
    for (addr = 0; VirtualQuery((LPCVOID)addr, &mbi, sizeof(mbi)) != 0;) {
        uintptr_t end = (uintptr_t)mbi.BaseAddress + mbi.RegionSize;
        if (mbi.State == MEM_RESERVE && mbi.RegionSize > (1ULL << 30) && bigCount < 8) {
            uintptr_t tailBase = (uintptr_t)mbi.BaseAddress;
            uintptr_t spanBase = tailBase;
            while (spanBase > 0x10000) {
                MEMORY_BASIC_INFORMATION prev;
                if (!VirtualQuery((LPCVOID)(spanBase - 1), &prev, sizeof(prev)))
                    break;
                uintptr_t pbase = (uintptr_t)prev.BaseAddress;
                uintptr_t pend = pbase + prev.RegionSize;
                if (pend != spanBase)
                    break;
                if (prev.State == MEM_RESERVE) {
                    spanBase = pbase;
                    continue;
                }
                if (prev.State == MEM_COMMIT && prev.Type == MEM_PRIVATE) {
                    spanBase = pbase;
                    continue;
                }
                break;
            }
            big[bigCount].base = spanBase;
            big[bigCount].end = end;
            big[bigCount].tailBase = tailBase;
            bigCount++;
        }
        if (end <= addr) break;
        addr = end;
    }

    /* Pass 2: classify committed pages with the big reservations known. */
    for (addr = 0; VirtualQuery((LPCVOID)addr, &mbi, sizeof(mbi)) != 0;) {
        uintptr_t base = (uintptr_t)mbi.BaseAddress;
        uintptr_t end = base + mbi.RegionSize;

        if (mbi.State == MEM_RESERVE) {
            reserveBytes += mbi.RegionSize;
        } else if (mbi.State == MEM_FREE) {
            freeBytes += mbi.RegionSize;
        } else if (mbi.State == MEM_COMMIT) {
            if (mbi.Type == MEM_IMAGE) imageBytes += mbi.RegionSize;
            else if (mbi.Type == MEM_MAPPED) {
                mappedBytes += mbi.RegionSize;
                if (mbi.Protect == PAGE_READWRITE) {
                    mappedPrivateLike += mbi.RegionSize;
                    if (mapTopCount < 16) {
                        mapTop[mapTopCount].base = base;
                        mapTop[mapTopCount].size = mbi.RegionSize;
                        mapTopCount++;
                    } else {
                        int min = 0;
                        for (int i = 1; i < mapTopCount; i++)
                            if (mapTop[i].size < mapTop[min].size) min = i;
                        if (mbi.RegionSize > mapTop[min].size) {
                            mapTop[min].base = base;
                            mapTop[min].size = mbi.RegionSize;
                        }
                    }
                }
            }
            else {
                int inCage = haveCage && base >= cageBase && end <= cageBase + cageSize;
                if (inCage) {
                    privateInCage += mbi.RegionSize;
                } else {
                    int inBig = 0;
                    for (int i = 0; i < bigCount; i++)
                        if (base >= big[i].base && end <= big[i].end) { inBig = 1; break; }
                    if (inBig) {
                        privateInBig += mbi.RegionSize;
                    } else {
                        privateOutside += mbi.RegionSize;
                        int isHeapRegion = 0, isStackRegion = 0;
                        {
                            for (int hi2 = 0; hi2 < heapRegionCount; hi2++)
                                if (base >= heapRegions[hi2] && end <= heapRegions[hi2] + heapRegionSizes[hi2]) { isHeapRegion = 1; break; }
                            for (int si2 = 0; si2 < stackCount; si2++)
                                if (base >= stackLo[si2] && end <= stackHi[si2]) { isStackRegion = 1; break; }
                            if (isHeapRegion) privateHeap += mbi.RegionSize;
                            else if (isStackRegion) privateStack += mbi.RegionSize;
                            else privateOther += mbi.RegionSize;
                        }
                        if (!isHeapRegion && !isStackRegion) {
                        if (mbi.RegionSize >= 4u << 20) { histCount[0]++; histBytes[0] += mbi.RegionSize; }
                        else if (mbi.RegionSize >= 1u << 20) { histCount[1]++; histBytes[1] += mbi.RegionSize; }
                        else if (mbi.RegionSize >= 256u << 10) { histCount[2]++; histBytes[2] += mbi.RegionSize; }
                        else if (mbi.RegionSize >= 64u << 10) { histCount[3]++; histBytes[3] += mbi.RegionSize; }
                        else { histCount[4]++; histBytes[4] += mbi.RegionSize; }
                        if (mbi.RegionSize >= 1048576) {
                            if (topCount < 48) {
                                top[topCount].base = base;
                                top[topCount].size = mbi.RegionSize;
                                top[topCount].type = mbi.Type;
                                top[topCount].protect = mbi.Protect;
                                topCount++;
                            } else {
                                int min = 0;
                                for (int i = 1; i < topCount; i++)
                                    if (top[i].size < top[min].size) min = i;
                                if (mbi.RegionSize > top[min].size) {
                                    top[min].base = base;
                                    top[min].size = mbi.RegionSize;
                                    top[min].type = mbi.Type;
                                    top[min].protect = mbi.Protect;
                                }
                            }
                        } else if (mbi.RegionSize >= (64u << 10)) {
                            if (smallTopCount < 24) {
                                smallTop[smallTopCount].base = base;
                                smallTop[smallTopCount].size = mbi.RegionSize;
                                smallTop[smallTopCount].type = mbi.Type;
                                smallTop[smallTopCount].protect = mbi.Protect;
                                smallTopCount++;
                            } else {
                                int min = 0;
                                for (int i = 1; i < smallTopCount; i++)
                                    if (smallTop[i].size < smallTop[min].size) min = i;
                                if (mbi.RegionSize > smallTop[min].size) {
                                    smallTop[min].base = base;
                                    smallTop[min].size = mbi.RegionSize;
                                    smallTop[min].type = mbi.Type;
                                    smallTop[min].protect = mbi.Protect;
                                }
                            }
                        }
                        }
                    }
                }
            }
        }

        if (end <= addr) break;
        addr = end;
    }

    appLog("[memmap +%lums] image=%.1f mapped=%.1f privateOutside=%.1f (heap=%.1f stack=%.1f other=%.1f) threads=%d stackCommit=%.1f privateInCage=%.1f privateInBig=%.1f cage=0x%llx/%.1fMB reserve=%.1fMB bigReserves=%d",
           (unsigned long)(now - firstTick),
           imageBytes / 1048576.0, mappedBytes / 1048576.0,
           privateOutside / 1048576.0, privateHeap / 1048576.0, privateStack / 1048576.0, privateOther / 1048576.0, stackCount, stackCommitted / 1048576.0,
           privateInCage / 1048576.0, privateInBig / 1048576.0,
           (unsigned long long)cageBase, cageSize / 1048576.0,
           reserveBytes / 1048576.0, bigCount);
    for (int i = 0; i < bigCount; i++)
        appLog("[memmap] bigReserve[%d] base=0x%llx tail=0x%llx size=%.1fMB",
               i, (unsigned long long)big[i].base,
               (unsigned long long)big[i].tailBase,
               (big[i].end - big[i].base) / 1048576.0);
    for (int i = 0; i < topCount; i++) {
        unsigned long long h0 = 0, h1 = 0;
        if (!(top[i].protect & 0x101) && top[i].size >= 16)
            memcpy(&h0, (const void*)top[i].base, 8),
            memcpy(&h1, (const void*)(top[i].base + 8), 8);
        appLog("[memmap] outside[%d] base=0x%llx size=%.2fMB (%zuKB) protect=0x%lx head=%016llx %016llx",
               i, (unsigned long long)top[i].base, top[i].size / 1048576.0,
               top[i].size / 1024, (unsigned long)top[i].protect, h0, h1);
    }
    appLog("[memmap] hist >=4MB:%zu(%.1fMB) 1-4MB:%zu(%.1fMB) 256K-1M:%zu(%.1fMB) 64-256K:%zu(%.1fMB) <64K:%zu(%.1fMB)",
           histCount[0], histBytes[0] / 1048576.0,
           histCount[1], histBytes[1] / 1048576.0,
           histCount[2], histBytes[2] / 1048576.0,
           histCount[3], histBytes[3] / 1048576.0,
           histCount[4], histBytes[4] / 1048576.0);
    appLog("[memmap] mapped total=%.1fMB rw=%.1fMB image=%.1fMB privateSum=%.1fMB", mappedBytes / 1048576.0,
           mappedPrivateLike / 1048576.0, imageBytes / 1048576.0,
           (privateOutside + privateInCage + privateInBig) / 1048576.0);
    for (int i = 0; i < mapTopCount; i++) {
        unsigned long long h0 = 0;
        char mname[192] = {0};
        typedef DWORD (WINAPI *PfnGetMappedName)(HANDLE, LPVOID, LPSTR, DWORD);
        static PfnGetMappedName pfnGetMappedName = NULL;
        DWORD nameErr = 0;
        if (!pfnGetMappedName) {
            pfnGetMappedName = (PfnGetMappedName)(void*)GetProcAddress(
                GetModuleHandleA("kernel32.dll"), "K32GetMappedFileNameA");
            if (!pfnGetMappedName) {
                HMODULE psapi = LoadLibraryA("psapi.dll");
                if (psapi)
                    pfnGetMappedName = (PfnGetMappedName)(void*)GetProcAddress(
                        psapi, "GetMappedFileNameA");
            }
        }
        if (pfnGetMappedName) {
            DWORD n = pfnGetMappedName(GetCurrentProcess(), (LPVOID)mapTop[i].base,
                                       mname, (DWORD)sizeof(mname));
            if (!n) nameErr = GetLastError();
        } else {
            nameErr = 1;
        }
        memcpy(&h0, (const void*)mapTop[i].base, 8);
        appLog("[memmap] mapped[%d] base=0x%llx size=%.2fMB (%zuKB) head=%016llx name=%s err=%lu",
               i, (unsigned long long)mapTop[i].base, mapTop[i].size / 1048576.0,
               mapTop[i].size / 1024, h0, mname[0] ? mname : "?", (unsigned long)nameErr);
    }
    for (int i = 0; i < smallTopCount; i++) {
        unsigned long long h0 = 0, h1 = 0;
        DWORD prot = smallTop[i].protect;
        if (!(prot & 0x101) && smallTop[i].size >= 16)
            memcpy(&h0, (const void*)smallTop[i].base, 8),
            memcpy(&h1, (const void*)(smallTop[i].base + 8), 8);
        appLog("[memmap] small[%d] base=0x%llx size=%.0fKB protect=0x%lx head=%016llx %016llx",
               i, (unsigned long long)smallTop[i].base,
               smallTop[i].size / 1024.0, (unsigned long)prot, h0, h1);
    }
}

/* Diagnostics: AGB_MALLOC_TRACE=1 hooks malloc/free/calloc/realloc in the
 * module IATs (agave_app/libagave/antjsb/agaveengine) so each live native-heap
 * block can be credited to its allocating code site. This answers "who owns
 * the ~58k small Windows-heap blocks" without changing allocator layout. */
static CRITICAL_SECTION gTraceLock;
static bool gTraceInit = false;
static volatile LONG gTraceOn = 0;
static void* (__cdecl *gRealMalloc)(size_t) = NULL;
static void  (__cdecl *gRealFree)(void*) = NULL;
static LPVOID (WINAPI *gRealHeapAlloc)(HANDLE, DWORD, SIZE_T) = NULL;
static LPVOID (WINAPI *gRealHeapReAlloc)(HANDLE, DWORD, LPVOID, SIZE_T) = NULL;
static BOOL   (WINAPI *gRealHeapFree)(HANDLE, DWORD, LPVOID) = NULL;
static void* (__cdecl *gRealCalloc)(size_t, size_t) = NULL;
static void* (__cdecl *gRealRealloc)(void*, size_t) = NULL;
static void* (__cdecl *gRealAlignedMalloc)(size_t, size_t) = NULL;
static void  (__cdecl *gRealAlignedFree)(void*) = NULL;

struct TracePtrRec { void* ptr; uint32_t size; uint32_t site; };
static TracePtrRec* gTracePtrs = NULL;
static size_t gTracePtrCap = 0, gTracePtrLive = 0;
struct TraceSiteRec {
    uintptr_t site;
    size_t liveBytes, liveCount, totalBytes, totalCount;
};
static TraceSiteRec* gTraceSites = NULL;
static size_t gTraceSiteCap = 0;
static size_t gTraceSiteUsed = 0;
static volatile LONG gTraceFreeCalls = 0, gTraceFreeHits = 0, gTraceAllocCalls = 0;

static size_t traceHash(uintptr_t v, size_t cap)
{
    v ^= v >> 33;
    v *= 0xff51afd7ed558ccdULL;
    v ^= v >> 33;
    return (size_t)v & (cap - 1);
}

static int traceSiteFor(uintptr_t site)
{
    if (!gTraceSites || !gTraceSiteCap) return -1;
    size_t mask = gTraceSiteCap - 1;
    size_t i = traceHash(site, gTraceSiteCap);
    for (size_t n = 0; n < gTraceSiteCap; n++) {
        TraceSiteRec* r = &gTraceSites[i];
        if (r->site == site) return (int)i;
        if (r->site == 0) {
            if (gTraceSiteUsed >= gTraceSiteCap - 1) return -1;
            r->site = site;
            gTraceSiteUsed++;
            return (int)i;
        }
        i = (i + 1) & mask;
    }
    return -1;
}

static void traceRecordAlloc(void* p, size_t n, uintptr_t site)
{
    if (!p || !gTraceInit) return;
    EnterCriticalSection(&gTraceLock);
    if (gTracePtrs && gTracePtrCap) {
        size_t mask = gTracePtrCap - 1;
        size_t i = traceHash((uintptr_t)p, gTracePtrCap);
        size_t ins = (size_t)-1;
        TracePtrRec* dst = NULL;
        for (size_t k = 0; k < gTracePtrCap; k++) {
            TracePtrRec* r = &gTracePtrs[i];
            if (r->ptr == p) {
                /* Pointer recycled without a tracked free: replace the stale record. */
                if (r->site < gTraceSiteCap) {
                    gTraceSites[r->site].liveBytes -= r->size;
                    if (gTraceSites[r->site].liveCount > 0) gTraceSites[r->site].liveCount--;
                }
                dst = r;
                break;
            }
            if (r->ptr == NULL) {
                if (ins == (size_t)-1) ins = i;
                break;
            }
            if (r->ptr == (void*)1 && ins == (size_t)-1) ins = i;
            i = (i + 1) & mask;
        }
        if (!dst && ins != (size_t)-1) dst = &gTracePtrs[ins];
        if (dst) {
            int si = traceSiteFor(site);
            dst->ptr = p;
            dst->size = (uint32_t)(n > 0xffffffffu ? 0xffffffffu : n);
            dst->site = (uint32_t)si;
            gTracePtrLive++;
            if (si >= 0) {
                gTraceSites[si].liveBytes += n;
                gTraceSites[si].liveCount++;
                gTraceSites[si].totalBytes += n;
                gTraceSites[si].totalCount++;
            }
        }
    }
    LeaveCriticalSection(&gTraceLock);
}

static void traceRecordFree(void* p)
{
    if (!p || !gTraceInit) return;
    EnterCriticalSection(&gTraceLock);
    if (gTracePtrs && gTracePtrCap) {
        size_t mask = gTracePtrCap - 1;
        size_t i = traceHash((uintptr_t)p, gTracePtrCap);
        bool foundAny = false;
        for (size_t k = 0; k < gTracePtrCap; k++) {
            TracePtrRec* r = &gTracePtrs[i];
            if (r->ptr == NULL) break;
            if (r->ptr == p) {
                foundAny = true;
                if (r->site < gTraceSiteCap) {
                    gTraceSites[r->site].liveBytes -= r->size;
                    if (gTraceSites[r->site].liveCount > 0)
                        gTraceSites[r->site].liveCount--;
                }
                r->ptr = (void*)1;
                r->size = 0;
                r->site = 0;
                if (gTracePtrLive > 0) gTracePtrLive--;
            }
            i = (i + 1) & mask;
        }
        if (foundAny) InterlockedIncrement(&gTraceFreeHits);
    }
    LeaveCriticalSection(&gTraceLock);
}

static uintptr_t gTraceAgaveBase = 0;
static uintptr_t traceRealAllocSite(uintptr_t ra0)
{
    if (gTraceAgaveBase && ra0 > gTraceAgaveBase) {
        uintptr_t off = ra0 - gTraceAgaveBase;
        if (off == 0x7efae8 || off == 0x715c44 || off == 0x7160a2 || off == 0x71633c) {
            void* fr[4];
            USHORT n = RtlCaptureStackBackTrace(2, 4, fr, NULL);
            if (n >= 2) return (uintptr_t)fr[1];
        }
    }
    return ra0;
}

static void* __cdecl traceMallocHook(size_t n)
{
    void* p = gRealMalloc ? gRealMalloc(n) : malloc(n);
    if (gTraceOn) { InterlockedIncrement(&gTraceAllocCalls); traceRecordAlloc(p, n, traceRealAllocSite((uintptr_t)__builtin_return_address(0))); }
    return p;
}

static void* __cdecl traceCallocHook(size_t n, size_t s)
{
    void* p = gRealCalloc ? gRealCalloc(n, s) : calloc(n, s);
    if (gTraceOn) traceRecordAlloc(p, n * s, traceRealAllocSite((uintptr_t)__builtin_return_address(0)));
    return p;
}

static void* __cdecl traceReallocHook(void* oldp, size_t n)
{
    uintptr_t site = traceRealAllocSite((uintptr_t)__builtin_return_address(0));
    if (gTraceOn) traceRecordFree(oldp);
    void* p = gRealRealloc ? gRealRealloc(oldp, n) : realloc(oldp, n);
    if (gTraceOn) traceRecordAlloc(p, n, site);
    return p;
}

static void __cdecl traceFreeHook(void* p)
{
    if (gTraceOn) { InterlockedIncrement(&gTraceFreeCalls); traceRecordFree(p); }
    if (gRealFree) gRealFree(p); else free(p);
}

static void* __cdecl traceAlignedMallocHook(size_t n, size_t a)
{
    void* p = gRealAlignedMalloc ? gRealAlignedMalloc(n, a) : NULL;
    if (gTraceOn && p) traceRecordAlloc(p, n, traceRealAllocSite((uintptr_t)__builtin_return_address(0)));
    return p;
}

static void __cdecl traceAlignedFreeHook(void* p)
{
    if (gTraceOn) traceRecordFree(p);
    if (gRealAlignedFree) gRealAlignedFree(p);
}

static LPVOID WINAPI traceHeapAllocHook(HANDLE hHeap, DWORD flags, SIZE_T n)
{
    LPVOID p = gRealHeapAlloc ? gRealHeapAlloc(hHeap, flags, n) : HeapAlloc(hHeap, flags, n);
    if (gTraceOn && p) traceRecordAlloc(p, n, traceRealAllocSite((uintptr_t)__builtin_return_address(0)));
    return p;
}

static LPVOID WINAPI traceHeapReAllocHook(HANDLE hHeap, DWORD flags, LPVOID oldp, SIZE_T n)
{
    uintptr_t site = traceRealAllocSite((uintptr_t)__builtin_return_address(0));
    if (gTraceOn && oldp) traceRecordFree(oldp);
    LPVOID p = gRealHeapReAlloc ? gRealHeapReAlloc(hHeap, flags, oldp, n)
                                : HeapReAlloc(hHeap, flags, oldp, n);
    if (gTraceOn && p) traceRecordAlloc(p, n, site);
    return p;
}

static BOOL WINAPI traceHeapFreeHook(HANDLE hHeap, DWORD flags, LPVOID p)
{
    if (gTraceOn && p) traceRecordFree(p);
    return gRealHeapFree ? gRealHeapFree(hHeap, flags, p) : HeapFree(hHeap, flags, p);
}

static void tracePatchModuleIat(HMODULE mod)
{
    if (!mod) return;
    BYTE* base = (BYTE*)mod;
    IMAGE_DOS_HEADER* dos = (IMAGE_DOS_HEADER*)base;
    if (dos->e_magic != IMAGE_DOS_SIGNATURE) return;
    IMAGE_NT_HEADERS* nt = (IMAGE_NT_HEADERS*)(base + dos->e_lfanew);
    if (nt->Signature != IMAGE_NT_SIGNATURE) return;
    if (nt->OptionalHeader.Magic != IMAGE_NT_OPTIONAL_HDR64_MAGIC) return;
    IMAGE_DATA_DIRECTORY dir = nt->OptionalHeader.DataDirectory[IMAGE_DIRECTORY_ENTRY_IMPORT];
    if (!dir.VirtualAddress || !dir.Size) return;
    IMAGE_IMPORT_DESCRIPTOR* imp = (IMAGE_IMPORT_DESCRIPTOR*)(base + dir.VirtualAddress);
    for (; imp->Name; imp++) {
        if (!imp->FirstThunk || !imp->OriginalFirstThunk) continue;
        IMAGE_THUNK_DATA64* lookup = (IMAGE_THUNK_DATA64*)(base + imp->OriginalFirstThunk);
        IMAGE_THUNK_DATA64* slots = (IMAGE_THUNK_DATA64*)(base + imp->FirstThunk);
        for (size_t ti = 0; lookup[ti].u1.Function; ti++) {
            if (lookup[ti].u1.Ordinal & IMAGE_ORDINAL_FLAG64) continue;
            IMAGE_IMPORT_BY_NAME* ibn = (IMAGE_IMPORT_BY_NAME*)(base + (lookup[ti].u1.AddressOfData & 0x7fffffffULL));
            const char* name = (const char*)ibn->Name;
            FARPROC repl = NULL;
            if (!strcmp(name, "malloc")) repl = (FARPROC)traceMallocHook;
            else if (!strcmp(name, "calloc")) repl = (FARPROC)traceCallocHook;
            else if (!strcmp(name, "realloc")) repl = (FARPROC)traceReallocHook;
            else if (!strcmp(name, "free")) repl = (FARPROC)traceFreeHook;
            else if (!strcmp(name, "_aligned_malloc")) repl = (FARPROC)traceAlignedMallocHook;
            else if (!strcmp(name, "_aligned_free")) repl = (FARPROC)traceAlignedFreeHook;
            else if (!strcmp(name, "HeapAlloc")) repl = (FARPROC)traceHeapAllocHook;
            else if (!strcmp(name, "HeapReAlloc")) repl = (FARPROC)traceHeapReAllocHook;
            else if (!strcmp(name, "HeapFree")) repl = (FARPROC)traceHeapFreeHook;
            if (!repl) continue;
            DWORD oldProt = 0;
            FARPROC* slot = (FARPROC*)&slots[ti].u1.Function;
            if (VirtualProtect(slot, sizeof(*slot), PAGE_READWRITE, &oldProt)) {
                *slot = repl;
                VirtualProtect(slot, sizeof(*slot), oldProt, &oldProt);
            }
        }
    }
}

struct TraceSymInfo {
    DWORD SizeOfStruct;
    DWORD TypeIndex;
    ULONG64 Reserved[2];
    DWORD Index;
    DWORD Size;
    ULONG64 ModBase;
    DWORD Flags;
    ULONG64 Value;
    ULONG64 Address;
    DWORD Register;
    DWORD Scope;
    DWORD Tag;
    DWORD NameLen;
    DWORD MaxNameLen;
    CHAR Name[512];
};

static HMODULE gTracePatchedMods[64];
static int gTracePatchedCount = 0;

static void tracePatchModuleOnce(HMODULE mod)
{
    if (!mod) return;
    for (int i = 0; i < gTracePatchedCount; i++)
        if (gTracePatchedMods[i] == mod) return;
    if (gTracePatchedCount < 64) gTracePatchedMods[gTracePatchedCount++] = mod;
    tracePatchModuleIat(mod);
}

static void tracePatchNewAppModules(void)
{
    HANDLE snap = CreateToolhelp32Snapshot(TH32CS_SNAPMODULE, GetCurrentProcessId());
    if (snap == INVALID_HANDLE_VALUE) return;
    MODULEENTRY32 me;
    memset(&me, 0, sizeof(me));
    me.dwSize = sizeof(me);
    if (Module32First(snap, &me)) {
        do {
            const wchar_t* path = me.szExePath;
            bool ours = wcsstr(path, L"mybrowsers\\agave") != NULL ||
                        wcsstr(path, L"antjsb.dll") != NULL ||
                        wcsstr(path, L"argus.node") != NULL ||
                        wcsstr(path, L"agaveengine.dll") != NULL ||
                        wcsstr(path, L"libagave.dll") != NULL;
            if (ours) tracePatchModuleOnce(me.hModule);
        } while (Module32Next(snap, &me));
    }
    CloseHandle(snap);
}

static DWORD WINAPI tracePatchPoller(LPVOID)
{
    for (;;) {
        tracePatchNewAppModules();
        Sleep(2);
    }
    return 0;
}

static void agbMallocTraceInstall(void)
{
    if (!getenv("AGB_MALLOC_TRACE") || gTraceInit) return;
    HMODULE crt = GetModuleHandleA("ucrtbase.dll");
    if (!crt) crt = GetModuleHandleA("msvcrt.dll");
    if (crt) {
        gRealMalloc = (void* (__cdecl *)(size_t))(void*)GetProcAddress(crt, "malloc");
        gRealFree = (void (__cdecl *)(void*))(void*)GetProcAddress(crt, "free");
        gRealCalloc = (void* (__cdecl *)(size_t, size_t))(void*)GetProcAddress(crt, "calloc");
        gRealRealloc = (void* (__cdecl *)(void*, size_t))(void*)GetProcAddress(crt, "realloc");
        gRealAlignedMalloc = (void* (__cdecl *)(size_t, size_t))(void*)GetProcAddress(crt, "_aligned_malloc");
        gRealAlignedFree = (void (__cdecl *)(void*))(void*)GetProcAddress(crt, "_aligned_free");
    }
    if (!gRealMalloc || !gRealFree) return;
    HMODULE k32 = GetModuleHandleA("kernel32.dll");
    if (k32) {
        gRealHeapAlloc = (LPVOID (WINAPI *)(HANDLE, DWORD, SIZE_T))(void*)GetProcAddress(k32, "HeapAlloc");
        gRealHeapReAlloc = (LPVOID (WINAPI *)(HANDLE, DWORD, LPVOID, SIZE_T))(void*)GetProcAddress(k32, "HeapReAlloc");
        gRealHeapFree = (BOOL (WINAPI *)(HANDLE, DWORD, LPVOID))(void*)GetProcAddress(k32, "HeapFree");
    }
    gTraceAgaveBase = (uintptr_t)GetModuleHandleA("libagave.dll");
    InitializeCriticalSection(&gTraceLock);
    gTracePtrCap = 1u << 20;
    gTracePtrs = (TracePtrRec*)HeapAlloc(GetProcessHeap(), HEAP_ZERO_MEMORY,
                                         gTracePtrCap * sizeof(TracePtrRec));
    gTraceSiteCap = 8192;
    gTraceSites = (TraceSiteRec*)HeapAlloc(GetProcessHeap(), HEAP_ZERO_MEMORY,
                                           gTraceSiteCap * sizeof(TraceSiteRec));
    if (!gTracePtrs || !gTraceSites) return;
    HMODULE mods[8];
    int nm = 0;
    mods[nm++] = GetModuleHandleA(NULL);
    mods[nm++] = GetModuleHandleA("libagave.dll");
    mods[nm++] = GetModuleHandleA("antjsb.dll");
    mods[nm++] = GetModuleHandleA("agaveengine.dll");
    for (int i = 0; i < nm; i++)
        if (mods[i]) tracePatchModuleOnce(mods[i]);
    gTraceInit = true;
    InterlockedExchange(&gTraceOn, 1);
    /* Patch modules like argus.node as soon as the page's JS loads them, even if
     * the UI thread is busy inside a script tick. */
    CreateThread(NULL, 0, tracePatchPoller, NULL, 0, NULL);
    fprintf(stderr, "[mtrace] installed modules=%d\n", nm);
}

static void agbMallocTraceProbe(void)
{
    static DWORD startTick = 0, lastTick = 0;
    if (!gTraceInit || !getenv("AGB_MALLOC_TRACE")) return;
    DWORD now = GetTickCount();
    if (!startTick) startTick = now ? now : 1;
    static DWORD lastPatchTick = 0;
    if (now - lastPatchTick >= 50) { lastPatchTick = now; tracePatchNewAppModules(); }
    DWORD interval = 3000;
    const char* iv = getenv("AGB_MALLOC_TRACE_INTERVAL_MS");
    if (iv && atoi(iv) > 0) interval = (DWORD)atoi(iv);
    if (lastTick && now - lastTick < interval) return;
    if (!lastTick && now - startTick < 2000) return;
    lastTick = now;
    tracePatchNewAppModules();

    typedef BOOL (WINAPI *PSymInitialize)(HANDLE, PCSTR, BOOL);
    typedef BOOL (WINAPI *PSymFromAddr)(HANDLE, DWORD64, PDWORD64, struct TraceSymInfo*);
    typedef BOOL (WINAPI *PSymSetOptions)(DWORD);
    typedef BOOL (WINAPI *PSymRefreshModuleList)(HANDLE);
    static PSymInitialize pSymInit = NULL;
    static PSymFromAddr pSymFrom = NULL;
    static bool symTried = false;
    bool nosym = getenv("AGB_MALLOC_TRACE_NOSYM") != NULL;
    if (!symTried && !nosym) {
        symTried = true;
        HMODULE dbg = LoadLibraryA("dbghelp.dll");
        if (dbg) {
            pSymInit = (PSymInitialize)(void*)GetProcAddress(dbg, "SymInitialize");
            pSymFrom = (PSymFromAddr)(void*)GetProcAddress(dbg, "SymFromAddr");
            PSymSetOptions pOpt = (PSymSetOptions)(void*)GetProcAddress(dbg, "SymSetOptions");
            PSymRefreshModuleList pRefr = (PSymRefreshModuleList)(void*)GetProcAddress(dbg, "SymRefreshModuleList");
            if (pOpt) pOpt(0x00000002 | 0x00000010); /* UNDNAME|DEFERRED_LOADS (avoid LOAD_LINES: huge PDB memory) */
            if (pSymInit) {
                BOOL ok = pSymInit(GetCurrentProcess(), NULL, TRUE);
                fprintf(stderr, "[mtrace] SymInitialize ok=%d err=%lu\n", (int)ok, (unsigned long)GetLastError());
            }
            if (pRefr) pRefr(GetCurrentProcess());
        }
    }

    TraceSiteRec* snap = (TraceSiteRec*)HeapAlloc(GetProcessHeap(), HEAP_ZERO_MEMORY,
                                                  gTraceSiteCap * sizeof(TraceSiteRec));
    if (!snap) return;
    size_t used = 0, liveBytesTotal = 0, liveCountTotal = 0;
    EnterCriticalSection(&gTraceLock);
    memcpy(snap, gTraceSites, gTraceSiteCap * sizeof(TraceSiteRec));
    used = gTraceSiteUsed;
    for (size_t i = 0; i < gTraceSiteCap; i++) {
        liveBytesTotal += gTraceSites[i].liveBytes;
        liveCountTotal += gTraceSites[i].liveCount;
    }
    LeaveCriticalSection(&gTraceLock);

    fprintf(stderr, "[mtrace +%lums] live=%.2fMB blocks=%zu sites=%zu alloc=%ld free=%ld hits=%ld\n",
            (unsigned long)(now - startTick), liveBytesTotal / 1048576.0,
            liveCountTotal, used, gTraceAllocCalls, gTraceFreeCalls, gTraceFreeHits);
    for (int pass = 0; pass < (nosym ? 0 : 80); pass++) {
        size_t best = (size_t)-1;
        for (size_t i = 0; i < gTraceSiteCap; i++)
            if (snap[i].site && snap[i].liveBytes &&
                (best == (size_t)-1 || snap[i].liveBytes > snap[best].liveBytes))
                best = i;
        if (best == (size_t)-1) break;
        TraceSiteRec r = snap[best];
        snap[best].liveBytes = 0;
        HMODULE mod = NULL;
        uintptr_t off = r.site;
        char modname[128] = "?";
        if (GetModuleHandleExA(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS |
                               GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT,
                               (LPCSTR)r.site, &mod) && mod) {
            off = r.site - (uintptr_t)mod;
            char full[MAX_PATH] = {0};
            GetModuleFileNameA(mod, full, MAX_PATH);
            const char* sl = strrchr(full, '\\');
            snprintf(modname, sizeof(modname), "%s", sl ? sl + 1 : full);
        }
        char symName[512] = {0};
        if (pSymFrom) {
            TraceSymInfo si;
            memset(&si, 0, sizeof(si));
            si.SizeOfStruct = 88;
            si.MaxNameLen = (DWORD)sizeof(si.Name);
            DWORD64 disp = 0;
            if (pSymFrom(GetCurrentProcess(), (DWORD64)r.site, &disp, &si) && si.Name[0]) {
                if (disp) snprintf(symName, sizeof(symName), "%s+0x%llx", si.Name, (unsigned long long)disp);
                else snprintf(symName, sizeof(symName), "%s", si.Name);
            }
        }
        fprintf(stderr, "[mtrace] live=%8.1fKB blocks=%6zu total=%.1fMB/%zu %s+0x%llx %s\n",
                r.liveBytes / 1024.0, r.liveCount, r.totalBytes / 1048576.0,
                r.totalCount, modname, (unsigned long long)off, symName);
    }
    HeapFree(GetProcessHeap(), 0, snap);
}

/* Diagnostics: AGB_MEM_HEAPS=1 once (after 3s) walks every Windows heap and
 * reports busy bytes per heap, separating native C/C++ heap usage (agave DOM /
 * layout / ant non-cage allocations) from untracked VirtualAlloc regions. */
static int tracePtrIsTracked(void* p)
{
    if (!gTraceInit || !gTracePtrs || !gTracePtrCap) return 0;
    int found = 0;
    EnterCriticalSection(&gTraceLock);
    size_t mask = gTracePtrCap - 1;
    size_t i = traceHash((uintptr_t)p, gTracePtrCap);
    for (size_t k = 0; k < gTracePtrCap; k++) {
        TracePtrRec* r = &gTracePtrs[i];
        if (r->ptr == NULL) break;
        if (r->ptr == p) { found = 1; break; }
        i = (i + 1) & mask;
    }
    LeaveCriticalSection(&gTraceLock);
    return found;
}

static void agbMemHeapProbe(void)
{
    static int done = 0;
    static DWORD startTick = 0;
    static DWORD lastTick = 0;

    if (!getenv("AGB_MEM_HEAPS"))
        return;

    DWORD now = GetTickCount();
    if (!startTick)
        startTick = now ? now : 1;
    const char* intervalEnv = getenv("AGB_MEM_HEAPS_INTERVAL_MS");
    DWORD interval = intervalEnv ? (DWORD)atoi(intervalEnv) : 0;

    if (interval) {
        if (lastTick && now - lastTick < interval)
            return;
        if (!lastTick && now - startTick < 3000)
            return;
        lastTick = now;
    } else {
        if (done || now - startTick < 3000)
            return;
        done = 1;
    }

    HANDLE heaps[64];
    DWORD count = GetProcessHeaps(64, heaps);
    size_t totalBusy = 0, totalBlocks = 0;
    int utrack = getenv("AGB_MEM_HEAPS_UNTRACKED") && gTraceInit;
    size_t utBytes = 0, utBlocks = 0;
    struct { size_t size; void* ptr; DWORD heap; } utop[24];
    int utopCount = 0;
    memset(utop, 0, sizeof(utop));
    size_t bucketBytes[6] = {0,0,0,0,0,0};
    size_t bucketCount[6] = {0,0,0,0,0,0};
    size_t typeBytes[8] = {0};
    size_t typeBlocks[8] = {0};
    struct { size_t size; void* ptr; DWORD heap; } top[16];
    int topCount = 0;
    struct { HMODULE mod; uintptr_t off; size_t bytes; size_t blocks; } vt[24];
    int vtCount = 0;
    memset(vt, 0, sizeof(vt));
    struct { size_t size; size_t count; size_t bytes; void* sample; } sh[32];
    int shCount = 0;
    memset(sh, 0, sizeof(sh));
    for (DWORD i = 0; i < count && i < 64; i++) {
        size_t busy = 0, blocks = 0, largest = 0, freeBytes = 0;
        MEMORY_BASIC_INFORMATION mbi;
        size_t region = 0;
        if (VirtualQuery((LPCVOID)heaps[i], &mbi, sizeof(mbi)))
            region = mbi.RegionSize;
        if (HeapLock(heaps[i])) {
            PROCESS_HEAP_ENTRY e;
            memset(&e, 0, sizeof(e));
            size_t guard = 0;
            while (HeapWalk(heaps[i], &e) && guard++ < 4000000) {
                if (e.wFlags & PROCESS_HEAP_ENTRY_BUSY) {
                    busy += e.cbData;
                    blocks++;
                    if (e.cbData > largest) largest = e.cbData;
                    if (utrack && e.lpData != (void*)gTracePtrs && e.lpData != (void*)gTraceSites &&
                        !tracePtrIsTracked(e.lpData)) {
                        utBytes += e.cbData;
                        utBlocks++;
                        if (utopCount < 24 || e.cbData > utop[utopCount - 1].size) {
                            int pos = utopCount < 24 ? utopCount++ : 23;
                            while (pos > 0 && utop[pos - 1].size < e.cbData) {
                                if (pos < 24) utop[pos] = utop[pos - 1];
                                pos--;
                            }
                            utop[pos].size = e.cbData;
                            utop[pos].ptr = e.lpData;
                            utop[pos].heap = i;
                        }
                    }
                    {
                        MEMORY_BASIC_INFORMATION bmbi;
                        int ti = 0;
                        if (VirtualQuery(e.lpData, &bmbi, sizeof(bmbi))) {
                            if (bmbi.Type == MEM_IMAGE) ti = 1;
                            else if (bmbi.Type == MEM_MAPPED) ti = 2;
                            else if (bmbi.Type == MEM_PRIVATE) ti = 3;
                        }
                        typeBytes[ti] += e.cbData;
                        typeBlocks[ti]++;
                    }
                    {
                        int si = -1;
                        for (int k = 0; k < shCount; k++)
                            if (sh[k].size == e.cbData) { si = k; break; }
                        if (si < 0) {
                            if (shCount < 32) si = shCount++;
                            else {
                                int min = 0;
                                for (int k = 1; k < 32; k++)
                                    if (sh[k].count < sh[min].count) min = k;
                                if (sh[min].count < 8) {
                                    sh[min].size = e.cbData;
                                    sh[min].count = 0;
                                    sh[min].bytes = 0;
                                    sh[min].sample = e.lpData;
                                    si = min;
                                }
                            }
                        }
                        if (si >= 0) {
                            sh[si].count++;
                            sh[si].bytes += e.cbData;
                            if (!sh[si].sample) sh[si].sample = e.lpData;
                        }
                    }
                    if (e.cbData >= 8 && e.lpData) {
                        uintptr_t q = 0;
                        memcpy(&q, e.lpData, sizeof(q));
                        HMODULE vmod = NULL;
                        if (q && GetModuleHandleExA(
                                GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS |
                                GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT,
                                (LPCSTR)q, &vmod) && vmod) {
                            uintptr_t voff = q - (uintptr_t)vmod;
                            int vi = -1;
                            for (int k = 0; k < vtCount; k++)
                                if (vt[k].mod == vmod && vt[k].off == voff) { vi = k; break; }
                            if (vi < 0) {
                                if (vtCount < 24) vi = vtCount++;
                                else {
                                    int min = 0;
                                    for (int k = 1; k < 24; k++)
                                        if (vt[k].bytes < vt[min].bytes) min = k;
                                    if (vt[min].bytes < e.cbData) {
                                        vt[min].mod = vmod;
                                        vt[min].off = voff;
                                        vt[min].bytes = 0;
                                        vt[min].blocks = 0;
                                        vi = min;
                                    }
                                }
                            }
                            if (vi >= 0) {
                                vt[vi].bytes += e.cbData;
                                vt[vi].blocks++;
                            }
                        }
                    }
                    int b = e.cbData >= (1u << 20) ? 0 :
                            e.cbData >= (256u << 10) ? 1 :
                            e.cbData >= (64u << 10) ? 2 :
                            e.cbData >= (16u << 10) ? 3 :
                            e.cbData >= (4u << 10) ? 4 : 5;
                    bucketBytes[b] += e.cbData;
                    bucketCount[b]++;
                    if (topCount < 16 || e.cbData > top[topCount - 1].size) {
                        int pos = topCount < 16 ? topCount++ : 15;
                        while (pos > 0 && top[pos - 1].size < e.cbData) {
                            if (pos < 16) top[pos] = top[pos - 1];
                            pos--;
                        }
                        top[pos].size = e.cbData;
                        top[pos].ptr = e.lpData;
                        top[pos].heap = i;
                    }
                } else if (!(e.wFlags & (PROCESS_HEAP_REGION | PROCESS_HEAP_UNCOMMITTED_RANGE))) {
                    freeBytes += e.cbData;
                }
            }
            HeapUnlock(heaps[i]);
        }
        totalBusy += busy;
        totalBlocks += blocks;
        appLog("[memheap %lu] handle=%p region=%.2fMB busy=%.2fMB free=%.2fMB blocks=%zu largest=%.2fMB",
               (unsigned long)i, (void*)heaps[i], region / 1048576.0,
               busy / 1048576.0, freeBytes / 1048576.0, blocks, largest / 1048576.0);
    }
    appLog("[memheap +%lums] total busy=%.2fMB blocks=%zu", (unsigned long)(now - startTick), totalBusy / 1048576.0, totalBlocks);
    appLog("[memheap +%lums] hist >=1M:%zu(%.1fMB) 256K-1M:%zu(%.1fMB) 64-256K:%zu(%.1fMB) 16-64K:%zu(%.1fMB) 4-16K:%zu(%.1fMB) <4K:%zu(%.1fMB)",
           (unsigned long)(now - startTick),
           bucketCount[0], bucketBytes[0] / 1048576.0,
           bucketCount[1], bucketBytes[1] / 1048576.0,
           bucketCount[2], bucketBytes[2] / 1048576.0,
           bucketCount[3], bucketBytes[3] / 1048576.0,
           bucketCount[4], bucketBytes[4] / 1048576.0,
           bucketCount[5], bucketBytes[5] / 1048576.0);
    appLog("[memheap +%lums] type image=%zu(%.2fMB) mapped=%zu(%.2fMB) private=%zu(%.2fMB) unknown=%zu(%.2fMB)",
           (unsigned long)(now - startTick),
           typeBlocks[1], typeBytes[1] / 1048576.0,
           typeBlocks[2], typeBytes[2] / 1048576.0,
           typeBlocks[3], typeBytes[3] / 1048576.0,
           typeBlocks[0], typeBytes[0] / 1048576.0);
    for (int pass = 0; pass < 16; pass++) {
        int best = -1;
        for (int k = 0; k < vtCount; k++)
            if (vt[k].bytes > 0 && (best < 0 || vt[k].bytes > vt[best].bytes)) best = k;
        if (best < 0) break;
        char modpath[MAX_PATH] = {0};
        GetModuleFileNameA(vt[best].mod, modpath, MAX_PATH);
        const char* slash = strrchr(modpath, '\\');
        const char* base = slash ? slash + 1 : modpath;
        appLog("[memheap] vtable[%d] %.2fMB blocks=%zu %s+0x%llx",
               pass, vt[best].bytes / 1048576.0, vt[best].blocks,
               base, (unsigned long long)vt[best].off);
        vt[best].bytes = 0;
    }
    for (int pass = 0; pass < 16; pass++) {
        int best = -1;
        for (int k = 0; k < shCount; k++)
            if (sh[k].count > 0 && (best < 0 || sh[k].bytes > sh[best].bytes)) best = k;
        if (best < 0) break;
        unsigned char smp[32] = {0};
        if (sh[best].sample) memcpy(smp, sh[best].sample, sizeof(smp));
        char asc[33];
        for (int c = 0; c < 32; c++) asc[c] = (smp[c] >= 32 && smp[c] < 127) ? (char)smp[c] : '.';
        asc[32] = 0;
        appLog("[memheap] sz[%d] size=%zu count=%zu bytes=%.2fMB sample=\"%s\"",
               pass, sh[best].size, sh[best].count, sh[best].bytes / 1048576.0, asc);
        sh[best].count = 0;
    }
    for (int i = 0; i < topCount; i++) {
        unsigned char head[16] = {0};
        if (top[i].ptr)
            memcpy(head, top[i].ptr, sizeof(head));
        appLog("[memheap] top[%d] heap=%lu size=%.2fMB head=%02x%02x%02x%02x%02x%02x%02x%02x %02x%02x%02x%02x%02x%02x%02x%02x",
               i, (unsigned long)top[i].heap, top[i].size / 1048576.0,
               head[0], head[1], head[2], head[3], head[4], head[5], head[6], head[7],
               head[8], head[9], head[10], head[11], head[12], head[13], head[14], head[15]);
    }
    if (utrack) {
        appLog("[memheap] untracked busy=%.2fMB blocks=%zu", utBytes / 1048576.0, utBlocks);
        for (int i = 0; i < utopCount; i++) {
            unsigned char head[16] = {0};
            if (utop[i].ptr) memcpy(head, utop[i].ptr, sizeof(head));
            char asc[17];
            for (int c = 0; c < 16; c++) asc[c] = (head[c] >= 32 && head[c] < 127) ? (char)head[c] : '.';
            asc[16] = 0;
            appLog("[memheap] utop[%d] size=%zu head=%02x%02x%02x%02x %02x%02x%02x%02x \"%s\"",
                   i, utop[i].size, head[0], head[1], head[2], head[3],
                   head[4], head[5], head[6], head[7], asc);
            if (i < 4 && utop[i].ptr) {
                uint64_t qs[16] = {0};
                memcpy(qs, utop[i].ptr, sizeof(qs));
                appLog("[memheap] utop[%d] q0=%llx q1=%llx q2=%llx q3=%llx q4=%llx q5=%llx q6=%llx q7=%llx",
                       i, (unsigned long long)qs[0], (unsigned long long)qs[1],
                       (unsigned long long)qs[2], (unsigned long long)qs[3],
                       (unsigned long long)qs[4], (unsigned long long)qs[5],
                       (unsigned long long)qs[6], (unsigned long long)qs[7]);
                HMODULE qm = NULL;
                if (qs[1] && GetModuleHandleExA(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS |
                        GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT, (LPCSTR)(uintptr_t)qs[1], &qm) && qm) {
                    char mp[MAX_PATH] = {0};
                    GetModuleFileNameA(qm, mp, MAX_PATH);
                    const char* sl = strrchr(mp, '\\');
                    appLog("[memheap] utop[%d] q1 module=%s base=%p", i, sl ? sl + 1 : mp, (void*)qm);
                }
            }
        }
    }
}

static void agbMemStatsProbe(void)
{
    static DWORD startTick = 0;
    static DWORD last = 0;
    DWORD now;
    DWORD interval = 15000;

    if (!getenv("AGB_MEM_STATS"))
        return;
    now = GetTickCount();
    if (!startTick)
        startTick = now ? now : 1;
    const char* intervalEnv = getenv("AGB_MEM_STATS_INTERVAL_MS");
    if (intervalEnv && atoi(intervalEnv) > 0)
        interval = (DWORD)atoi(intervalEnv);
    if (last && now - last < interval)
        return;
    last = now;

    {
        PROCESS_MEMORY_COUNTERS_EX pmc;
        memset(&pmc, 0, sizeof(pmc));
        K32GetProcessMemoryInfo(GetCurrentProcess(), (PROCESS_MEMORY_COUNTERS*)&pmc, sizeof(pmc));
        appLog("[memstats +%lums] private %.1f MB ws %.1f MB",
               (unsigned long)(now - startTick),
               pmc.PrivateUsage / (1024.0 * 1024.0), pmc.WorkingSetSize / (1024.0 * 1024.0));
    }

    if (g.appEngine) {
        const char* statsScript = "JSON.stringify(Ant.stats())";
        char* err = NULL;
        AntbValue* r = antb_eval(g.appEngine,
            statsScript, (int)strlen(statsScript), &err);
        if (r) {
            char* text = antb_to_utf8(r);
            if (text) {
                appLog("[ASTATS +%lums] %s", (unsigned long)(now - startTick), text);
                antb_free(text);
            }
            antb_value_release(r);
        }
        if (err) {
            appLog("[ASTATS] eval error: %s", err);
            antb_free(err);
        }
    }

    for (size_t i = 0; i < g.windows.size(); ++i) {
        AppWindow* w = g.windows[i];
        if (!w || !w->view)
            continue;
        agave_webview_eval(w->view,
            "(function(){var s;"
            "try{ s=(typeof __agbAntStats==='function')?__agbAntStats():JSON.stringify(Ant.stats()); }catch(e){ s='ERR:'+e; }"
            "try{ s+=' DOMNODES='+document.querySelectorAll('*').length+' DIVS='+document.getElementsByTagName('div').length; }catch(e){ s+=' DOMERR'; }"
            "if(typeof agavePostMessage==='function')agavePostMessage('[VSTATS] '+s); else if(typeof alert==='function')alert('[VSTATS] '+s);"
            "})()");
        break;
    }
}

/* ------------------------------------------------------------------------- */
/* native API broker (M1)                                                    */
/* ------------------------------------------------------------------------- */

static std::string brokerRespOk(int id, const apphost::Json& result)
{
    apphost::Json o = apphost::Json::makeObject();
    o.set("id", apphost::Json::makeNumber(id));
    o.set("kind", apphost::Json::makeString("resp"));
    o.set("ok", apphost::Json::makeBool(true));
    o.set("result", result);
    return o.dump();
}

static std::string brokerRespErr(int id, const std::string& code,
                                 const std::string& message)
{
    apphost::Json err = apphost::Json::makeObject();
    err.set("code", apphost::Json::makeString(code));
    err.set("message", apphost::Json::makeString(message));
    err.set("detail", apphost::Json::makeNull());
    apphost::Json o = apphost::Json::makeObject();
    o.set("id", apphost::Json::makeNumber(id));
    o.set("kind", apphost::Json::makeString("resp"));
    o.set("ok", apphost::Json::makeBool(false));
    o.set("error", err);
    return o.dump();
}

static std::string brokerEventJson(const std::string& name,
                                   const std::string& payloadJson)
{
    std::string env = "{\"kind\":\"event\",\"name\":";
    env += apphost::jsonQuote(name);
    env += ",\"payload\":";
    env += payloadJson.empty() ? "null" : payloadJson;
    env += "}";
    return env;
}

static bool deliverHostBroker(bool appRealm, int windowId, const std::string& envelope)
{
    if (appRealm) {
        if (!g.appEngine) {
            appLog("[broker] drop app response without App Realm");
            return false;
        }
        if (!evalInApp("__agaveHostDeliver", envelope)) {
            appLog("[broker] app deliver failed id-window=%d", windowId);
            return false;
        }
        return true;
    }

    AppWindow* w = findWindow(windowId);
    if (!w || !w->view)
        return false;
    std::string script = "window.__agaveHostDeliver(" + jsQuote(envelope) + ");";
    int rc = agave_webview_eval(w->view, script.c_str());
    if (rc != AGW_CMD_OK) {
        appLog("[broker] view %d deliver not queued (%d)", windowId, rc);
        return false;
    }
    return true;
}

/* ------------------------------------------------------------------------- */
/* virtual app origin: App Realm route bridge (M10)                           */
/* ------------------------------------------------------------------------- */

static void completeWebOriginRequestRaw(unsigned long long id, int status,
                                        const std::string& statusText,
                                        const std::vector<std::pair<std::string, std::string> >& headers,
                                        const std::string& body)
{
    std::vector<AgaveOriginHeader> hs;
    hs.reserve(headers.size());
    for (size_t i = 0; i < headers.size(); ++i) {
        AgaveOriginHeader h;
        h.name = headers[i].first.c_str();
        h.value = headers[i].second.c_str();
        hs.push_back(h);
    }
    AgaveOriginResponse resp;
    resp.status = status;
    resp.status_text = statusText.empty() ? NULL : statusText.c_str();
    resp.headers = hs.empty() ? NULL : &hs[0];
    resp.header_count = (int)hs.size();
    resp.body = body.empty() ? NULL : reinterpret_cast<const unsigned char*>(body.data());
    resp.body_length = (unsigned long long)body.size();
    if (!agave_webview_complete_origin(id, &resp))
        appLog("[web] response dropped (cancelled/unknown) id=%llu", id);
}

static void removePendingWebRoute(unsigned long long id)
{
    for (size_t i = 0; i < g.pendingWebRoutes.size(); ++i) {
        if (g.pendingWebRoutes[i].id == id) {
            g.pendingWebRoutes.erase(g.pendingWebRoutes.begin() + (long)i);
            return;
        }
    }
}

static void completeWebOriginError(unsigned long long id, int status,
                                   const std::string& statusText, const std::string& text)
{
    std::vector<std::pair<std::string, std::string> > headers;
    headers.push_back(std::make_pair(std::string("Content-Type"),
                                     std::string("text/plain; charset=utf-8")));
    char len[32];
    _snprintf(len, sizeof(len) - 1, "%u", (unsigned)text.size());
    len[sizeof(len) - 1] = 0;
    headers.push_back(std::make_pair(std::string("Content-Length"), std::string(len)));
    completeWebOriginRequestRaw(id, status, statusText, headers, text);
    removePendingWebRoute(id);
}

static void handleWebOriginRequest(WebOriginRequestData* data)
{
    using apphost::Json;
    if (!data)
        return;
    unsigned long long id = data->id;
    if (!g.webEnabled || !g.appEngine || g.quitting) {
        completeWebOriginError(id, 503, "Service Unavailable", "Service Unavailable");
        delete data;
        return;
    }

    PendingWebRoute pending;
    pending.id = id;
    pending.deadline = GetTickCount() + 30000u;
    g.pendingWebRoutes.push_back(pending);

    Json headers = Json::makeObject();
    for (size_t i = 0; i < data->headers.size(); ++i)
        headers.set(data->headers[i].first, Json::makeString(data->headers[i].second));

    Json req = Json::makeObject();
    req.set("method", Json::makeString(data->method));
    req.set("url", Json::makeString(data->url));
    req.set("path", Json::makeString(data->path));
    req.set("query", Json::makeString(data->query));
    req.set("headers", headers);
    std::string b64;
    if (!data->body.empty())
        b64 = base64Encode(reinterpret_cast<const unsigned char*>(data->body.data()),
                           data->body.size());
    req.set("body", Json::makeString(b64));

    Json env = Json::makeObject();
    env.set("kind", Json::makeString("webReq"));
    env.set("id", Json::makeNumber((double)id));
    env.set("request", req);

    std::string payload = env.dump();
    delete data;
    if (!deliverHostBroker(true, 0, payload)) {
        appLog("[web] cannot deliver route request id=%llu", id);
        completeWebOriginError(id, 500, "Internal Server Error", "App route delivery failed");
    }
}

static void handleWebResponseEnvelope(const apphost::Json& env)
{
    using apphost::Json;
    const Json* idv = env.find("id");
    if (!idv || !idv->isNumber()) {
        appLog("[web] webResp missing id");
        return;
    }
    unsigned long long id = (unsigned long long)idv->number;
    bool pending = false;
    for (size_t i = 0; i < g.pendingWebRoutes.size(); ++i) {
        if (g.pendingWebRoutes[i].id == id) { pending = true; break; }
    }
    if (!pending) {
        appLog("[web] late route response ignored id=%llu", id);
        return;
    }

    const Json* respv = env.find("response");
    if (!respv || !respv->isObject()) {
        appLog("[web] route response %llu is not an object", id);
        completeWebOriginError(id, 500, "Internal Server Error", "Invalid route response");
        return;
    }
    const Json& r = *respv;

    int status = 200;
    if (const Json* sv = r.find("status")) {
        if (!sv->isNumber() || sv->number != (double)(int)sv->number ||
            (int)sv->number < 100 || (int)sv->number > 599) {
            appLog("[web] route response %llu has invalid status", id);
            completeWebOriginError(id, 500, "Internal Server Error", "Invalid route status");
            return;
        }
        status = (int)sv->number;
    }

    std::string statusText;
    if (const Json* stv = r.find("statusText")) {
        if (stv->isString())
            statusText = stv->string;
    }

    std::vector<std::pair<std::string, std::string> > headers;
    if (const Json* hv = r.find("headers")) {
        if (!hv->isObject()) {
            appLog("[web] route response %llu headers must be an object", id);
            completeWebOriginError(id, 500, "Internal Server Error", "Invalid route headers");
            return;
        }
        for (size_t i = 0; i < hv->props.size(); ++i) {
            const std::string& name = hv->props[i].first;
            const Json& value = hv->props[i].second;
            std::string text;
            if (value.isString()) {
                text = value.string;
            } else if (value.isNumber()) {
                char buf[64];
                _snprintf(buf, sizeof(buf) - 1, "%g", value.number);
                buf[sizeof(buf) - 1] = 0;
                text = buf;
            } else {
                appLog("[web] route response %llu header %s has invalid value", id, name.c_str());
                completeWebOriginError(id, 500, "Internal Server Error", "Invalid route headers");
                return;
            }
            headers.push_back(std::make_pair(name, text));
        }
    }

    std::string body;
    std::string encoding = "utf8";
    if (const Json* ev = r.find("bodyEncoding")) {
        if (!ev->isString() || (ev->string != "utf8" && ev->string != "base64")) {
            appLog("[web] route response %llu has invalid bodyEncoding", id);
            completeWebOriginError(id, 500, "Internal Server Error", "Invalid route body encoding");
            return;
        }
        encoding = ev->string;
    }
    if (const Json* bv = r.find("body")) {
        if (bv->isString()) {
            if (encoding == "base64") {
                std::vector<unsigned char> bytes;
                if (!bytesFromBase64(bv->string, &bytes)) {
                    appLog("[web] route response %llu body is not valid base64", id);
                    completeWebOriginError(id, 500, "Internal Server Error", "Invalid route body");
                    return;
                }
                if (!bytes.empty())
                    body.assign(reinterpret_cast<const char*>(&bytes[0]), bytes.size());
            } else {
                body = bv->string;
            }
        } else if (!bv->isNull()) {
            appLog("[web] route response %llu body must be a string", id);
            completeWebOriginError(id, 500, "Internal Server Error", "Invalid route body");
            return;
        }
    }
    if (body.size() > kWebRouteMaxResponseBytes) {
        appLog("[web] route response %llu exceeds %llu bytes", id, kWebRouteMaxResponseBytes);
        completeWebOriginError(id, 500, "Internal Server Error", "Response exceeds 8 MiB limit");
        return;
    }

    removePendingWebRoute(id);
    completeWebOriginRequestRaw(id, status, statusText,
                                status == 204 || status == 304 ? std::vector<std::pair<std::string, std::string> >() : headers,
                                status == 204 || status == 304 ? std::string() : body);
}

static void checkWebRouteTimeouts(void)
{
    DWORD now = GetTickCount();
    for (size_t i = 0; i < g.pendingWebRoutes.size();) {
        if ((LONG)(now - g.pendingWebRoutes[i].deadline) >= 0) {
            unsigned long long id = g.pendingWebRoutes[i].id;
            g.pendingWebRoutes.erase(g.pendingWebRoutes.begin() + (long)i);
            appLog("[web] route handler timeout id=%llu after 30000ms", id);
            std::vector<std::pair<std::string, std::string> > headers;
            headers.push_back(std::make_pair(std::string("Content-Type"),
                                             std::string("text/plain; charset=utf-8")));
            std::string text = "Gateway Timeout";
            headers.push_back(std::make_pair(std::string("Content-Length"),
                                             std::string("15")));
            completeWebOriginRequestRaw(id, 504, "Gateway Timeout", headers, text);
        } else {
            ++i;
        }
    }
}

static bool windowCapabilityAllows(const AppWindow* w, const std::string& module,
                                   const std::string& method)
{
    if (!w)
        return false;
    apphost::CapabilitySet caps;
    std::string err;
    if (!apphost::parseJson(w->capabilitiesJson, &caps.raw, &err) || !caps.raw.isObject())
        return false;
    return caps.allows(module, method);
}

static bool serviceNameValid(const std::string& s)
{
    if (s.empty())
        return false;
    for (size_t i = 0; i < s.size(); ++i) {
        unsigned char c = (unsigned char)s[i];
        if (i == 0 && !(isalpha(c) || c == '_'))
            return false;
        if (!(isalnum(c) || c == '_' || (i > 0 && c == '-')))
            return false;
    }
    return true;
}

static bool serviceMethodValid(const std::string& s)
{
    if (s.empty())
        return false;
    for (size_t i = 0; i < s.size(); ++i) {
        unsigned char c = (unsigned char)s[i];
        if (i == 0 && !(isalpha(c) || c == '_' || c == '$'))
            return false;
        if (!(isalnum(c) || c == '_' || c == '$'))
            return false;
    }
    return true;
}

static bool sourceCapabilityAllowsService(const AppWindow* w, const std::string& service,
                                          const std::string& methodOrEvent)
{
    if (!w)
        return false;
    apphost::CapabilitySet caps;
    std::string err;
    if (!apphost::parseJson(w->capabilitiesJson, &caps.raw, &err) || !caps.raw.isObject())
        return false;
    if (caps.allows("services", service + "." + methodOrEvent))
        return true;
    if (caps.allows("services", service))
        return true;
    if (caps.allows("services", "*"))
        return true;
    return false;
}

static void sendServiceCancelToApp(int callId, const std::string& reason)
{
    using apphost::Json;
    if (!g.appEngine)
        return;
    Json env = Json::makeObject();
    env.set("kind", Json::makeString("serviceCancel"));
    env.set("callId", Json::makeNumber(callId));
    env.set("reason", Json::makeString(reason));
    deliverHostBroker(true, 0, env.dump());
}

static void invalidateWindowServiceResources(int windowId)
{
    for (size_t i = 0; i < g.pendingServiceCalls.size();) {
        const PendingServiceCall& p = g.pendingServiceCalls[i];
        if (!p.appRealm && p.windowId == windowId) {
            int callId = p.callId;
            g.pendingServiceCalls.erase(g.pendingServiceCalls.begin() + (long)i);
            sendServiceCancelToApp(callId, "window-closed");
        } else {
            ++i;
        }
    }
}

static void appendHostTestReport(const std::string& tag, const apphost::Json& data)
{
    const char* path = getenv("AGAVE_HOST_TEST_REPORT");
    if (!path || !path[0])
        return;

    apphost::Json line = apphost::Json::makeObject();
    line.set("tag", apphost::Json::makeString(tag));
    line.set("data", data);
    std::string text = line.dump() + "\n";

    std::wstring wide = utf8ToWide(path);
    HANDLE f = CreateFileW(wide.c_str(), FILE_APPEND_DATA,
                           FILE_SHARE_READ | FILE_SHARE_WRITE, NULL,
                           OPEN_ALWAYS, FILE_ATTRIBUTE_NORMAL, NULL);
    if (f == INVALID_HANDLE_VALUE) {
        appLog("[broker] cannot open test report: %s (err=%lu)", path,
               (unsigned long)GetLastError());
        return;
    }
    DWORD written = 0;
    WriteFile(f, text.data(), (DWORD)text.size(), &written, NULL);
    FlushFileBuffers(f);
    CloseHandle(f);
}

static void respondBrokerOk(bool appRealm, int windowId, int id,
                            const apphost::Json& result)
{
    deliverHostBroker(appRealm, windowId, brokerRespOk(id, result));
}

static void respondBrokerErr(bool appRealm, int windowId, int id,
                             const std::string& code, const std::string& message)
{
    deliverHostBroker(appRealm, windowId, brokerRespErr(id, code, message));
}

static void handleSecretsRequest(const BrokerInboxItem& src, int id,
                                 const std::string& method, const apphost::Json* arg0,
                                 const apphost::Json* arg1)
{
    using apphost::Json;

    if (method == "clear") {
        std::vector<unsigned char> key;
        bool keyExists = false;
        std::string kerr;
        if (!loadSecretsKeyIfExists(&key, &keyExists, &kerr)) {
            respondBrokerErr(src.appRealm, src.windowId, id, "E_SECRET_DECRYPT", kerr);
            return;
        }
        apphost::Json store;
        bool storeExists = false;
        std::string serr;
        if (!loadSecretsStoreIfExists(&store, &storeExists, &serr)) {
            respondBrokerErr(src.appRealm, src.windowId, id, "E_SECRET_DECRYPT", serr);
            return;
        }
        if (!storeExists) {
            respondBrokerOk(src.appRealm, src.windowId, id, Json::makeBool(true));
            return;
        }
        if (!verifySecretsStoreEntries(store, keyExists, key, &serr)) {
            respondBrokerErr(src.appRealm, src.windowId, id, "E_SECRET_DECRYPT", serr);
            return;
        }
        Json* entries = store.find("entries");
        entries->props.clear();
        if (!saveSecretsStore(store, &serr)) {
            respondBrokerErr(src.appRealm, src.windowId, id, "E_IO", serr);
            return;
        }
        respondBrokerOk(src.appRealm, src.windowId, id, Json::makeBool(true));
        return;
    }

    if (!arg0 || !arg0->isString()) {
        respondBrokerErr(src.appRealm, src.windowId, id, "E_BAD_ARG",
                         "secrets." + method + " expects a string key");
        return;
    }
    std::string entryKey = arg0->string;
    std::string kmsg;
    if (!secretsKeyValid(entryKey, &kmsg)) {
        respondBrokerErr(src.appRealm, src.windowId, id, "E_BAD_ARG", kmsg);
        return;
    }

    std::vector<unsigned char> key;
    bool keyExists = false;
    std::string kerr;
    if (!loadSecretsKeyIfExists(&key, &keyExists, &kerr)) {
        respondBrokerErr(src.appRealm, src.windowId, id, "E_SECRET_DECRYPT", kerr);
        return;
    }
    Json store;
    bool storeExists = false;
    std::string serr;
    if (!loadSecretsStoreIfExists(&store, &storeExists, &serr)) {
        respondBrokerErr(src.appRealm, src.windowId, id, "E_SECRET_DECRYPT", serr);
        return;
    }
    Json* entries = store.find("entries");

    if (storeExists && entries) {
        if (!verifySecretsStoreEntries(store, keyExists, key, &serr)) {
            respondBrokerErr(src.appRealm, src.windowId, id, "E_SECRET_DECRYPT", serr);
            return;
        }
    }

    if (method == "has") {
        bool present = storeExists && entries && entries->find(entryKey) != NULL;
        respondBrokerOk(src.appRealm, src.windowId, id, Json::makeBool(present));
        return;
    }

    if (method == "get") {
        if (!storeExists || !entries) {
            respondBrokerOk(src.appRealm, src.windowId, id, Json::makeNull());
            return;
        }
        const Json* entry = entries->find(entryKey);
        if (!entry) {
            respondBrokerOk(src.appRealm, src.windowId, id, Json::makeNull());
            return;
        }
        if (!entry->isObject()) {
            respondBrokerErr(src.appRealm, src.windowId, id, "E_SECRET_DECRYPT",
                             "secret entry is malformed");
            return;
        }
        const Json* nonceB64 = entry->find("nonce");
        const Json* ctB64 = entry->find("ciphertext");
        std::vector<unsigned char> nonce, cipherWithTag, plain;
        if (!nonceB64 || !nonceB64->isString() || !ctB64 || !ctB64->isString() ||
            !bytesFromBase64(nonceB64->string, &nonce) ||
            !bytesFromBase64(ctB64->string, &cipherWithTag) || nonce.size() != 12) {
            respondBrokerErr(src.appRealm, src.windowId, id, "E_SECRET_DECRYPT",
                             "secret entry encoding is malformed");
            return;
        }
        if (!keyExists || key.size() != 32) {
            respondBrokerErr(src.appRealm, src.windowId, id, "E_SECRET_DECRYPT",
                             "secrets key is missing for existing entries");
            return;
        }
        std::string aad = secretsAad(entryKey);
        std::vector<unsigned char> aadBytes(aad.begin(), aad.end());
        if (!aesGcmCrypt(false, key, nonce, aadBytes, cipherWithTag, &plain)) {
            respondBrokerErr(src.appRealm, src.windowId, id, "E_SECRET_DECRYPT",
                             "secret entry failed authentication");
            return;
        }
        std::string value(plain.begin(), plain.end());
        respondBrokerOk(src.appRealm, src.windowId, id, Json::makeString(value));
        return;
    }

    if (method == "set") {
        if (!arg1 || !arg1->isString()) {
            respondBrokerErr(src.appRealm, src.windowId, id, "E_BAD_ARG",
                             "secrets.set expects a string value");
            return;
        }
        if (!keyExists) {
            if (!createSecretsKey(&key, &kerr)) {
                respondBrokerErr(src.appRealm, src.windowId, id, "E_IO", kerr);
                return;
            }
            keyExists = true;
        }
        std::vector<unsigned char> nonce;
        if (!randomBytes(12, &nonce)) {
            respondBrokerErr(src.appRealm, src.windowId, id, "E_IO",
                             "cannot generate nonce");
            return;
        }
        std::string value = arg1->string;
        std::vector<unsigned char> plain(value.begin(), value.end());
        std::string aad = secretsAad(entryKey);
        std::vector<unsigned char> aadBytes(aad.begin(), aad.end());
        std::vector<unsigned char> cipherWithTag;
        if (!aesGcmCrypt(true, key, nonce, aadBytes, plain, &cipherWithTag)) {
            respondBrokerErr(src.appRealm, src.windowId, id, "E_SECRET_DECRYPT",
                             "secret encryption failed");
            return;
        }
        Json entry = Json::makeObject();
        entry.set("nonce", Json::makeString(bytesToBase64(nonce)));
        entry.set("ciphertext", Json::makeString(bytesToBase64(cipherWithTag)));
        entries->set(entryKey, entry);
        if (!saveSecretsStore(store, &serr)) {
            respondBrokerErr(src.appRealm, src.windowId, id, "E_IO", serr);
            return;
        }
        respondBrokerOk(src.appRealm, src.windowId, id, Json::makeBool(true));
        return;
    }

    if (method == "delete") {
        if (!storeExists || !entries) {
            respondBrokerOk(src.appRealm, src.windowId, id, Json::makeBool(false));
            return;
        }
        bool found = false;
        for (size_t i = 0; i < entries->props.size(); ++i) {
            if (entries->props[i].first == entryKey) {
                entries->props.erase(entries->props.begin() + (long)i);
                found = true;
                break;
            }
        }
        if (!found) {
            respondBrokerOk(src.appRealm, src.windowId, id, Json::makeBool(false));
            return;
        }
        if (!saveSecretsStore(store, &serr)) {
            respondBrokerErr(src.appRealm, src.windowId, id, "E_IO", serr);
            return;
        }
        respondBrokerOk(src.appRealm, src.windowId, id, Json::makeBool(true));
        return;
    }

    respondBrokerErr(src.appRealm, src.windowId, id, "E_CAPABILITY",
                     "service method not available: secrets." + method);
}

static void handleDialogRequest(const BrokerInboxItem& src, int id,
                                const std::string& method, const apphost::Json* arg0)
{
    using apphost::Json;
    if (method != "openFile" && method != "openFolder" && method != "saveFile") {
        respondBrokerErr(src.appRealm, src.windowId, id, "E_CAPABILITY",
                         "service method not available: dialog." + method);
        return;
    }
    if (arg0 && !arg0->isNull() && !arg0->isObject()) {
        respondBrokerErr(src.appRealm, src.windowId, id, "E_BAD_ARG",
                         "dialog options must be an object");
        return;
    }
    if (g.dialogActive) {
        respondBrokerErr(src.appRealm, src.windowId, id, "E_BUSY",
                         "another system dialog is already open");
        return;
    }

    HWND owner = NULL;
    if (src.appRealm) {
        for (size_t i = 0; i < g.windows.size(); ++i) {
            AppWindow* w = g.windows[i];
            if (w && w->hwnd && (w->shown || !owner)) {
                owner = w->hwnd;
                if (w->shown) break;
            }
        }
    } else {
        AppWindow* w = findWindow(src.windowId);
        if (w) owner = w->hwnd;
    }

    std::string path, err;
    bool canceled = false;
    g.dialogActive = true;
    bool ok = showHostDialog(owner, method, arg0, &path, &canceled, &err);
    g.dialogActive = false;
    if (!ok) {
        respondBrokerErr(src.appRealm, src.windowId, id, "E_IO",
                         err.empty() ? "system dialog failed" : err);
        return;
    }
    if (canceled) {
        Json r = Json::makeObject();
        r.set("canceled", Json::makeBool(true));
        respondBrokerOk(src.appRealm, src.windowId, id, r);
        return;
    }

    std::string canon;
    if (!fsCanonicalLoose(path, &canon)) {
        respondBrokerErr(src.appRealm, src.windowId, id, "E_IO",
                         "cannot resolve selected path");
        return;
    }
    bool isDir = (method == "openFolder");
    if (isDir) {
        DWORD attr = GetFileAttributesW(utf8ToWide(path).c_str());
        if (attr == INVALID_FILE_ATTRIBUTES || !(attr & FILE_ATTRIBUTE_DIRECTORY)) {
            respondBrokerErr(src.appRealm, src.windowId, id, "E_IO",
                             "selected folder is not accessible");
            return;
        }
    }
    std::string parent, leaf;
    std::string name = fsSplitParentLeaf(path, &parent, &leaf) ? leaf : path;
    FsHandle* h = fsAddHandle(src.appRealm, src.windowId, isDir ? "directory" : "file",
                              path, canon, name);
    Json r = Json::makeObject();
    r.set("canceled", Json::makeBool(false));
    r.set("handle", fsHandleDescriptor(*h));
    respondBrokerOk(src.appRealm, src.windowId, id, r);
}

static const char* fsResolveErrCode(FsResolveStatus rs)
{
    return (rs == FS_RESOLVE_CAPABILITY) ? "E_CAPABILITY"
         : (rs == FS_RESOLVE_BAD_ARG) ? "E_BAD_ARG"
         : (rs == FS_RESOLVE_NOT_FOUND) ? "E_NOT_FOUND" : "E_IO";
}

static bool fsCheckTreeSafe(const std::string& display, const std::string& rootCanon,
                            int depth, std::string* code, std::string* msg)
{
    if (depth > 64) {
        *code = "E_IO";
        *msg = "directory tree is too deep";
        return false;
    }
    std::string canon;
    if (!fsCanonicalExisting(display, &canon) ||
        !fsPathWithinRoot(canon, rootCanon, true)) {
        *code = "E_CAPABILITY";
        *msg = "path escapes authorized root";
        return false;
    }
    DWORD attr = GetFileAttributesW(utf8ToWide(display).c_str());
    if (attr == INVALID_FILE_ATTRIBUTES) {
        *code = "E_IO";
        *msg = "path not found";
        return false;
    }
    if (attr & FILE_ATTRIBUTE_REPARSE_POINT) {
        *code = "E_CAPABILITY";
        *msg = "reparse points are not allowed for this operation";
        return false;
    }
    if (!(attr & FILE_ATTRIBUTE_DIRECTORY))
        return true;
    std::string pattern = joinPath(display, "*");
    WIN32_FIND_DATAW fd;
    HANDLE find = FindFirstFileW(utf8ToWide(pattern).c_str(), &fd);
    if (find == INVALID_HANDLE_VALUE) {
        if (GetLastError() == ERROR_FILE_NOT_FOUND)
            return true;
        *code = "E_IO";
        *msg = "cannot enumerate directory";
        return false;
    }
    bool ok = true;
    do {
        std::wstring wn(fd.cFileName);
        if (wn == L"." || wn == L"..")
            continue;
        std::string child = joinPath(display, wideToUtf8(wn));
        if (!fsCheckTreeSafe(child, rootCanon, depth + 1, code, msg)) {
            ok = false;
            break;
        }
    } while (FindNextFileW(find, &fd));
    FindClose(find);
    return ok;
}

static bool fsCountTreeNoReparse(const std::string& display, int depth, FsJobShared* job,
                                 long long* items, long long* bytes,
                                 std::string* code, std::string* msg)
{
    if (job && job->canceled()) {
        *code = "E_CANCELLED";
        *msg = "operation cancelled";
        return false;
    }
    if (depth > 64) {
        *code = "E_IO";
        *msg = "directory tree is too deep";
        return false;
    }
    DWORD attr = GetFileAttributesW(utf8ToWide(display).c_str());
    if (attr == INVALID_FILE_ATTRIBUTES) {
        *code = "E_NOT_FOUND";
        *msg = "path not found";
        return false;
    }
    if (attr & FILE_ATTRIBUTE_REPARSE_POINT) {
        *code = "E_CAPABILITY";
        *msg = "reparse points are not allowed for this operation";
        return false;
    }
    if (!(attr & FILE_ATTRIBUTE_DIRECTORY)) {
        WIN32_FILE_ATTRIBUTE_DATA fad;
        if (!GetFileAttributesExW(utf8ToWide(display).c_str(), GetFileExInfoStandard, &fad)) {
            *code = fsWinErrorCode(GetLastError());
            *msg = "cannot read file attributes";
            return false;
        }
        *items += 1;
        *bytes += ((long long)fad.nFileSizeHigh << 32) | (long long)fad.nFileSizeLow;
        return true;
    }
    *items += 1;
    std::string pattern = joinPath(display, "*");
    WIN32_FIND_DATAW fd;
    HANDLE find = FindFirstFileW(utf8ToWide(pattern).c_str(), &fd);
    if (find == INVALID_HANDLE_VALUE) {
        if (GetLastError() == ERROR_FILE_NOT_FOUND)
            return true;
        *code = "E_IO";
        *msg = "cannot enumerate directory";
        return false;
    }
    bool ok = true;
    do {
        std::wstring wn(fd.cFileName);
        if (wn == L"." || wn == L"..")
            continue;
        std::string child = joinPath(display, wideToUtf8(wn));
        if (!fsCountTreeNoReparse(child, depth + 1, job, items, bytes, code, msg)) {
            ok = false;
            break;
        }
    } while (FindNextFileW(find, &fd));
    FindClose(find);
    return ok;
}

static bool fsCopyFileChunked(const std::string& src, const std::string& dst,
                              FsJobShared* job, std::string* code, std::string* msg)
{
    HANDLE in = CreateFileW(utf8ToWide(src).c_str(), GENERIC_READ,
                            FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE,
                            NULL, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, NULL);
    if (in == INVALID_HANDLE_VALUE) {
        *code = fsWinErrorCode(GetLastError());
        *msg = "cannot open source file";
        return false;
    }
    HANDLE out = CreateFileW(utf8ToWide(dst).c_str(), GENERIC_WRITE, 0, NULL,
                             CREATE_NEW, FILE_ATTRIBUTE_NORMAL, NULL);
    if (out == INVALID_HANDLE_VALUE) {
        DWORD e = GetLastError();
        CloseHandle(in);
        *code = fsWinErrorCode(e);
        *msg = "cannot create destination file";
        return false;
    }
    FILETIME ftCreate, ftAccess, ftWrite;
    bool haveTimes = GetFileTime(in, &ftCreate, &ftAccess, &ftWrite) != 0;
    std::vector<char> buf(1024 * 1024);
    bool ok = true;
    bool canceled = false;
    for (;;) {
        if (job && job->canceled()) {
            canceled = true;
            ok = false;
            break;
        }
        DWORD got = 0;
        if (!ReadFile(in, buf.data(), (DWORD)buf.size(), &got, NULL)) {
            *code = fsWinErrorCode(GetLastError());
            *msg = "cannot read source file";
            ok = false;
            break;
        }
        if (got == 0)
            break;
        DWORD off = 0;
        while (off < got) {
            if (job && job->canceled()) {
                canceled = true;
                ok = false;
                break;
            }
            DWORD wrote = 0;
            if (!WriteFile(out, buf.data() + off, got - off, &wrote, NULL) || wrote == 0) {
                *code = fsWinErrorCode(GetLastError());
                *msg = "cannot write destination file";
                ok = false;
                break;
            }
            off += wrote;
            if (job) {
                job->bytesDone += (long long)wrote;
                job->report("copy", src);
            }
        }
        if (!ok)
            break;
    }
    if (ok && haveTimes)
        SetFileTime(out, &ftCreate, &ftAccess, &ftWrite);
    CloseHandle(in);
    CloseHandle(out);
    if (canceled) {
        *code = "E_CANCELLED";
        *msg = "operation cancelled";
    }
    if (!ok) {
        DeleteFileW(utf8ToWide(dst).c_str());
        return false;
    }
    DWORD attr = GetFileAttributesW(utf8ToWide(src).c_str());
    if (attr != INVALID_FILE_ATTRIBUTES) {
        DWORD keep = attr & ~(FILE_ATTRIBUTE_DIRECTORY | FILE_ATTRIBUTE_REPARSE_POINT);
        if (keep)
            SetFileAttributesW(utf8ToWide(dst).c_str(), keep);
    }
    return true;
}

static bool fsRemoveTreeNoReparse(const std::string& display, int depth,
                                  std::string* code, std::string* msg,
                                  FsJobShared* job = nullptr)
{
    if (job && job->canceled()) {
        *code = "E_CANCELLED";
        *msg = "operation cancelled";
        return false;
    }
    if (depth > 64) {
        *code = "E_IO";
        *msg = "directory tree is too deep";
        return false;
    }
    DWORD attr = GetFileAttributesW(utf8ToWide(display).c_str());
    if (attr == INVALID_FILE_ATTRIBUTES) {
        *code = "E_IO";
        *msg = "path not found";
        return false;
    }
    if (attr & FILE_ATTRIBUTE_REPARSE_POINT) {
        *code = "E_CAPABILITY";
        *msg = "reparse points are not allowed for this operation";
        return false;
    }
    if (attr & FILE_ATTRIBUTE_DIRECTORY) {
        std::vector<std::string> names;
        std::string pattern = joinPath(display, "*");
        WIN32_FIND_DATAW fd;
        HANDLE find = FindFirstFileW(utf8ToWide(pattern).c_str(), &fd);
        if (find != INVALID_HANDLE_VALUE) {
            do {
                std::wstring wn(fd.cFileName);
                if (wn == L"." || wn == L"..")
                    continue;
                names.push_back(wideToUtf8(wn));
            } while (FindNextFileW(find, &fd));
            FindClose(find);
        }
        for (size_t i = 0; i < names.size(); ++i) {
            if (!fsRemoveTreeNoReparse(joinPath(display, names[i]), depth + 1, code, msg, job))
                return false;
        }
        if (job && job->canceled()) {
            *code = "E_CANCELLED";
            *msg = "operation cancelled";
            return false;
        }
        if (!RemoveDirectoryW(utf8ToWide(display).c_str())) {
            *code = "E_IO";
            *msg = "cannot remove directory";
            return false;
        }
        if (job) {
            job->done += 1;
            job->report("remove", display);
        }
        return true;
    }
    SetFileAttributesW(utf8ToWide(display).c_str(), FILE_ATTRIBUTE_NORMAL);
    if (!DeleteFileW(utf8ToWide(display).c_str())) {
        *code = "E_IO";
        *msg = "cannot remove file";
        return false;
    }
    if (job) {
        job->done += 1;
        job->report("remove", display);
    }
    return true;
}

static bool fsCopyTreeNoReparse(const std::string& src, const std::string& dst,
                                int depth, std::string* code, std::string* msg,
                                FsJobShared* job = nullptr)
{
    if (job && job->canceled()) {
        *code = "E_CANCELLED";
        *msg = "operation cancelled";
        return false;
    }
    if (depth > 64) {
        *code = "E_IO";
        *msg = "directory tree is too deep";
        return false;
    }
    DWORD attr = GetFileAttributesW(utf8ToWide(src).c_str());
    if (attr == INVALID_FILE_ATTRIBUTES) {
        *code = "E_IO";
        *msg = "source path not found";
        return false;
    }
    if (attr & FILE_ATTRIBUTE_REPARSE_POINT) {
        *code = "E_CAPABILITY";
        *msg = "reparse points are not allowed for this operation";
        return false;
    }
    if (attr & FILE_ATTRIBUTE_DIRECTORY) {
        if (!CreateDirectoryW(utf8ToWide(dst).c_str(), NULL)) {
            *code = "E_IO";
            *msg = "cannot create destination directory";
            return false;
        }
        if (job) {
            job->done += 1;
            job->report("copy", src);
        }
        std::vector<std::string> names;
        std::string pattern = joinPath(src, "*");
        WIN32_FIND_DATAW fd;
        HANDLE find = FindFirstFileW(utf8ToWide(pattern).c_str(), &fd);
        if (find != INVALID_HANDLE_VALUE) {
            do {
                std::wstring wn(fd.cFileName);
                if (wn == L"." || wn == L"..")
                    continue;
                names.push_back(wideToUtf8(wn));
            } while (FindNextFileW(find, &fd));
            FindClose(find);
        }
        for (size_t i = 0; i < names.size(); ++i) {
            if (!fsCopyTreeNoReparse(joinPath(src, names[i]), joinPath(dst, names[i]),
                                     depth + 1, code, msg, job))
                return false;
        }
        return true;
    }
    if (job) {
        if (!fsCopyFileChunked(src, dst, job, code, msg))
            return false;
        job->done += 1;
        job->report("copy", src);
        return true;
    }
    if (!CopyFileW(utf8ToWide(src).c_str(), utf8ToWide(dst).c_str(), TRUE)) {
        *code = "E_IO";
        *msg = "cannot copy file";
        return false;
    }
    return true;
}

static bool fsRelIsDescendant(const std::string& rel, const std::string& ancestor)
{
    if (rel.size() <= ancestor.size())
        return false;
    return rel.compare(0, ancestor.size(), ancestor) == 0 &&
           rel[ancestor.size()] == '/';
}

static bool fsTrashPath(const std::string& displayPath)
{
    std::wstring w = utf8ToWide(displayPath);
    std::vector<wchar_t> from(w.begin(), w.end());
    from.push_back(L'\0');
    from.push_back(L'\0');
    SHFILEOPSTRUCTW op;
    memset(&op, 0, sizeof(op));
    op.wFunc = FO_DELETE;
    op.pFrom = from.data();
    op.fFlags = FOF_ALLOWUNDO | FOF_NOCONFIRMATION | FOF_SILENT | FOF_NOERRORUI;
    int r = SHFileOperationW(&op);
    return r == 0 && !op.fAnyOperationsAborted;
}

static std::string fsDriveKindName(UINT type)
{
    switch (type) {
    case DRIVE_FIXED: return "fixed";
    case DRIVE_REMOVABLE: return "removable";
    case DRIVE_REMOTE: return "network";
    case DRIVE_CDROM: return "cdrom";
    case DRIVE_RAMDISK: return "ramdisk";
    default: return "unknown";
    }
}

static bool fsKnownFolderItem(REFKNOWNFOLDERID id, const char* key,
                              apphost::Json* out)
{
    using apphost::Json;
    PWSTR pw = NULL;
    if (FAILED(SHGetKnownFolderPath(id, KF_FLAG_DEFAULT, NULL, &pw)) || !pw)
        return false;
    std::string path = wideToUtf8(std::wstring(pw));
    CoTaskMemFree(pw);
    DWORD attr = GetFileAttributesW(utf8ToWide(path).c_str());
    if (attr == INVALID_FILE_ATTRIBUTES || !(attr & FILE_ATTRIBUTE_DIRECTORY))
        return false;

    std::string name = path;
    PIDLIST_ABSOLUTE pidl = NULL;
    if (SUCCEEDED(SHGetKnownFolderIDList(id, 0, NULL, &pidl)) && pidl) {
        PWSTR dn = NULL;
        if (SUCCEEDED(SHGetNameFromIDList(pidl, SIGDN_NORMALDISPLAY, &dn)) && dn) {
            name = wideToUtf8(std::wstring(dn));
            CoTaskMemFree(dn);
        }
        CoTaskMemFree(pidl);
    }
    Json item = Json::makeObject();
    item.set("id", Json::makeString(key));
    item.set("name", Json::makeString(name));
    item.set("path", Json::makeString(path));
    *out = item;
    return true;
}

static void launchFsTreeJob(const BrokerInboxItem& src, int id, const std::string& op,
                            const std::string& srcDisplay, const std::string& dstDisplay)
{
    using apphost::Json;
    auto job = std::make_shared<FsJobShared>();
    job->appRealm = src.appRealm;
    job->windowId = src.windowId;
    job->id = id;
    job->op = op;
    job->rootDisplay = srcDisplay;
    TreeJobState tjs;
    tjs.id = id;
    tjs.job = job;
    g.treeJobs.push_back(tjs);

    std::thread([job, srcDisplay, dstDisplay, op]() {
        std::string code, msg, resultJson;
        bool ok = false;
        bool isRemove = (op == "remove");

        job->report("scan", srcDisplay, true);
        long long items = 0, bytes = 0;
        if (!fsCountTreeNoReparse(srcDisplay, 0, job.get(), &items, &bytes, &code, &msg)) {
            if (job->canceled())
                return;
            FsJobMsg m;
            m.appRealm = job->appRealm; m.windowId = job->windowId; m.id = job->id;
            m.kind = "error"; m.code = code; m.message = msg;
            pushFsJobMsg(m);
            return;
        }
        if (job->canceled())
            return;
        job->total = items;
        job->bytesTotal = bytes;
        job->done = 0;
        job->bytesDone = 0;
        job->report("scan", std::string(), true);

        if (isRemove) {
            ok = fsRemoveTreeNoReparse(srcDisplay, 0, &code, &msg, job.get());
        } else {
            ok = fsCopyTreeNoReparse(srcDisplay, dstDisplay, 0, &code, &msg, job.get());
            if (!ok) {
                if (!job->canceled()) {
                    std::string c2, m2;
                    fsRemoveTreeNoReparse(dstDisplay, 0, &c2, &m2);
                } else {
                    std::string c2, m2;
                    fsRemoveTreeNoReparse(dstDisplay, 0, &c2, &m2);
                    return;
                }
            }
            if (ok && job->canceled()) {
                std::string c2, m2;
                fsRemoveTreeNoReparse(dstDisplay, 0, &c2, &m2);
                return;
            }
            if (ok && op == "move") {
                job->done = 0;
                job->bytesDone = 0;
                job->report("remove", srcDisplay, true);
                ok = fsRemoveTreeNoReparse(srcDisplay, 0, &code, &msg, job.get());
                if (job->canceled())
                    return;
            }
            if (ok) {
                Json st;
                std::string sm;
                if (fsStatJson(dstDisplay, &st, &sm))
                    resultJson = st.dump();
                else {
                    ok = false;
                    code = "E_IO";
                    msg = sm;
                }
            }
        }
        if (job->canceled())
            return;
        if (ok) {
            job->done = job->total;
            if (!isRemove)
                job->bytesDone = job->bytesTotal;
            job->report(isRemove ? "remove" : "copy", std::string(), true);
        }
        FsJobMsg m;
        m.appRealm = job->appRealm; m.windowId = job->windowId; m.id = job->id;
        m.op = op;
        if (ok) {
            m.kind = "done";
            m.resultJson = isRemove ? std::string("true") : resultJson;
        } else {
            m.kind = "error";
            m.code = code;
            m.message = msg;
        }
        pushFsJobMsg(m);
    }).detach();
}

static void handleFsRequest(const BrokerInboxItem& src, int id, const std::string& method,
                            const apphost::Json* arg0, const apphost::Json* arg1,
                            const apphost::Json* arg2, const apphost::Json* arg3)
{
    using apphost::Json;

    if (method == "volumes") {
        Json arr = Json::makeArray();
        DWORD mask = GetLogicalDrives();
        for (int i = 0; i < 26; ++i) {
            if (!(mask & (1u << i)))
                continue;
            wchar_t root[4] = { (wchar_t)(L'A' + i), L':', L'\\', 0 };
            UINT type = GetDriveTypeW(root);
            if (type == DRIVE_UNKNOWN || type == DRIVE_NO_ROOT_DIR)
                continue;
            wchar_t label[256] = { 0 };
            bool hasLabel = GetVolumeInformationW(root, label, 255, NULL, NULL, NULL, NULL, 0) != FALSE;
            ULARGE_INTEGER total, freeBytes, avail;
            bool ready = GetDiskFreeSpaceExW(root, &avail, &total, &freeBytes) != FALSE;
            Json item = Json::makeObject();
            item.set("id", Json::makeString(std::string(1, (char)(L'A' + i)) + ":"));
            item.set("path", Json::makeString(wideToUtf8(std::wstring(root))));
            std::string name = hasLabel ? wideToUtf8(std::wstring(label)) : "";
            item.set("name", Json::makeString(name));
            item.set("kind", Json::makeString(fsDriveKindName(type)));
            item.set("ready", Json::makeBool(ready));
            item.set("totalBytes", Json::makeNumber(ready ? (double)total.QuadPart : 0.0));
            item.set("freeBytes", Json::makeNumber(ready ? (double)freeBytes.QuadPart : 0.0));
            arr.push(item);
        }
        respondBrokerOk(src.appRealm, src.windowId, id, arr);
        return;
    }

    if (method == "knownRoots") {
        struct Known { const KNOWNFOLDERID* id; const char* key; };
        const Known known[] = {
            { &FOLDERID_Profile, "home" },
            { &FOLDERID_Desktop, "desktop" },
            { &FOLDERID_Documents, "documents" },
            { &FOLDERID_Downloads, "downloads" },
            { &FOLDERID_Pictures, "pictures" },
            { &FOLDERID_Music, "music" },
            { &FOLDERID_Videos, "videos" },
        };
        Json arr = Json::makeArray();
        for (size_t i = 0; i < sizeof(known) / sizeof(known[0]); ++i) {
            Json item;
            if (fsKnownFolderItem(*known[i].id, known[i].key, &item))
                arr.push(item);
        }
        respondBrokerOk(src.appRealm, src.windowId, id, arr);
        return;
    }

    if (method == "openRoot") {
        if (!arg0 || !arg0->isString() || !isLocalAbsolutePath(arg0->string)) {
            respondBrokerErr(src.appRealm, src.windowId, id, "E_BAD_ARG",
                             "fs.openRoot expects a local absolute directory path");
            return;
        }
        std::string display = arg0->string;
        std::wstring wdisplay = utf8ToWide(display);
        DWORD attr = GetFileAttributesW(wdisplay.c_str());
        if (attr == INVALID_FILE_ATTRIBUTES) {
            DWORD e = GetLastError();
            respondBrokerErr(src.appRealm, src.windowId, id, fsWinErrorCode(e),
                             "cannot open root directory");
            return;
        }
        if (!(attr & FILE_ATTRIBUTE_DIRECTORY)) {
            respondBrokerErr(src.appRealm, src.windowId, id, "E_BAD_ARG",
                             "fs.openRoot target is not a directory");
            return;
        }
        std::string canon;
        if (!fsCanonicalExisting(display, &canon)) {
            DWORD e = GetLastError();
            respondBrokerErr(src.appRealm, src.windowId, id, fsWinErrorCode(e),
                             "cannot resolve root directory");
            return;
        }
        std::string parent, leaf;
        std::string name = fsSplitParentLeaf(display, &parent, &leaf) ? leaf : display;
        FsHandle* h = fsAddHandle(src.appRealm, src.windowId, "directory", display, canon, name);
        respondBrokerOk(src.appRealm, src.windowId, id, fsHandleDescriptor(*h));
        return;
    }

    if (method == "root") {
        if (!arg0 || !arg0->isString()) {
            respondBrokerErr(src.appRealm, src.windowId, id, "E_BAD_ARG",
                             "fs.root expects a directory name");
            return;
        }
        static const char* allowedNames[] = { "data", "cache", "logs", "temp", "resources", "app" };
        bool valid = false;
        for (size_t i = 0; i < sizeof(allowedNames) / sizeof(allowedNames[0]); ++i) {
            if (arg0->string == allowedNames[i]) valid = true;
        }
        if (!valid) {
            respondBrokerErr(src.appRealm, src.windowId, id, "E_CAPABILITY",
                             "fs.root only exposes declared host.paths directories");
            return;
        }
        bool isAppRoot = (arg0->string == "app");
        std::string display;
        if (isAppRoot) {
            display = g.appDir;
        } else {
            if (!g.pathsReady) {
                respondBrokerErr(src.appRealm, src.windowId, id, "E_IO",
                                 "host.paths is not ready");
                return;
            }
            display = appPathFor(arg0->string);
        }
        std::string canon;
        if (!fsCanonicalExisting(display, &canon)) {
            respondBrokerErr(src.appRealm, src.windowId, id, "E_IO",
                             "cannot resolve root directory");
            return;
        }
        FsHandle* h = fsAddHandle(src.appRealm, src.windowId, "directory", display, canon,
                                  arg0->string);
        h->readOnly = isAppRoot;
        respondBrokerOk(src.appRealm, src.windowId, id, fsHandleDescriptor(*h));
        return;
    }

    if (!arg0 || !arg0->isNumber()) {
        respondBrokerErr(src.appRealm, src.windowId, id, "E_BAD_ARG",
                         "fs." + method + " expects a handle id");
        return;
    }
    int handleId = (int)arg0->number;
    FsHandle* h = findFsHandle(handleId);
    if (!h) {
        respondBrokerErr(src.appRealm, src.windowId, id, "E_HANDLE_CLOSED",
                         "handle is closed or unknown");
        return;
    }
    if (h->closed) {
        respondBrokerErr(src.appRealm, src.windowId, id, "E_HANDLE_CLOSED",
                         "handle is closed or window was destroyed");
        return;
    }
    if (h->appRealm != src.appRealm ||
        (!src.appRealm && h->windowId != src.windowId)) {
        respondBrokerErr(src.appRealm, src.windowId, id, "E_CAPABILITY",
                         "handle is not owned by this realm/window");
        return;
    }

    if (h->readOnly && (method == "write" || method == "append" ||
                        method == "mkdir" || method == "remove" ||
                        method == "trash" ||
                        method == "rename" || method == "move" ||
                        method == "copy" ||
                        method == "moveTo" || method == "copyTo")) {
        respondBrokerErr(src.appRealm, src.windowId, id, "E_CAPABILITY",
                         "application package root is read-only");
        return;
    }

    if (method == "close") {
        h->closed = true;
        h->watching = false;
        h->watchPrimed = false;
        h->watchSnapshot.clear();
        respondBrokerOk(src.appRealm, src.windowId, id, Json::makeBool(true));
        return;
    }
    if (method == "watch") {
        if (h->kind != "directory") {
            respondBrokerErr(src.appRealm, src.windowId, id, "E_BAD_ARG",
                             "fs.watch is only valid on directory handles");
            return;
        }
        h->watching = true;
        h->watchPrimed = true;
        h->lastWatchTick = GetTickCount();
        h->watchSnapshot = fsDirSnapshot(h->rootCanon);
        respondBrokerOk(src.appRealm, src.windowId, id, Json::makeBool(true));
        return;
    }
    if (method == "unwatch") {
        h->watching = false;
        h->watchPrimed = false;
        h->watchSnapshot.clear();
        respondBrokerOk(src.appRealm, src.windowId, id, Json::makeBool(true));
        return;
    }

    if (method == "trash") {
        if (h->kind != "directory") {
            respondBrokerErr(src.appRealm, src.windowId, id, "E_BAD_ARG",
                             "fs.trash requires a directory handle");
            return;
        }
        std::string display, canon, rel, msg;
        FsResolveStatus rs = fsResolveTarget(*h, arg1, false, &display, &canon, &rel, &msg);
        if (rs != FS_RESOLVE_OK) {
            respondBrokerErr(src.appRealm, src.windowId, id, fsResolveErrCode(rs), msg);
            return;
        }
        if (rel.empty()) {
            respondBrokerErr(src.appRealm, src.windowId, id, "E_CAPABILITY",
                             "cannot trash authorized root");
            return;
        }
        DWORD attr = GetFileAttributesW(utf8ToWide(display).c_str());
        if (attr == INVALID_FILE_ATTRIBUTES) {
            respondBrokerErr(src.appRealm, src.windowId, id, "E_NOT_FOUND", "path not found");
            return;
        }
        if (attr & FILE_ATTRIBUTE_REPARSE_POINT) {
            respondBrokerErr(src.appRealm, src.windowId, id, "E_CAPABILITY",
                             "reparse points are not allowed for trash");
            return;
        }
        if (!fsTrashPath(display)) {
            respondBrokerErr(src.appRealm, src.windowId, id, fsWinErrorCode(GetLastError()),
                             "cannot move target to recycle bin");
            return;
        }
        respondBrokerOk(src.appRealm, src.windowId, id, Json::makeBool(true));
        return;
    }

    if (method == "copyTo" || method == "moveTo") {
        if (h->kind != "directory") {
            respondBrokerErr(src.appRealm, src.windowId, id, "E_BAD_ARG",
                             "fs." + method + " requires a directory handle");
            return;
        }
        if (!arg1 || !arg1->isNumber()) {
            respondBrokerErr(src.appRealm, src.windowId, id, "E_BAD_ARG",
                             "fs." + method + " expects a destination handle id");
            return;
        }
        FsHandle* dh = findFsHandle((int)arg1->number);
        if (!dh || dh->closed) {
            respondBrokerErr(src.appRealm, src.windowId, id, "E_HANDLE_CLOSED",
                             "destination handle is closed or unknown");
            return;
        }
        if (dh->appRealm != src.appRealm ||
            (!src.appRealm && dh->windowId != src.windowId)) {
            respondBrokerErr(src.appRealm, src.windowId, id, "E_CAPABILITY",
                             "destination handle is not owned by this realm/window");
            return;
        }
        if (dh->kind != "directory") {
            respondBrokerErr(src.appRealm, src.windowId, id, "E_BAD_ARG",
                             "fs." + method + " destination must be a directory handle");
            return;
        }
        if (dh->readOnly) {
            respondBrokerErr(src.appRealm, src.windowId, id, "E_CAPABILITY",
                             "application package root is read-only");
            return;
        }
        std::string srcDisplay, srcCanon, srcRel, msg;
        FsResolveStatus rs = fsResolveTarget(*h, arg2, false, &srcDisplay, &srcCanon,
                                             &srcRel, &msg);
        if (rs != FS_RESOLVE_OK) {
            respondBrokerErr(src.appRealm, src.windowId, id, fsResolveErrCode(rs), msg);
            return;
        }
        if (srcRel.empty()) {
            respondBrokerErr(src.appRealm, src.windowId, id, "E_CAPABILITY",
                             "cannot target authorized root");
            return;
        }
        DWORD srcAttr = GetFileAttributesW(utf8ToWide(srcDisplay).c_str());
        if (srcAttr == INVALID_FILE_ATTRIBUTES) {
            respondBrokerErr(src.appRealm, src.windowId, id, "E_NOT_FOUND", "source not found");
            return;
        }
        if (srcAttr & FILE_ATTRIBUTE_REPARSE_POINT) {
            respondBrokerErr(src.appRealm, src.windowId, id, "E_CAPABILITY",
                             "reparse points are not allowed for this operation");
            return;
        }
        std::string dstDisplay, dstCanon, dstRel;
        rs = fsResolveTarget(*dh, arg3, true, &dstDisplay, &dstCanon, &dstRel, &msg);
        if (rs != FS_RESOLVE_OK) {
            respondBrokerErr(src.appRealm, src.windowId, id, fsResolveErrCode(rs), msg);
            return;
        }
        if (dstRel.empty()) {
            respondBrokerErr(src.appRealm, src.windowId, id, "E_CAPABILITY",
                             "cannot target authorized root");
            return;
        }
        if (GetFileAttributesW(utf8ToWide(dstDisplay).c_str()) != INVALID_FILE_ATTRIBUTES) {
            respondBrokerErr(src.appRealm, src.windowId, id, "E_CONFLICT",
                             "target already exists");
            return;
        }
        if (fsLowerAscii(srcCanon) == fsLowerAscii(dstCanon)) {
            respondBrokerErr(src.appRealm, src.windowId, id, "E_IO",
                             "source and destination are the same");
            return;
        }
        if ((srcAttr & FILE_ATTRIBUTE_DIRECTORY) &&
            fsPathWithinRoot(dstCanon, srcCanon, true)) {
            respondBrokerErr(src.appRealm, src.windowId, id, "E_CAPABILITY",
                             "cannot copy or move a directory into itself");
            return;
        }
        if (method == "copyTo") {
            launchFsTreeJob(src, id, "copy", srcDisplay, dstDisplay);
            return;
        }
        if (!MoveFileExW(utf8ToWide(srcDisplay).c_str(),
                         utf8ToWide(dstDisplay).c_str(), 0)) {
            DWORD e = GetLastError();
            if (e == ERROR_NOT_SAME_DEVICE) {
                launchFsTreeJob(src, id, "move", srcDisplay, dstDisplay);
                return;
            }
            respondBrokerErr(src.appRealm, src.windowId, id, fsWinErrorCode(e),
                             e == ERROR_ACCESS_DENIED
                                 ? "access denied moving target"
                                 : "cannot move target");
            return;
        }
        Json st;
        if (!fsStatJson(dstDisplay, &st, &msg)) {
            respondBrokerErr(src.appRealm, src.windowId, id, "E_IO", msg);
            return;
        }
        respondBrokerOk(src.appRealm, src.windowId, id, st);
        return;
    }

    if (method == "mkdir" || method == "remove" || method == "rename" ||
        method == "move" || method == "copy") {
        if (h->kind != "directory") {
            respondBrokerErr(src.appRealm, src.windowId, id, "E_BAD_ARG",
                             "fs." + method + " requires a directory handle");
            return;
        }
        if (method == "mkdir" || method == "remove") {
            std::string display, canon, rel, msg;
            FsResolveStatus rs = fsResolveTarget(*h, arg1, method == "mkdir",
                                                 &display, &canon, &rel, &msg);
            if (rs != FS_RESOLVE_OK) {
                respondBrokerErr(src.appRealm, src.windowId, id, fsResolveErrCode(rs), msg);
                return;
            }
            if (rel.empty()) {
                respondBrokerErr(src.appRealm, src.windowId, id, "E_CAPABILITY",
                                 method == "mkdir" ? "cannot create authorized root"
                                                   : "cannot remove authorized root");
                return;
            }
            DWORD attr = GetFileAttributesW(utf8ToWide(display).c_str());
            if (method == "mkdir") {
                if (attr != INVALID_FILE_ATTRIBUTES) {
                    respondBrokerErr(src.appRealm, src.windowId, id, "E_CONFLICT",
                                     "target already exists");
                    return;
                }
                if (!CreateDirectoryW(utf8ToWide(display).c_str(), NULL)) {
                    respondBrokerErr(src.appRealm, src.windowId, id, fsWinErrorCode(GetLastError()),
                                     "cannot create directory");
                    return;
                }
                std::string createdCanon;
                if (!fsCanonicalExisting(display, &createdCanon) ||
                    !fsPathWithinRoot(createdCanon, h->rootCanon, true)) {
                    RemoveDirectoryW(utf8ToWide(display).c_str());
                    respondBrokerErr(src.appRealm, src.windowId, id, "E_CAPABILITY",
                                     "created directory escapes authorized root");
                    return;
                }
                Json st;
                if (!fsStatJson(display, &st, &msg)) {
                    respondBrokerErr(src.appRealm, src.windowId, id, "E_IO", msg);
                    return;
                }
                respondBrokerOk(src.appRealm, src.windowId, id, st);
                return;
            }
            if (attr == INVALID_FILE_ATTRIBUTES) {
                respondBrokerErr(src.appRealm, src.windowId, id, "E_NOT_FOUND", "path not found");
                return;
            }
            if (attr & FILE_ATTRIBUTE_REPARSE_POINT) {
                respondBrokerErr(src.appRealm, src.windowId, id, "E_CAPABILITY",
                                 "reparse points are not allowed for this operation");
                return;
            }
            launchFsTreeJob(src, id, "remove", display, std::string());
            return;
        }

        /* rename / move / copy: source arg1, destination arg2 */
        std::string srcDisplay, srcCanon, srcRel, msg;
        FsResolveStatus rs = fsResolveTarget(*h, arg1, false, &srcDisplay, &srcCanon,
                                             &srcRel, &msg);
        if (rs != FS_RESOLVE_OK) {
            respondBrokerErr(src.appRealm, src.windowId, id, fsResolveErrCode(rs), msg);
            return;
        }
        if (srcRel.empty()) {
            respondBrokerErr(src.appRealm, src.windowId, id, "E_CAPABILITY",
                             "cannot target authorized root");
            return;
        }
        DWORD srcAttr = GetFileAttributesW(utf8ToWide(srcDisplay).c_str());
        if (srcAttr == INVALID_FILE_ATTRIBUTES) {
            respondBrokerErr(src.appRealm, src.windowId, id, "E_NOT_FOUND", "source not found");
            return;
        }
        if (srcAttr & FILE_ATTRIBUTE_REPARSE_POINT) {
            respondBrokerErr(src.appRealm, src.windowId, id, "E_CAPABILITY",
                             "reparse points are not allowed for this operation");
            return;
        }
        std::string dstDisplay, dstCanon, dstRel;
        rs = fsResolveTarget(*h, arg2, true, &dstDisplay, &dstCanon, &dstRel, &msg);
        if (rs != FS_RESOLVE_OK) {
            respondBrokerErr(src.appRealm, src.windowId, id, fsResolveErrCode(rs), msg);
            return;
        }
        if (dstRel.empty()) {
            respondBrokerErr(src.appRealm, src.windowId, id, "E_CAPABILITY",
                             "cannot target authorized root");
            return;
        }
        if (GetFileAttributesW(utf8ToWide(dstDisplay).c_str()) != INVALID_FILE_ATTRIBUTES) {
            respondBrokerErr(src.appRealm, src.windowId, id, "E_CONFLICT",
                             "target already exists");
            return;
        }
        if (srcRel == dstRel) {
            respondBrokerErr(src.appRealm, src.windowId, id, "E_IO",
                             "source and destination are the same");
            return;
        }
        if ((srcAttr & FILE_ATTRIBUTE_DIRECTORY) && fsRelIsDescendant(dstRel, srcRel)) {
            respondBrokerErr(src.appRealm, src.windowId, id, "E_CAPABILITY",
                             "cannot copy or move a directory into itself");
            return;
        }

        if (method == "copy") {
            launchFsTreeJob(src, id, "copy", srcDisplay, dstDisplay);
            return;
        }

        /* rename / move */
        if (!MoveFileExW(utf8ToWide(srcDisplay).c_str(),
                         utf8ToWide(dstDisplay).c_str(), 0)) {
            DWORD e = GetLastError();
            if (e == ERROR_NOT_SAME_DEVICE) {
                launchFsTreeJob(src, id, "move", srcDisplay, dstDisplay);
                return;
            }
            respondBrokerErr(src.appRealm, src.windowId, id, fsWinErrorCode(e),
                             e == ERROR_ACCESS_DENIED
                                 ? "access denied renaming or moving target"
                                 : "cannot rename or move target");
            return;
        }
        Json st;
        if (!fsStatJson(dstDisplay, &st, &msg)) {
            respondBrokerErr(src.appRealm, src.windowId, id, "E_IO", msg);
            return;
        }
        respondBrokerOk(src.appRealm, src.windowId, id, st);
        return;
    }

    if (method == "stat" || method == "list") {
        if (method == "list" && h->kind != "directory") {
            respondBrokerErr(src.appRealm, src.windowId, id, "E_BAD_ARG",
                             "fs.list is only valid on directory handles");
            return;
        }
        std::string display, canon, relNorm, rerr;
        FsResolveStatus rs = fsResolveTarget(*h, arg1, false, &display, &canon,
                                             &relNorm, &rerr);
        if (rs != FS_RESOLVE_OK) {
            respondBrokerErr(src.appRealm, src.windowId, id, fsResolveErrCode(rs), rerr);
            return;
        }
        DWORD attr = GetFileAttributesW(utf8ToWide(display).c_str());
        if (attr == INVALID_FILE_ATTRIBUTES) {
            respondBrokerErr(src.appRealm, src.windowId, id, "E_NOT_FOUND", "path not found");
            return;
        }
        if (method == "list") {
            if (!(attr & FILE_ATTRIBUTE_DIRECTORY)) {
                respondBrokerErr(src.appRealm, src.windowId, id, "E_IO",
                                 "fs.list target is not a directory");
                return;
            }
            Json arr;
            if (!fsListDirJson(display, relNorm, &arr, &rerr)) {
                respondBrokerErr(src.appRealm, src.windowId, id, "E_IO", rerr);
                return;
            }
            respondBrokerOk(src.appRealm, src.windowId, id, arr);
            return;
        }
        Json st;
        if (!fsStatJson(display, &st, &rerr)) {
            respondBrokerErr(src.appRealm, src.windowId, id, "E_IO", rerr);
            return;
        }
        respondBrokerOk(src.appRealm, src.windowId, id, st);
        return;
    }

    if (method == "readText" || method == "readBytes") {
        std::string display, canon, relNorm, msg;
        FsResolveStatus rs = fsResolveTarget(*h, arg1, false, &display, &canon,
                                             &relNorm, &msg);
        if (rs != FS_RESOLVE_OK) {
            respondBrokerErr(src.appRealm, src.windowId, id, fsResolveErrCode(rs), msg);
            return;
        }
        DWORD attr = GetFileAttributesW(utf8ToWide(display).c_str());
        if (attr == INVALID_FILE_ATTRIBUTES) {
            respondBrokerErr(src.appRealm, src.windowId, id, "E_NOT_FOUND",
                             "file not found");
            return;
        }
        if (attr & FILE_ATTRIBUTE_DIRECTORY) {
            respondBrokerErr(src.appRealm, src.windowId, id, "E_IO",
                             "target is a directory");
            return;
        }
        HANDLE f = CreateFileW(utf8ToWide(display).c_str(), GENERIC_READ,
                               FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE,
                               NULL, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, NULL);
        if (f == INVALID_HANDLE_VALUE) {
            DWORD e = GetLastError();
            respondBrokerErr(src.appRealm, src.windowId, id, fsWinErrorCode(e), "cannot open file for reading");
            return;
        }
        if (!fsOpenHandleStaysInRoot(f, *h, &msg)) {
            CloseHandle(f);
            respondBrokerErr(src.appRealm, src.windowId, id, "E_CAPABILITY", msg);
            return;
        }
        LARGE_INTEGER size;
        if (!GetFileSizeEx(f, &size) || size.QuadPart < 0) {
            CloseHandle(f);
            respondBrokerErr(src.appRealm, src.windowId, id, "E_IO", "cannot size file");
            return;
        }
        if (size.QuadPart > 32LL * 1024 * 1024) {
            CloseHandle(f);
            respondBrokerErr(src.appRealm, src.windowId, id, "E_IO",
                             "file exceeds 32MB read limit");
            return;
        }
        LARGE_INTEGER zero;
        zero.QuadPart = 0;
        SetFilePointerEx(f, zero, NULL, FILE_BEGIN);
        PendingFsOp op;
        op.appRealm = src.appRealm;
        op.windowId = src.windowId;
        op.id = id;
        op.op = method;
        op.handleId = handleId;
        op.file = f;
        op.data.reserve((size_t)size.QuadPart);
        g.pendingFsOps.push_back(op);
        return;
    }

    if (method == "write" || method == "append") {
        std::string display, canon, relNorm, msg;
        FsResolveStatus rs = fsResolveTarget(*h, arg1, true, &display, &canon,
                                             &relNorm, &msg);
        if (rs != FS_RESOLVE_OK) {
            respondBrokerErr(src.appRealm, src.windowId, id, fsResolveErrCode(rs), msg);
            return;
        }
        std::string payload;
        if (!fsDecodeWriteData(arg2, &payload, &msg)) {
            respondBrokerErr(src.appRealm, src.windowId, id, "E_BAD_ARG", msg);
            return;
        }
        DWORD attr = GetFileAttributesW(utf8ToWide(display).c_str());
        if (attr != INVALID_FILE_ATTRIBUTES && (attr & FILE_ATTRIBUTE_DIRECTORY)) {
            respondBrokerErr(src.appRealm, src.windowId, id, "E_IO",
                             "target is a directory");
            return;
        }
        HANDLE f = CreateFileW(utf8ToWide(display).c_str(), GENERIC_WRITE,
                               FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE,
                               NULL, OPEN_ALWAYS, FILE_ATTRIBUTE_NORMAL, NULL);
        if (f == INVALID_HANDLE_VALUE) {
            DWORD e = GetLastError();
            respondBrokerErr(src.appRealm, src.windowId, id, fsWinErrorCode(e),
                             e == ERROR_ACCESS_DENIED ? "access denied writing file"
                                                      : "cannot open file for writing");
            return;
        }
        if (!fsOpenHandleStaysInRoot(f, *h, &msg)) {
            CloseHandle(f);
            respondBrokerErr(src.appRealm, src.windowId, id, "E_CAPABILITY", msg);
            return;
        }
        LARGE_INTEGER orig;
        if (!GetFileSizeEx(f, &orig) || orig.QuadPart < 0) {
            CloseHandle(f);
            respondBrokerErr(src.appRealm, src.windowId, id, "E_IO", "cannot size file");
            return;
        }
        LARGE_INTEGER pos;
        pos.QuadPart = (method == "append") ? orig.QuadPart : 0;
        if (!SetFilePointerEx(f, pos, NULL, FILE_BEGIN)) {
            CloseHandle(f);
            respondBrokerErr(src.appRealm, src.windowId, id, "E_IO", "cannot seek file");
            return;
        }
        PendingFsOp op;
        op.appRealm = src.appRealm;
        op.windowId = src.windowId;
        op.id = id;
        op.op = method;
        op.handleId = handleId;
        op.file = f;
        op.data = payload;
        op.originalSize = orig.QuadPart;
        op.truncateOnCancel = true;
        g.pendingFsOps.push_back(op);
        return;
    }

    respondBrokerErr(src.appRealm, src.windowId, id, "E_CAPABILITY",
                     "service method not available: fs." + method);
}

static void handleServicesRequest(const BrokerInboxItem& src, int id,
                                  const std::string& method,
                                  const apphost::Json* arg0, const apphost::Json* arg1,
                                  const apphost::Json* timeoutv)
{
    using apphost::Json;

    if (src.appRealm) {
        respondBrokerErr(src.appRealm, src.windowId, id, "E_CAPABILITY",
                         "services are invoked from View realm");
        return;
    }
    if (!arg0 || !arg0->isString() || !serviceNameValid(arg0->string)) {
        respondBrokerErr(src.appRealm, src.windowId, id, "E_BAD_ARG",
                         "service name is missing or invalid");
        return;
    }
    if (!serviceMethodValid(method)) {
        respondBrokerErr(src.appRealm, src.windowId, id, "E_BAD_ARG",
                         "service method name is invalid");
        return;
    }
    std::string service = arg0->string;
    AppWindow* w = findWindow(src.windowId);
    if (!w || !sourceCapabilityAllowsService(w, service, method)) {
        respondBrokerErr(src.appRealm, src.windowId, id, "E_CAPABILITY",
                         "capability not declared: services." + service + "." + method);
        return;
    }

    int timeoutMs = 0;
    if (timeoutv && !timeoutv->isNull()) {
        if (!timeoutv->isNumber() || timeoutv->number <= 0 ||
            timeoutv->number > 300000) {
            respondBrokerErr(src.appRealm, src.windowId, id, "E_BAD_ARG",
                             "timeoutMs must be a number in 1..300000");
            return;
        }
        timeoutMs = (int)timeoutv->number;
    }

    if (!g.appEngine) {
        respondBrokerErr(src.appRealm, src.windowId, id, "E_SERVICE_NOT_FOUND",
                         "service is not provided: " + service);
        return;
    }

    PendingServiceCall call;
    call.callId = g.nextServiceCallId++;
    call.appRealm = src.appRealm;
    call.windowId = src.windowId;
    call.viewId = id;
    call.service = service;
    call.method = method;
    call.deadline = timeoutMs > 0 ? (DWORD)(GetTickCount() + (DWORD)timeoutMs) : 0;
    g.pendingServiceCalls.push_back(call);

    Json env = Json::makeObject();
    env.set("kind", Json::makeString("serviceCall"));
    env.set("callId", Json::makeNumber(call.callId));
    env.set("windowId", Json::makeNumber(src.windowId));
    env.set("service", Json::makeString(service));
    env.set("method", Json::makeString(method));
    env.set("args", arg1 ? *arg1 : Json::makeNull());
    if (!deliverHostBroker(true, 0, env.dump())) {
        for (size_t i = 0; i < g.pendingServiceCalls.size(); ++i) {
            if (g.pendingServiceCalls[i].callId == call.callId) {
                g.pendingServiceCalls.erase(g.pendingServiceCalls.begin() + (long)i);
                break;
            }
        }
        respondBrokerErr(src.appRealm, src.windowId, id, "E_SERVICE",
                         "service call could not be delivered");
    }
}

static void handleServiceResponse(const apphost::Json& env)
{
    using apphost::Json;
    const Json* cidv = env.find("callId");
    if (!cidv || !cidv->isNumber())
        return;
    int callId = (int)cidv->number;
    PendingServiceCall call;
    bool found = false;
    for (size_t i = 0; i < g.pendingServiceCalls.size(); ++i) {
        if (g.pendingServiceCalls[i].callId == callId) {
            call = g.pendingServiceCalls[i];
            g.pendingServiceCalls.erase(g.pendingServiceCalls.begin() + (long)i);
            found = true;
            break;
        }
    }
    if (!found)
        return;

    const Json* okv = env.find("ok");
    bool ok = okv && okv->isBool() && okv->boolean;
    if (ok) {
        const Json* rv = env.find("result");
        Json result = rv ? *rv : Json::makeNull();
        respondBrokerOk(call.appRealm, call.windowId, call.viewId, result);
        return;
    }
    std::string code = "E_SERVICE";
    std::string message = "service handler failed";
    const Json* errv = env.find("error");
    if (errv && errv->isObject()) {
        const Json* cv = errv->find("code");
        if (cv && cv->isString() && !cv->string.empty())
            code = cv->string;
        const Json* mv = errv->find("message");
        if (mv && mv->isString() && !mv->string.empty())
            message = mv->string;
    }
    respondBrokerErr(call.appRealm, call.windowId, call.viewId, code, message);
}

static bool serviceEventIsProgress(const std::string& event)
{
    if (event == "progress")
        return true;
    const std::string suffix = ".progress";
    return event.size() > suffix.size() &&
           event.compare(event.size() - suffix.size(), suffix.size(), suffix) == 0;
}

static void handleServiceEvent(const apphost::Json& env)
{
    using apphost::Json;
    const Json* sv = env.find("service");
    const Json* evv = env.find("event");
    if (!sv || !sv->isString() || !evv || !evv->isString() ||
        !serviceNameValid(sv->string) || evv->string.empty())
        return;
    const Json* payload = env.find("payload");
    std::string payloadJson = payload ? payload->dump() : "null";
    bool coalesce = serviceEventIsProgress(evv->string);

    if (coalesce) {
        for (size_t i = 0; i < g.pendingServiceEvents.size(); ++i) {
            PendingServiceEvent& e = g.pendingServiceEvents[i];
            if (e.service == sv->string && e.event == evv->string) {
                e.payloadJson = payloadJson;
                e.coalesce = true;
                return;
            }
        }
    }
    PendingServiceEvent e;
    e.service = sv->string;
    e.event = evv->string;
    e.payloadJson = payloadJson;
    e.coalesce = coalesce;
    g.pendingServiceEvents.push_back(e);
}

static void handleServiceDispose(const apphost::Json& env)
{
    using apphost::Json;
    const Json* sv = env.find("service");
    if (!sv || !sv->isString() || sv->string.empty())
        return;
    std::string service = sv->string;
    for (size_t i = 0; i < g.pendingServiceCalls.size();) {
        const PendingServiceCall& call = g.pendingServiceCalls[i];
        if (call.service == service) {
            PendingServiceCall copy = call;
            g.pendingServiceCalls.erase(g.pendingServiceCalls.begin() + (long)i);
            respondBrokerErr(copy.appRealm, copy.windowId, copy.viewId,
                             "E_SERVICE_NOT_FOUND", "service disposed: " + service);
        } else {
            ++i;
        }
    }
}

static bool normalizeNativeName(const std::string& input, std::string* normOut,
                                std::string* why)
{
    std::string s = input;
    for (size_t i = 0; i < s.size(); ++i) {
        if (s[i] == '\\')
            s[i] = '/';
    }
    if (s.empty()) {
        if (why) *why = "native module name is empty";
        return false;
    }
    if (s[0] == '/') {
        if (why) *why = "native module path must be relative";
        return false;
    }
    for (size_t i = 0; i < s.size(); ++i) {
        unsigned char c = (unsigned char)s[i];
        if (c == ':' || c == '*' || c == '?' || c == '"' || c == '<' || c == '>' || c == '|' ||
            c < 0x20) {
            if (why) *why = "native module name contains an invalid character";
            return false;
        }
    }
    std::string norm;
    size_t start = 0;
    while (start <= s.size()) {
        size_t slash = s.find('/', start);
        std::string seg = slash == std::string::npos ? s.substr(start)
                                                     : s.substr(start, slash - start);
        if (seg.empty()) {
            if (why) *why = "native module path has an empty segment";
            return false;
        }
        if (seg == "." || seg == "..") {
            if (why) *why = "native module path escape ('..' / '.') is not allowed";
            return false;
        }
        if (!norm.empty())
            norm.push_back('/');
        norm += seg;
        if (slash == std::string::npos)
            break;
        start = slash + 1;
    }
    if (norm.size() < 6 ||
        norm.compare(norm.size() - 5, 5, ".node") != 0) {
        if (why) *why = "native module must have a .node extension";
        return false;
    }
    *normOut = norm;
    return true;
}

static void handleNativeRequest(const BrokerInboxItem& src, int id, const std::string& method,
                                const apphost::Json* arg0)
{
    using apphost::Json;

    if (method != "load") {
        respondBrokerErr(src.appRealm, src.windowId, id, "E_BAD_ARG",
                         "unknown native method: " + method);
        return;
    }
    if (!src.appRealm) {
        respondBrokerErr(src.appRealm, src.windowId, id, "E_NATIVE_DENIED",
                         "host.native is only available in the App Realm");
        return;
    }
    if (!arg0 || !arg0->isString()) {
        respondBrokerErr(src.appRealm, src.windowId, id, "E_BAD_ARG",
                         "native.load expects a module file name");
        return;
    }
    std::string norm, why;
    if (!normalizeNativeName(arg0->string, &norm, &why)) {
        respondBrokerErr(src.appRealm, src.windowId, id, "E_NATIVE_DENIED", why);
        return;
    }

    bool listed = false;
    const Json* nativeCaps = g.manifest.capabilities.raw.find("native");
    if (nativeCaps && nativeCaps->isArray()) {
        for (size_t i = 0; i < nativeCaps->items.size(); ++i) {
            if (!nativeCaps->items[i].isString())
                continue;
            std::string entryNorm, entryWhy;
            if (!normalizeNativeName(nativeCaps->items[i].string, &entryNorm, &entryWhy))
                continue;
            if (entryNorm == norm) {
                listed = true;
                break;
            }
        }
    }
    if (!listed) {
        respondBrokerErr(src.appRealm, src.windowId, id, "E_NATIVE_DENIED",
                         "native module is not declared in manifest native whitelist: " + norm);
        return;
    }

    std::string appCanon;
    if (!fsCanonicalExisting(g.appDir, &appCanon)) {
        respondBrokerErr(src.appRealm, src.windowId, id, "E_NATIVE_DENIED",
                         "cannot resolve application directory");
        return;
    }
    std::string relWin = norm;
    for (size_t i = 0; i < relWin.size(); ++i) {
        if (relWin[i] == '/')
            relWin[i] = '\\';
    }
    std::string full = joinPath(g.appDir, relWin);
    DWORD attr = GetFileAttributesW(utf8ToWide(full).c_str());
    if (attr == INVALID_FILE_ATTRIBUTES || (attr & FILE_ATTRIBUTE_DIRECTORY)) {
        respondBrokerErr(src.appRealm, src.windowId, id, "E_NATIVE_DENIED",
                         "native module not found in application directory: " + norm);
        return;
    }
    std::string targetCanon;
    if (!fsCanonicalExisting(full, &targetCanon) ||
        !fsPathWithinRoot(targetCanon, appCanon, false)) {
        respondBrokerErr(src.appRealm, src.windowId, id, "E_NATIVE_DENIED",
                         "native module resolves outside the application directory: " + norm);
        return;
    }
    wchar_t absBuf[4096];
    DWORD absLen = GetFullPathNameW(utf8ToWide(full).c_str(), 4096, absBuf, NULL);
    if (absLen == 0 || absLen >= 4096) {
        respondBrokerErr(src.appRealm, src.windowId, id, "E_NATIVE_DENIED",
                         "cannot resolve native module path: " + norm);
        return;
    }
    std::string absPath = wideToUtf8(std::wstring(absBuf, absLen));
    Json result = Json::makeObject();
    result.set("path", Json::makeString(absPath));
    appLog("[native] allowed %s -> %s", norm.c_str(), absPath.c_str());
    respondBrokerOk(src.appRealm, src.windowId, id, result);
}

static std::string safeAppLogFileId()
{
    std::string s = g.manifest.id;
    std::string out;
    for (size_t i = 0; i < s.size(); ++i) {
        unsigned char c = (unsigned char)s[i];
        bool ok = (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') ||
                  (c >= '0' && c <= '9') || c == '-' || c == '_' || c == '.';
        out.push_back(ok ? (char)c : '_');
    }
    if (out.empty() || out == "." || out == "..")
        out = "app";
    return out;
}

static bool appLogFileSize(const std::string& path, unsigned long long* sizeOut)
{
    WIN32_FILE_ATTRIBUTE_DATA fad;
    if (!GetFileAttributesExW(utf8ToWide(path).c_str(), GetFileExInfoStandard, &fad))
        return false;
    *sizeOut = ((unsigned long long)fad.nFileSizeHigh << 32) | fad.nFileSizeLow;
    return true;
}

static bool appendAppLog(const std::string& level, bool appRealm, int windowId,
                        const std::string& msgIn, std::string* err)
{
    static const unsigned long long kMaxBytes = 256ULL * 1024ULL;
    static const int kBackups = 3;

    if (!g.pathsReady) {
        std::string perr;
        if (!prepareAppPaths(&perr)) {
            if (err) *err = perr;
            return false;
        }
    }
    std::string logsDir = appPathFor("logs");
    if (logsDir.empty()) {
        if (err) *err = "logs directory is unavailable";
        return false;
    }
    if (!ensureDirExists(logsDir)) {
        if (err) *err = "cannot create logs directory";
        return false;
    }
    std::string path = joinPath(logsDir, safeAppLogFileId() + ".log");

    std::string msg = msgIn;
    if (msg.size() > 12000)
        msg.resize(12000);
    for (size_t i = 0; i < msg.size(); ++i) {
        if (msg[i] == '\r' || msg[i] == '\n' || msg[i] == '\0')
            msg[i] = ' ';
    }

    SYSTEMTIME st;
    GetLocalTime(&st);
    char prefix[128];
    _snprintf(prefix, sizeof(prefix) - 1, "%04d-%02d-%02d %02d:%02d:%02d.%03d [%s] %s ",
              (int)st.wYear, (int)st.wMonth, (int)st.wDay,
              (int)st.wHour, (int)st.wMinute, (int)st.wSecond, (int)st.wMilliseconds,
              level.c_str(), appRealm ? "app" : "view");
    prefix[sizeof(prefix) - 1] = 0;
    std::string line = std::string(prefix);
    if (!appRealm) {
        char vw[48];
        _snprintf(vw, sizeof(vw) - 1, "#%d ", windowId);
        vw[sizeof(vw) - 1] = 0;
        line += vw;
    }
    line += msg;
    line.push_back('\n');

    unsigned long long size = 0;
    if (appLogFileSize(path, &size) && size + line.size() > kMaxBytes) {
        for (int i = kBackups; i >= 1; --i) {
            std::string src = (i == 1) ? path : (path + "." + std::to_string(i - 1));
            std::string dst = path + "." + std::to_string(i);
            MoveFileExW(utf8ToWide(src).c_str(), utf8ToWide(dst).c_str(),
                        MOVEFILE_REPLACE_EXISTING);
        }
    }

    HANDLE f = CreateFileW(utf8ToWide(path).c_str(), FILE_APPEND_DATA,
                           FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE,
                           NULL, OPEN_ALWAYS, FILE_ATTRIBUTE_NORMAL, NULL);
    if (f == INVALID_HANDLE_VALUE) {
        if (err) *err = "cannot open application log file";
        return false;
    }
    size_t off = 0;
    bool ok = true;
    while (off < line.size()) {
        DWORD wrote = 0;
        DWORD chunk = (DWORD)((line.size() - off) > 65536 ? 65536 : (line.size() - off));
        if (!WriteFile(f, line.data() + off, chunk, &wrote, NULL) || wrote == 0) {
            ok = false;
            break;
        }
        off += wrote;
    }
    CloseHandle(f);
    if (!ok && err)
        *err = "cannot write application log file";
    return ok;
}

static void handleLogRequest(const BrokerInboxItem& src, int id, const std::string& method,
                             const apphost::Json* arg0)
{
    if (method != "info" && method != "warn" && method != "error") {
        respondBrokerErr(src.appRealm, src.windowId, id, "E_BAD_ARG",
                         "unknown log method: " + method);
        return;
    }
    if (!arg0 || !arg0->isString()) {
        respondBrokerErr(src.appRealm, src.windowId, id, "E_BAD_ARG",
                         "host.log expects a message string");
        return;
    }
    std::string level = method == "info" ? "INFO" : (method == "warn" ? "WARN" : "ERROR");
    std::string err;
    if (!appendAppLog(level, src.appRealm, src.windowId, arg0->string, &err)) {
        respondBrokerErr(src.appRealm, src.windowId, id, "E_IO", err);
        return;
    }
    respondBrokerOk(src.appRealm, src.windowId, id, apphost::Json::makeBool(true));
}

static void handleTasksRequest(const BrokerInboxItem& src, int id, const std::string& method,
                               const apphost::Json* arg0, const apphost::Json* arg1)
{
    using apphost::Json;

    if (!src.appRealm) {
        respondBrokerErr(src.appRealm, src.windowId, id, "E_CAPABILITY",
                         "host.tasks is only available in the App Realm");
        return;
    }
    const Json* tv = g.manifest.capabilities.raw.find("tasks");
    bool declared = tv && ((tv->isBool() && tv->boolean) ||
                           (tv->isArray() && !tv->items.empty()));
    if (!declared) {
        respondBrokerErr(src.appRealm, src.windowId, id, "E_CAPABILITY",
                         "capability not declared: tasks");
        return;
    }
    if (method == "register") {
        if (!arg0 || !arg0->isString() || arg0->string.empty() ||
            !arg1 || !arg1->isString() || arg1->string.empty()) {
            respondBrokerErr(src.appRealm, src.windowId, id, "E_BAD_ARG",
                             "tasks.register expects [id, name]");
            return;
        }
        bool found = false;
        for (size_t i = 0; i < g.hostTasks.size(); ++i) {
            if (g.hostTasks[i].id == arg0->string) {
                g.hostTasks[i].name = arg1->string;
                g.hostTasks[i].status = "running";
                found = true;
                break;
            }
        }
        if (!found) {
            AppState::HostTaskRecord rec;
            rec.id = arg0->string;
            rec.name = arg1->string;
            rec.status = "running";
            g.hostTasks.push_back(rec);
        }
        appLog("[task] active id=%s name=%s", arg0->string.c_str(), arg1->string.c_str());
        respondBrokerOk(src.appRealm, src.windowId, id, Json::makeBool(true));
        return;
    }
    if (method == "end") {
        if (!arg0 || !arg0->isString() || arg0->string.empty() ||
            !arg1 || !arg1->isString() || arg1->string.empty()) {
            respondBrokerErr(src.appRealm, src.windowId, id, "E_BAD_ARG",
                             "tasks.end expects [id, status]");
            return;
        }
        bool found = false;
        for (size_t i = 0; i < g.hostTasks.size(); ++i) {
            if (g.hostTasks[i].id == arg0->string) {
                g.hostTasks[i].status = arg1->string;
                found = true;
                break;
            }
        }
        if (!found) {
            respondBrokerErr(src.appRealm, src.windowId, id, "E_BAD_ARG",
                             "unknown task id: " + arg0->string);
            return;
        }
        appLog("[task] end id=%s status=%s", arg0->string.c_str(), arg1->string.c_str());
        respondBrokerOk(src.appRealm, src.windowId, id, Json::makeBool(true));
        return;
    }
    respondBrokerErr(src.appRealm, src.windowId, id, "E_BAD_ARG",
                     "unknown tasks method: " + method);
}

static void handleBrokerRequest(const BrokerInboxItem& src, const apphost::Json& env)
{
    using apphost::Json;

    const Json* idv = env.find("id");
    if (!idv || !idv->isNumber())
        return;
    int id = (int)idv->number;
    const Json* modv = env.find("module");
    const Json* methodv = env.find("method");
    if (!modv || !modv->isString() || !methodv || !methodv->isString()) {
        respondBrokerErr(src.appRealm, src.windowId, id, "E_BAD_ARG",
                         "broker request needs module and method");
        return;
    }
    std::string module = modv->string;
    std::string method = methodv->string;

    const Json* argsv = env.find("args");
    const Json* arg0 = NULL;
    const Json* arg1 = NULL;
    const Json* arg2 = NULL;
    const Json* arg3 = NULL;
    if (argsv && argsv->isArray()) {
        if (argsv->items.size() > 0) arg0 = &argsv->items[0];
        if (argsv->items.size() > 1) arg1 = &argsv->items[1];
        if (argsv->items.size() > 2) arg2 = &argsv->items[2];
        if (argsv->items.size() > 3) arg3 = &argsv->items[3];
    }

    /* __test is gated by an environment flag (automated tests only). */
    if (module == "__test") {
        if (!g.hostTestApi) {
            respondBrokerErr(src.appRealm, src.windowId, id, "E_CAPABILITY",
                             "__test API is not enabled");
            return;
        }
        if (method == "report") {
            std::string tag = (arg0 && arg0->isString()) ? arg0->string : "report";
            Json data = arg1 ? *arg1 : Json::makeNull();
            appendHostTestReport(tag, data);
            respondBrokerOk(src.appRealm, src.windowId, id, Json::makeBool(true));
            return;
        }
        if (method == "delay") {
            int ms = (arg0 && arg0->isNumber()) ? (int)arg0->number : 0;
            if (ms < 0) ms = 0;
            if (ms > 60000) ms = 60000;
            PendingBrokerTask task;
            task.appRealm = src.appRealm;
            task.windowId = src.windowId;
            task.id = id;
            task.due = GetTickCount() + (DWORD)ms;
            task.ms = ms;
            task.module = module;
            task.method = method;
            g.pendingBrokerTasks.push_back(task);
            return;
        }
        respondBrokerErr(src.appRealm, src.windowId, id, "E_BAD_ARG",
                         "unknown __test method: " + method);
        return;
    }

    /* Application-private services are authorized by service/method entries
     * in capabilities.services (true, ["service"], or ["service.method"]). */
    if (module == "services") {
        handleServicesRequest(src, id, method, arg0, arg1, env.find("timeoutMs"));
        return;
    }

    /* Native modules are authorized by the manifest `native` file whitelist
     * (not by a `native.load` method entry), and are App Realm only. */
    if (module == "native") {
        handleNativeRequest(src, id, method, arg0);
        return;
    }

    /* Background task registry is App Realm only and gated by `tasks`
     * (true or a non-empty method list). */
    if (module == "tasks") {
        handleTasksRequest(src, id, method, arg0, arg1);
        return;
    }

    /* Virtual-origin routes are registered locally in the App Realm runtime;
     * the broker path exists only so capability/realm checks stay consistent
     * for raw calls and cannot widen the View surface. */
    if (module == "web") {
        if (!src.appRealm) {
            respondBrokerErr(src.appRealm, src.windowId, id, "E_CAPABILITY",
                             "host.web.route is only available in the App Realm");
            return;
        }
        if (!g.manifest.capabilities.allows("web", "route")) {
            respondBrokerErr(src.appRealm, src.windowId, id, "E_CAPABILITY",
                             "capability not declared: web.route");
            return;
        }
        if (method != "route") {
            respondBrokerErr(src.appRealm, src.windowId, id, "E_BAD_ARG",
                             "unknown web method: " + method);
            return;
        }
        respondBrokerErr(src.appRealm, src.windowId, id, "E_BAD_ARG",
                         "host.web.route is a runtime API and must be called from main.js");
        return;
    }

    /* Basic identity is always available to a manifest app. */
    bool skipCapability = (module == "app" && method == "info");
    /* copyTo/moveTo are handle-scoped variants of copy/move and reuse those capability names. */
    std::string capMethod = method;
    if (module == "fs" && method == "copyTo") capMethod = "copy";
    if (module == "fs" && method == "moveTo") capMethod = "move";
    if (!skipCapability) {
        bool allowed = src.appRealm
            ? g.manifest.capabilities.allows(module, capMethod)
            : windowCapabilityAllows(findWindow(src.windowId), module, capMethod);
        if (!allowed && module == "fs" && (method == "close" || method == "unwatch")) {
            auto capAllows = [&](const std::string& m) {
                return src.appRealm
                    ? g.manifest.capabilities.allows("fs", m)
                    : windowCapabilityAllows(findWindow(src.windowId), "fs", m);
            };
            if (method == "unwatch") {
                allowed = capAllows("watch");
            } else {
                allowed = capAllows("readText") || capAllows("readBytes") ||
                          capAllows("write") || capAllows("append") ||
                          capAllows("list") || capAllows("stat") ||
                          capAllows("watch") || capAllows("root") ||
                          capAllows("openRoot") || capAllows("volumes") ||
                          capAllows("knownRoots") || capAllows("trash") ||
                          capAllows("mkdir") || capAllows("remove") ||
                          capAllows("rename") || capAllows("move") ||
                          capAllows("copy");
            }
        }
        if (!allowed) {
            respondBrokerErr(src.appRealm, src.windowId, id, "E_CAPABILITY",
                             "capability not declared: " + module + "." + method);
            return;
        }
    }

    if (module == "app" && method == "info") {
        Json info = Json::makeObject();
        info.set("id", Json::makeString(g.manifest.id));
        info.set("name", Json::makeString(g.manifest.name));
        info.set("version", Json::makeString(g.manifest.version));
        info.set("apiVersion", Json::makeNumber(g.manifest.apiVersion));
        respondBrokerOk(src.appRealm, src.windowId, id, info);
        return;
    }

    if (module == "app" && method == "quit") {
        respondBrokerOk(src.appRealm, src.windowId, id, Json::makeBool(true));
        if (g.newStyle) {
            requestQuit("host.app.quit");
        } else {
            g.quitting = true;
            if (!g.quitPosted) {
                g.quitPosted = true;
                appLog("host.app.quit");
                PostQuitMessage(0);
            }
        }
        return;
    }

    if (module == "window" && method == "open") {
        if (!arg0 || !arg0->isObject()) {
            respondBrokerErr(src.appRealm, src.windowId, id, "E_BAD_ARG",
                             "window.open expects an options object");
            return;
        }
        std::string entry = g.manifest.windowEntry;
        if (const Json* ev = arg0->find("entry")) {
            if (!ev->isString()) {
                respondBrokerErr(src.appRealm, src.windowId, id, "E_BAD_ARG",
                                 "window.open entry must be a string");
                return;
            }
            entry = ev->string;
        }
        std::string normEntry;
        std::string why;
        if (!apphost::normalizeRelativeEntry(entry, &normEntry, &why)) {
            respondBrokerErr(src.appRealm, src.windowId, id, "E_CAPABILITY",
                             "window.open entry rejected: " + why);
            return;
        }
        if (g.manifest.hasWeb && !isEntryInsideWebRoot(normEntry)) {
            respondBrokerErr(src.appRealm, src.windowId, id, "E_BAD_ARG",
                             "window.open entry is outside web.root: " + normEntry);
            return;
        }
        std::string entryPath = joinPath(g.appDir, normEntry);
        DWORD attr = GetFileAttributesW(utf8ToWide(entryPath).c_str());
        if (attr == INVALID_FILE_ATTRIBUTES || (attr & FILE_ATTRIBUTE_DIRECTORY)) {
            respondBrokerErr(src.appRealm, src.windowId, id, "E_BAD_ARG",
                             "window.open entry not found: " + normEntry);
            return;
        }
        std::string title = g.manifest.name;
        if (const Json* tv = arg0->find("title")) {
            if (!tv->isString()) {
                respondBrokerErr(src.appRealm, src.windowId, id, "E_BAD_ARG",
                                 "window.open title must be a string");
                return;
            }
            title = tv->string;
        }
        int width = g.manifest.width;
        int height = g.manifest.height;
        if (const Json* size = arg0->find("size")) {
            if (!size->isArray() || size->items.size() != 2 ||
                !size->items[0].isNumber() || !size->items[1].isNumber()) {
                respondBrokerErr(src.appRealm, src.windowId, id, "E_BAD_ARG",
                                 "window.open size must be [width, height]");
                return;
            }
            width = (int)size->items[0].number;
            height = (int)size->items[1].number;
            if (width < 100 || height < 100) {
                respondBrokerErr(src.appRealm, src.windowId, id, "E_BAD_ARG",
                                 "window.open size must be >= 100x100");
                return;
            }
        }
        apphost::CapabilitySet childCaps = g.manifest.capabilities;
        if (const Json* cv = arg0->find("capabilities")) {
            if (!cv->isObject()) {
                respondBrokerErr(src.appRealm, src.windowId, id, "E_BAD_ARG",
                                 "window.open capabilities must be an object");
                return;
            }
            apphost::CapabilitySet requested;
            requested.raw = *cv;
            std::string capWhy;
            if (!requested.isSubsetOf(g.manifest.capabilities, &capWhy)) {
                respondBrokerErr(src.appRealm, src.windowId, id, "E_CAPABILITY", capWhy);
                return;
            }
            childCaps = requested;
        }
        WindowShape childShape;
        std::string shapeWhy;
        if (!parseWindowShapeOptions(arg0, windowShapeFromManifest(g.manifest),
                                     &childShape, &shapeWhy)) {
            respondBrokerErr(src.appRealm, src.windowId, id, "E_BAD_ARG", shapeWhy);
            return;
        }
        AppWindow* child = createHostWindow(normEntry, title, width, height,
                                            childCaps.raw.dump(), true, NULL,
                                            &childShape);
        if (!child) {
            respondBrokerErr(src.appRealm, src.windowId, id, "E_IO",
                             "window creation failed");
            return;
        }
        respondBrokerOk(src.appRealm, src.windowId, id, windowHandleDescriptor(child));
        return;
    }

    if (module == "window") {
        if (method == "get" || method == "list") {
            if (!src.appRealm) {
                respondBrokerErr(src.appRealm, src.windowId, id, "E_CAPABILITY",
                                 "window." + method + " is only available in the App Realm");
                return;
            }
            if (method == "list") {
                Json arr = Json::makeArray();
                for (size_t i = 0; i < g.windows.size(); ++i) {
                    AppWindow* w = g.windows[i];
                    if (w && w->hwnd)
                        arr.push(windowHandleDescriptor(w));
                }
                respondBrokerOk(src.appRealm, src.windowId, id, arr);
                return;
            }
            int wid = 0;
            if (arg0 && arg0->isNumber())
                wid = (int)arg0->number;
            else if (arg0 && arg0->isObject()) {
                const Json* widv = arg0->find("windowId");
                if (widv && widv->isNumber())
                    wid = (int)widv->number;
            }
            AppWindow* found = findWindow(wid);
            if (!found) {
                respondBrokerErr(src.appRealm, src.windowId, id, "E_BAD_ARG",
                                 "target window is not available");
                return;
            }
            if (!found->hwnd) {
                respondBrokerErr(src.appRealm, src.windowId, id, "E_HANDLE_CLOSED",
                                 "window handle is closed");
                return;
            }
            respondBrokerOk(src.appRealm, src.windowId, id, windowHandleDescriptor(found));
            return;
        }

        static const char* methods[] = { "state", "close", "minimize", "maximize", "restore",
                                         "focus", "setTitle", "setFullscreen" };
        bool known = false;
        for (size_t i = 0; i < sizeof(methods) / sizeof(methods[0]); ++i) {
            if (method == methods[i]) { known = true; break; }
        }
        if (!known) {
            respondBrokerErr(src.appRealm, src.windowId, id, "E_CAPABILITY",
                             "service method not available: window." + method);
            return;
        }

        AppWindow* target = NULL;
        const Json* val = NULL;
        if (src.appRealm) {
            int wid = 0;
            if (arg0 && arg0->isNumber())
                wid = (int)arg0->number;
            else if (arg0 && arg0->isObject()) {
                const Json* widv = arg0->find("windowId");
                if (widv && widv->isNumber())
                    wid = (int)widv->number;
            }
            target = findWindow(wid);
            val = arg1;
        } else {
            target = findWindow(src.windowId);
            val = arg0;
        }
        if (!target) {
            respondBrokerErr(src.appRealm, src.windowId, id, "E_BAD_ARG",
                             "target window is not available");
            return;
        }
        if (!target->hwnd) {
            respondBrokerErr(src.appRealm, src.windowId, id, "E_HANDLE_CLOSED",
                             "window handle is closed");
            return;
        }

        if (method == "state") {
            respondBrokerOk(src.appRealm, src.windowId, id, windowStateJson(target));
            return;
        }
        if (method == "close") {
            if (!target->shape.closable) {
                respondBrokerErr(src.appRealm, src.windowId, id, "E_CAPABILITY",
                                 "window is not closable");
                return;
            }
            respondBrokerOk(src.appRealm, src.windowId, id, Json::makeBool(true));
            PostMessageW(target->hwnd, WM_CLOSE, 0, 0);
            return;
        }
        if (method == "minimize") {
            if (!target->shape.minimizable) {
                respondBrokerErr(src.appRealm, src.windowId, id, "E_CAPABILITY",
                                 "window is not minimizable");
                return;
            }
            if (target->showPending)
                finishPendingShow(target, "explicit");
            ShowWindow(target->hwnd, SW_MINIMIZE);
            respondBrokerOk(src.appRealm, src.windowId, id, Json::makeBool(true));
            return;
        }
        if (method == "maximize") {
            if (!target->shape.maximizable) {
                respondBrokerErr(src.appRealm, src.windowId, id, "E_CAPABILITY",
                                 "window is not maximizable");
                return;
            }
            if (target->showPending)
                finishPendingShow(target, "explicit");
            ShowWindow(target->hwnd, SW_MAXIMIZE);
            respondBrokerOk(src.appRealm, src.windowId, id, Json::makeBool(true));
            return;
        }
        if (method == "restore") {
            if (target->showPending)
                finishPendingShow(target, "explicit");
            ShowWindow(target->hwnd, SW_RESTORE);
            respondBrokerOk(src.appRealm, src.windowId, id, Json::makeBool(true));
            return;
        }
        if (method == "focus") {
            if (!target->shown) {
                if (target->showPending)
                    finishPendingShow(target, "explicit");
                else
                    showAppWindow(target, false);
            }
            SetForegroundWindow(target->hwnd);
            if (target->view)
                agave_webview_set_focus(target->view);
            respondBrokerOk(src.appRealm, src.windowId, id, Json::makeBool(true));
            return;
        }
        if (method == "setTitle") {
            if (!val || !val->isString()) {
                respondBrokerErr(src.appRealm, src.windowId, id, "E_BAD_ARG",
                                 "window.setTitle expects a string");
                return;
            }
            setWindowTitle(target, val->string);
            respondBrokerOk(src.appRealm, src.windowId, id, Json::makeBool(true));
            return;
        }
        if (method == "setFullscreen") {
            if (!val || !val->isBool()) {
                respondBrokerErr(src.appRealm, src.windowId, id, "E_BAD_ARG",
                                 "window.setFullscreen expects a boolean");
                return;
            }
            setWindowFullscreen(target, val->boolean);
            respondBrokerOk(src.appRealm, src.windowId, id, Json::makeBool(true));
            return;
        }
    }

    if (module == "paths") {
        static const char* names[] = { "data", "cache", "logs", "temp", "resources", "app" };
        bool known = false;
        for (size_t i = 0; i < sizeof(names) / sizeof(names[0]); ++i) {
            if (method == names[i]) { known = true; break; }
        }
        if (!known) {
            respondBrokerErr(src.appRealm, src.windowId, id, "E_BAD_ARG",
                             "unknown paths method: " + method);
            return;
        }
        std::string dir;
        if (method == "app") {
            dir = g.appDir;
        } else {
            if (!g.pathsReady) {
                std::string perr;
                if (!prepareAppPaths(&perr)) {
                    respondBrokerErr(src.appRealm, src.windowId, id, "E_IO", perr);
                    return;
                }
            }
            dir = appPathFor(method);
        }
        if (dir.empty()) {
            respondBrokerErr(src.appRealm, src.windowId, id, "E_IO",
                             "app path is unavailable");
            return;
        }
        respondBrokerOk(src.appRealm, src.windowId, id, Json::makeString(dir));
        return;
    }

    if (module == "secrets") {
        handleSecretsRequest(src, id, method, arg0, arg1);
        return;
    }

    if (module == "dialog") {
        handleDialogRequest(src, id, method, arg0);
        return;
    }

    if (module == "fs") {
        handleFsRequest(src, id, method, arg0, arg1, arg2, arg3);
        return;
    }

    if (module == "log") {
        handleLogRequest(src, id, method, arg0);
        return;
    }

    if (module == "clipboard") {
        HWND owner = NULL;
        if (!src.appRealm) {
            AppWindow* ow = findWindow(src.windowId);
            if (ow)
                owner = ow->hwnd;
        }
        if (method == "writeText") {
            if (!arg0 || !arg0->isString()) {
                respondBrokerErr(src.appRealm, src.windowId, id, "E_BAD_ARG",
                                 "clipboard.writeText expects a string");
                return;
            }
            if (!clipboardWriteText(arg0->string, owner)) {
                respondBrokerErr(src.appRealm, src.windowId, id, "E_IO",
                                 "clipboard.writeText failed");
                return;
            }
            respondBrokerOk(src.appRealm, src.windowId, id, Json::makeBool(true));
            return;
        }
        if (method == "readText") {
            respondBrokerOk(src.appRealm, src.windowId, id,
                            Json::makeString(clipboardReadText(owner)));
            return;
        }
        if (method == "writeFiles") {
            if (!arg0 || !arg0->isArray() || arg0->items.empty()) {
                respondBrokerErr(src.appRealm, src.windowId, id, "E_BAD_ARG",
                                 "clipboard.writeFiles expects a non-empty path array");
                return;
            }
            std::vector<std::string> paths;
            for (size_t i = 0; i < arg0->items.size(); ++i) {
                const Json& item = arg0->items[i];
                if (!item.isString() || !isLocalAbsolutePath(item.string)) {
                    respondBrokerErr(src.appRealm, src.windowId, id, "E_BAD_ARG",
                                     "clipboard.writeFiles accepts local absolute paths only");
                    return;
                }
                paths.push_back(item.string);
            }
            if (!clipboardWriteFiles(paths, owner)) {
                respondBrokerErr(src.appRealm, src.windowId, id, "E_IO",
                                 "clipboard.writeFiles failed");
                return;
            }
            respondBrokerOk(src.appRealm, src.windowId, id, Json::makeBool(true));
            return;
        }
        if (method == "readFiles") {
            std::vector<std::string> files = clipboardReadFiles(owner);
            Json arr = Json::makeArray();
            for (size_t i = 0; i < files.size(); ++i)
                arr.push(Json::makeString(files[i]));
            respondBrokerOk(src.appRealm, src.windowId, id, arr);
            return;
        }
        respondBrokerErr(src.appRealm, src.windowId, id, "E_CAPABILITY",
                         "clipboard method not available: clipboard." + method);
        return;
    }

    if (module == "shell") {
        if (method == "openExternal") {
            if (!arg0 || !arg0->isString()) {
                respondBrokerErr(src.appRealm, src.windowId, id, "E_BAD_ARG",
                                 "shell.openExternal expects a URL string");
                return;
            }
            std::string url = arg0->string;
            if (url.compare(0, 7, "http://") != 0 && url.compare(0, 8, "https://") != 0) {
                respondBrokerErr(src.appRealm, src.windowId, id, "E_CAPABILITY",
                                 "shell.openExternal scheme is not allowed");
                return;
            }
            if (!shellOpenExternal(url)) {
                respondBrokerErr(src.appRealm, src.windowId, id, "E_IO",
                                 "shell.openExternal failed");
                return;
            }
            respondBrokerOk(src.appRealm, src.windowId, id, Json::makeBool(true));
            return;
        }
        if (method == "openPath") {
            if (!arg0 || !arg0->isString() || !isLocalAbsolutePath(arg0->string)) {
                respondBrokerErr(src.appRealm, src.windowId, id, "E_BAD_ARG",
                                 "shell.openPath expects a local absolute path");
                return;
            }
            std::wstring wpath = utf8ToWide(arg0->string);
            if (GetFileAttributesW(wpath.c_str()) == INVALID_FILE_ATTRIBUTES) {
                respondBrokerOk(src.appRealm, src.windowId, id, Json::makeBool(false));
                return;
            }
            if (!shellOpenPath(arg0->string)) {
                respondBrokerErr(src.appRealm, src.windowId, id, "E_IO",
                                 "shell.openPath failed");
                return;
            }
            respondBrokerOk(src.appRealm, src.windowId, id, Json::makeBool(true));
            return;
        }
        if (method == "reveal") {
            if (!arg0 || !arg0->isString() || !isLocalAbsolutePath(arg0->string)) {
                respondBrokerErr(src.appRealm, src.windowId, id, "E_BAD_ARG",
                                 "shell.reveal expects a local absolute path");
                return;
            }
            std::string path = arg0->string;
            std::wstring wpath = utf8ToWide(path);
            if (GetFileAttributesW(wpath.c_str()) == INVALID_FILE_ATTRIBUTES) {
                respondBrokerOk(src.appRealm, src.windowId, id, Json::makeBool(false));
                return;
            }
            if (!shellRevealPath(path)) {
                respondBrokerErr(src.appRealm, src.windowId, id, "E_IO",
                                 "shell.reveal failed");
                return;
            }
            respondBrokerOk(src.appRealm, src.windowId, id, Json::makeBool(true));
            return;
        }
        if (method == "getFileIcon") {
            if (!arg0 || !arg0->isString() || !isLocalAbsolutePath(arg0->string)) {
                respondBrokerErr(src.appRealm, src.windowId, id, "E_BAD_ARG",
                                 "shell.getFileIcon expects a local absolute path");
                return;
            }
            int size = 32;
            if (arg1 && !arg1->isNull()) {
                if (!arg1->isObject()) {
                    respondBrokerErr(src.appRealm, src.windowId, id, "E_BAD_ARG",
                                     "shell.getFileIcon options must be an object");
                    return;
                }
                const Json* sv = arg1->find("size");
                if (sv) {
                    if (!sv->isNumber() || sv->number != (double)(int)sv->number ||
                        sv->number < 8 || sv->number > 512) {
                        respondBrokerErr(src.appRealm, src.windowId, id, "E_BAD_ARG",
                                         "shell.getFileIcon size must be an integer in 8..512");
                        return;
                    }
                    size = (int)sv->number;
                }
            }
            std::string path = arg0->string;
            std::wstring wpath = utf8ToWide(path);
            if (GetFileAttributesW(wpath.c_str()) == INVALID_FILE_ATTRIBUTES) {
                respondBrokerOk(src.appRealm, src.windowId, id, Json::makeNull());
                return;
            }
            std::string url = getFileIconDataUrl(path, size);
            if (url.empty())
                respondBrokerOk(src.appRealm, src.windowId, id, Json::makeNull());
            else
                respondBrokerOk(src.appRealm, src.windowId, id, Json::makeString(url));
            return;
        }
    }

    respondBrokerErr(src.appRealm, src.windowId, id, "E_CAPABILITY",
                     "service method not available: " + module + "." + method);
}

static void fsTruncateTo(HANDLE f, LONGLONG size)
{
    if (f == INVALID_HANDLE_VALUE || size < 0)
        return;
    LARGE_INTEGER off;
    off.QuadPart = size;
    SetFilePointerEx(f, off, NULL, FILE_BEGIN);
    SetEndOfFile(f);
}

static void pumpTreeJobs(void)
{
    using apphost::Json;
    std::vector<FsJobMsg> batch;
    {
        std::lock_guard<std::mutex> lock(g_fsJobMsgMu);
        batch.swap(g_fsJobMsgs);
    }
    for (size_t b = 0; b < batch.size(); ++b) {
        const FsJobMsg& m = batch[b];
        size_t found = (size_t)-1;
        for (size_t i = 0; i < g.treeJobs.size(); ++i) {
            if (g.treeJobs[i].id == m.id &&
                g.treeJobs[i].job->appRealm == m.appRealm &&
                g.treeJobs[i].job->windowId == m.windowId) {
                found = i;
                break;
            }
        }
        if (found == (size_t)-1)
            continue;
        if (m.kind == "progress") {
            Json p = Json::makeObject();
            p.set("id", Json::makeNumber((double)m.id));
            p.set("op", Json::makeString(m.op));
            p.set("phase", Json::makeString(m.phase));
            p.set("done", Json::makeNumber((double)m.done));
            p.set("total", Json::makeNumber((double)m.total));
            p.set("bytesDone", Json::makeNumber((double)m.bytesDone));
            p.set("bytesTotal", Json::makeNumber((double)m.bytesTotal));
            p.set("current", Json::makeString(m.current));
            deliverHostBroker(m.appRealm, m.windowId,
                              brokerEventJson("fs.progress", p.dump()));
        } else if (m.kind == "done") {
            std::string resultJson = m.resultJson;
            g.treeJobs.erase(g.treeJobs.begin() + (long)found);
            Json res;
            std::string perr;
            if (apphost::parseJson(resultJson, &res, &perr))
                respondBrokerOk(m.appRealm, m.windowId, m.id, res);
            else
                respondBrokerOk(m.appRealm, m.windowId, m.id, Json::makeBool(true));
        } else {
            g.treeJobs.erase(g.treeJobs.begin() + (long)found);
            respondBrokerErr(m.appRealm, m.windowId, m.id,
                             m.code.empty() ? "E_IO" : m.code.c_str(),
                             m.message.empty() ? "file operation failed" : m.message.c_str());
        }
    }
}

static void pumpFsOps(void)
{
    using apphost::Json;

    pumpTreeJobs();

    for (size_t i = 0; i < g.pendingFsOps.size();) {
        PendingFsOp& op = g.pendingFsOps[i];
        bool eraseOp = false;
        bool failed = false;
        std::string err;

        if (op.op == "readText" || op.op == "readBytes") {
            char buf[65536];
            DWORD got = 0;
            if (!ReadFile(op.file, buf, sizeof(buf), &got, NULL)) {
                failed = true;
                err = "file read failed";
            } else if (got == 0) {
                Json result;
                if (op.op == "readText") {
                    result = Json::makeString(op.data);
                } else {
                    std::vector<unsigned char> bytes(op.data.begin(), op.data.end());
                    result = Json::makeString(bytesToBase64(bytes));
                }
                respondBrokerOk(op.appRealm, op.windowId, op.id, result);
                eraseOp = true;
            } else {
                op.data.append(buf, got);
                if (op.data.size() > 32u * 1024u * 1024u) {
                    failed = true;
                    err = "file exceeds 32MB read limit";
                }
            }
        } else {
            size_t remain = op.data.size() - op.offset;
            if (remain == 0) {
                if (op.op == "write") {
                    LARGE_INTEGER zero;
                    zero.QuadPart = 0;
                    SetFilePointerEx(op.file, zero, NULL, FILE_BEGIN);
                    SetEndOfFile(op.file);
                }
                respondBrokerOk(op.appRealm, op.windowId, op.id, Json::makeBool(true));
                eraseOp = true;
            } else {
                size_t chunk = remain > 65536 ? 65536 : remain;
                DWORD wrote = 0;
                if (!WriteFile(op.file, op.data.data() + op.offset, (DWORD)chunk,
                               &wrote, NULL) || wrote == 0) {
                    failed = true;
                    err = "file write failed";
                } else {
                    op.offset += wrote;
                    if (op.offset >= op.data.size()) {
                        if (op.op == "write")
                            SetEndOfFile(op.file);
                        respondBrokerOk(op.appRealm, op.windowId, op.id,
                                        Json::makeBool(true));
                        eraseOp = true;
                    }
                }
            }
        }

        if (failed) {
            if (op.truncateOnCancel)
                fsTruncateTo(op.file, op.originalSize);
            respondBrokerErr(op.appRealm, op.windowId, op.id, "E_IO",
                             err.empty() ? "file operation failed" : err);
            eraseOp = true;
        }
        if (eraseOp) {
            if (op.file != INVALID_HANDLE_VALUE) {
                CloseHandle(op.file);
                op.file = INVALID_HANDLE_VALUE;
            }
            g.pendingFsOps.erase(g.pendingFsOps.begin() + (long)i);
        } else {
            ++i;
        }
    }
}

static void pollFsWatchers(DWORD now)
{
    using apphost::Json;
    for (size_t i = 0; i < g.fsHandles.size(); ++i) {
        FsHandle& h = g.fsHandles[i];
        if (!h.watching || h.closed || !h.watchPrimed)
            continue;
        if ((LONG)(now - h.lastWatchTick) < 300)
            continue;
        h.lastWatchTick = now;
        std::string snap = fsDirSnapshot(h.rootCanon);
        if (snap == h.watchSnapshot)
            continue;
        h.watchSnapshot = snap;
        Json payload = Json::makeObject();
        payload.set("handleId", Json::makeNumber(h.id));
        payload.set("path", Json::makeString(""));
        deliverHostBroker(h.appRealm, h.windowId,
                          brokerEventJson("fs.change", payload.dump()));
    }
}

static void pumpServiceEvents(void)
{
    if (g.pendingServiceEvents.empty())
        return;
    std::vector<PendingServiceEvent> batch;
    batch.swap(g.pendingServiceEvents);
    for (size_t e = 0; e < batch.size(); ++e) {
        const PendingServiceEvent& ev = batch[e];
        std::string name = "service." + ev.service + "." + ev.event;
        std::string env = brokerEventJson(name, ev.payloadJson);
        for (size_t i = 0; i < g.windows.size(); ++i) {
            AppWindow* w = g.windows[i];
            if (!w || !w->hwnd || !w->view)
                continue;
            if (!sourceCapabilityAllowsService(w, ev.service, ev.event))
                continue;
            deliverHostBroker(false, w->id, env);
        }
    }
}

static void pumpHostBroker(void)
{
    using apphost::Json;

    while (!g.pendingHostEvents.empty()) {
        HostEvent ev = g.pendingHostEvents.front();
        g.pendingHostEvents.pop_front();
        std::string env = brokerEventJson(ev.name, ev.payloadJson);
        deliverHostBroker(ev.appRealm, ev.windowId, env);
    }

    for (int guard = 0; guard < 128 && !g.brokerInbox.empty(); ++guard) {
        BrokerInboxItem src = g.brokerInbox.front();
        g.brokerInbox.pop_front();

        Json env;
        std::string err;
        if (!apphost::parseJson(src.raw, &env, &err) || !env.isObject()) {
            appLog("[broker] bad envelope (window=%d app=%d): %s",
                   src.windowId, src.appRealm ? 1 : 0, err.c_str());
            continue;
        }
        const Json* kindv = env.find("kind");
        std::string kind = (kindv && kindv->isString()) ? kindv->string : "";
        if (kind == "hostReady") {
            if (!src.appRealm) {
                AppWindow* w = findWindow(src.windowId);
                if (w) {
                    w->hostReady = true;
                    if (g.quitState == QuitQuitting && !src.appRealm &&
                        quitSourcePending(src.windowId) && w->view) {
                        /* before-quit was queued before host.js existed; the
                         * first delivery was dropped. Do not wait for a reply
                         * the page never saw. */
                        quitRemovePendingSource(src.windowId);
                    }
                }
            }
            continue;
        }
        if (kind == "closeResp") {
            const Json* idv = env.find("id");
            int id = (idv && idv->isNumber()) ? (int)idv->number : 0;
            const Json* allowv = env.find("allow");
            bool allow = allowv && allowv->isBool() && allowv->boolean;
            AppWindow* w = findWindow(src.windowId);
            if (w && w->closingPending && w->closeRequestId == id) {
                w->closingPending = false;
                if (allow) {
                    appLog("[window] closing allowed id=%d window=%d", id, w->id);
                    if (w->hwnd)
                        DestroyWindow(w->hwnd);
                } else {
                    appLog("[window] closing blocked id=%d window=%d", id, w->id);
                }
            }
            continue;
        }
        if (kind == "lifecycleResp") {
            const Json* idv = env.find("id");
            int id = (idv && idv->isNumber()) ? (int)idv->number : 0;
            const Json* allowv = env.find("allow");
            bool allow = allowv && allowv->isBool() && allowv->boolean;
            int source = src.appRealm ? -1 : src.windowId;
            if (g.quitState == QuitQuitting && id == g.quitRequestId &&
                quitSourcePending(source)) {
                quitRemovePendingSource(source);
                if (!allow) {
                    appLog("[lifecycle] state quitting->running before-quit prevented source=%s",
                           source < 0 ? "app" : "window");
                    g.quitState = QuitRunning;
                    g.quitPendingSources.clear();
                    g.quitDeadline = 0;
                    g.quitReason.clear();
                }
            }
            continue;
        }
        if (kind == "cancel") {
            const Json* idv = env.find("id");
            int id = (idv && idv->isNumber()) ? (int)idv->number : 0;
            const Json* reasonv = env.find("reason");
            std::string reason = (reasonv && reasonv->isString()) ? reasonv->string : "user-abort";
            bool found = false;
            for (size_t i = 0; i < g.pendingBrokerTasks.size(); ++i) {
                const PendingBrokerTask& t = g.pendingBrokerTasks[i];
                if (t.appRealm == src.appRealm && t.windowId == src.windowId &&
                    t.id == id) {
                    g.pendingBrokerTasks.erase(g.pendingBrokerTasks.begin() + (long)i);
                    found = true;
                    break;
                }
            }
            if (!found) {
                for (size_t i = 0; i < g.treeJobs.size(); ++i) {
                    TreeJobState& t = g.treeJobs[i];
                    if (t.job->appRealm == src.appRealm &&
                        t.job->windowId == src.windowId &&
                        t.id == id) {
                        t.job->cancelFlag.store(true);
                        g.treeJobs.erase(g.treeJobs.begin() + (long)i);
                        found = true;
                        break;
                    }
                }
            }
            if (!found) {
                for (size_t i = 0; i < g.pendingFsOps.size(); ++i) {
                    PendingFsOp& op = g.pendingFsOps[i];
                    if (op.appRealm == src.appRealm && op.windowId == src.windowId &&
                        op.id == id) {
                        if (op.truncateOnCancel)
                            fsTruncateTo(op.file, op.originalSize);
                        if (op.file != INVALID_HANDLE_VALUE)
                            CloseHandle(op.file);
                        op.file = INVALID_HANDLE_VALUE;
                        g.pendingFsOps.erase(g.pendingFsOps.begin() + (long)i);
                        found = true;
                        break;
                    }
                }
            }
            if (!found) {
                for (size_t i = 0; i < g.pendingServiceCalls.size(); ++i) {
                    const PendingServiceCall& p = g.pendingServiceCalls[i];
                    if (p.appRealm == src.appRealm && p.windowId == src.windowId &&
                        p.viewId == id) {
                        PendingServiceCall copy = p;
                        g.pendingServiceCalls.erase(g.pendingServiceCalls.begin() + (long)i);
                        sendServiceCancelToApp(copy.callId, reason);
                        found = true;
                        break;
                    }
                }
            }
            if (found) {
                respondBrokerErr(src.appRealm, src.windowId, id, "E_CANCELLED",
                                 "request cancelled");
                appLog("[broker] cancelled id=%d window=%d app=%d", id, src.windowId,
                       src.appRealm ? 1 : 0);
            }
            continue;
        }
        if (kind == "serviceResp") {
            if (!src.appRealm) {
                appLog("[broker] ignored serviceResp from view window=%d", src.windowId);
                continue;
            }
            handleServiceResponse(env);
            continue;
        }
        if (kind == "serviceEvent") {
            if (!src.appRealm) {
                appLog("[broker] ignored serviceEvent from view window=%d", src.windowId);
                continue;
            }
            handleServiceEvent(env);
            continue;
        }
        if (kind == "serviceDispose") {
            if (!src.appRealm) {
                appLog("[broker] ignored serviceDispose from view window=%d", src.windowId);
                continue;
            }
            handleServiceDispose(env);
            continue;
        }
        if (kind == "webResp") {
            if (!src.appRealm) {
                appLog("[broker] ignored webResp from view window=%d", src.windowId);
                continue;
            }
            handleWebResponseEnvelope(env);
            continue;
        }
        if (kind != "req") {
            appLog("[broker] ignored envelope kind=%s", kind.c_str());
            continue;
        }
        handleBrokerRequest(src, env);
    }

    DWORD now = GetTickCount();
    for (size_t i = 0; i < g.pendingBrokerTasks.size();) {
        if ((LONG)(now - g.pendingBrokerTasks[i].due) >= 0) {
            PendingBrokerTask task = g.pendingBrokerTasks[i];
            g.pendingBrokerTasks.erase(g.pendingBrokerTasks.begin() + (long)i);
            Json result = Json::makeObject();
            result.set("slept", Json::makeNumber(task.ms));
            respondBrokerOk(task.appRealm, task.windowId, task.id, result);
        } else {
            ++i;
        }
    }

    for (size_t i = 0; i < g.pendingServiceCalls.size();) {
        PendingServiceCall& call = g.pendingServiceCalls[i];
        if (call.deadline != 0 && (LONG)(now - call.deadline) >= 0) {
            PendingServiceCall copy = call;
            g.pendingServiceCalls.erase(g.pendingServiceCalls.begin() + (long)i);
            respondBrokerErr(copy.appRealm, copy.windowId, copy.viewId, "E_TIMEOUT",
                             "service call timed out: " + copy.service + "." + copy.method);
            sendServiceCancelToApp(copy.callId, "timeout");
        } else {
            ++i;
        }
    }

    for (size_t i = 0; i < g.windows.size(); ++i) {
        AppWindow* w = g.windows[i];
        if (w && w->closingPending && (LONG)(now - w->closeDeadline) >= 0) {
            appLog("[window] closing timeout id=%d window=%d; closing anyway",
                   w->closeRequestId, w->id);
            w->closingPending = false;
            if (w->hwnd)
                DestroyWindow(w->hwnd);
        }
    }

    pumpFsOps();
    pollFsWatchers(now);
    pumpServiceEvents();
    checkWebRouteTimeouts();
    advanceQuitState();
}

static void pumpApp(void)
{
    pumpSecondInstance();
    pumpWindowShows();
    pumpHostBroker();
    agbMemMapProbe();
    agbMemHeapProbe();
    agbMallocTraceProbe();
    agbHeapTrimProbe();
    agbMemStatsProbe();
    if (!g.appEngine) {
        return;
    }

    /* Drain host -> app events, pump JS, then flush app -> view messages. */
    for (int round = 0; round < 2; ++round) {
        while (!g.appEvents.empty()) {
            AppEvent ev = g.appEvents.front();

            g.appEvents.pop_front();
            evalInApp(ev.fn, ev.arg);
        }

        antb_pump(g.appEngine);

        char* pending = antb_take_pending_error(g.appEngine);

        if (pending) {
            appLog("[app] pending error: %s", pending);
            antb_free(pending);
        }
    }

    while (!g.viewOutbox.empty()) {
        std::string env = g.viewOutbox.front();

        g.viewOutbox.pop_front();
        pushEvalToView(env);
    }

    if (!g.latestSample.empty()) {
        std::string sample = g.latestSample;

        g.latestSample.clear();
        pushEvalToView(sample);
    }

    /* Legacy Electron-style apps keep their historical 1.5s auto-exit safety
     * net; new-style apps go through the explicit M6a quit state machine. */
    if (!g.newStyle && !g.quitting && g.lastWindowClosedTick &&
        GetTickCount() - g.lastWindowClosedTick > 1500) {
        bool anyAlive = false;
        for (size_t i = 0; i < g.windows.size(); ++i) {
            if (g.windows[i] && g.windows[i]->hwnd) {
                anyAlive = true;
                break;
            }
        }
        if (!anyAlive) {
            appLog("all windows closed and app did not quit; exiting");
            g.quitting = true;
            g.quitPosted = true;
            PostQuitMessage(0);
        }
    }
}

/* ------------------------------------------------------------------------- */
/* startup                                                                   */
/* ------------------------------------------------------------------------- */

static bool readPackageMeta(void)
{
    std::string raw;

    if (!readFileWide(utf8ToWide(joinPath(g.appDir, "package.json")), &raw))
        return false;

    std::string s;

    if (jsonString(raw, "main", &s) && !s.empty())
        g.mainPath = joinPath(g.appDir, s);
    else
        g.mainPath = joinPath(g.appDir, "main.js");

    if (jsonString(raw, "version", &s) && !s.empty())
        g.version = s;

    if (jsonString(raw, "name", &s) && !s.empty())
        g.name = s;

    return true;
}

extern "C" void agave_init_napi_forwarders(void);

static bool startAppRealm(void)
{
    agave_init_napi_forwarders();

    void* anchor = &g;
    g.appEngine = antb_engine_create(&anchor);

    if (!g.appEngine) {
        appLog("antb_engine_create failed");
        return false;
    }

    appLog("antb_engine_create ok");

    std::string config = "{\"appDir\":";
    appendJsonEscaped(&config, normalizeSlashes(g.appDir));
    config += ",\"mainPath\":";
    appendJsonEscaped(&config, normalizeSlashes(g.mainPath));
    config += ",\"runtimeDir\":";
    appendJsonEscaped(&config, normalizeSlashes(g.runtimeDir));
    config += ",\"version\":";
    appendJsonEscaped(&config, g.version);
    config += ",\"name\":";
    appendJsonEscaped(&config, g.name);
    config += ",\"newStyle\":";
    config += g.newStyle ? "true" : "false";
    config += ",\"appId\":";
    appendJsonEscaped(&config, g.manifest.id);
    config += "}";

    AntbValue* global = antb_global(g.appEngine);
    appLog("antb_global=%p", (void*)global);

    if (!global) {
        appLog("antb_global failed");
        return false;
    }

    AntbValue* native = antb_make_object(g.appEngine);
    appLog("native object=%p", (void*)native);
    antb_define_method(g.appEngine, native, "call", nativeCall, NULL);
    appLog("native method defined");
    antb_set_prop(g.appEngine, global, "__agaveAppNative", native);
    antb_value_release(native);
    appLog("native installed");

    AntbValue* cfg = antb_make_string(g.appEngine, config.c_str());
    antb_set_prop(g.appEngine, global, "__agaveAppConfig", cfg);
    antb_value_release(cfg);
    antb_value_release(global);
    appLog("config installed: %s", config.c_str());

    if (g.newStyle) {
        std::string hostPath = joinPath(g.runtimeDir, "host\\host.js");
        std::string hostJs;
        if (!readFileAnsi(hostPath, &hostJs) || hostJs.empty()) {
            appLog("runtime host/host.js missing: %s", hostPath.c_str());
            return false;
        }
        AntbValue* appGlobal = antb_global(g.appEngine);
        if (!appGlobal)
            return false;
        std::string hostCfg = makeHostConfigJson("app", 0, g.manifest.capabilities);
        AntbValue* hcfg = antb_make_string(g.appEngine, hostCfg.c_str());
        antb_set_prop(g.appEngine, appGlobal, "__agaveHostConfig", hcfg);
        antb_value_release(hcfg);
        antb_value_release(appGlobal);

        antb_set_filename(g.appEngine, normalizeSlashes(hostPath).c_str());
        char* herr = NULL;
        AntbValue* hr = antb_eval_script(g.appEngine, hostJs.data(), (int)hostJs.size(), &herr);
        if (!hr) {
            appLog("app host runtime failed: %s", herr ? herr : "unknown error");
            if (herr)
                antb_free(herr);
            return false;
        }
        antb_value_release(hr);
        appLog("app host runtime installed");
    }

    std::string bootstrapPath = joinPath(g.runtimeDir, "bootstrap.js");
    std::string source;

    if (!readFileAnsi(bootstrapPath, &source) || source.empty()) {
        appLog("runtime bootstrap.js missing: %s", bootstrapPath.c_str());
        return false;
    }

    antb_set_filename(g.appEngine, normalizeSlashes(bootstrapPath).c_str());

    char* err = NULL;
    AntbValue* r = antb_eval_script(g.appEngine, source.data(), (int)source.size(), &err);

    if (!r) {
        appLog("app bootstrap failed: %s", err ? err : "unknown error");

        std::string msg = std::string("App main failed to start:\n") +
                          (err ? err : "unknown error") + "\n\n" + g.mainPath;
        MessageBoxW(NULL, utf8ToWide(msg).c_str(), L"Agave App", MB_ICONERROR | MB_OK);

        if (err)
            antb_free(err);
        return false;
    }

    antb_value_release(r);
    appLog("app realm started: %s", g.mainPath.c_str());
    return true;
}

static std::string getExeDir()
{
    wchar_t path[MAX_PATH];
    DWORD n = GetModuleFileNameW(NULL, path, MAX_PATH);

    if (n == 0 || n >= MAX_PATH)
        return ".";

    std::wstring w(path, n);
    size_t slash = w.find_last_of(L"\\/");

    if (slash != std::wstring::npos)
        w.resize(slash);

    return wideToUtf8(w);
}

static std::string resolveFullPath(const std::wstring& in)
{
    wchar_t buf[MAX_PATH * 4];
    DWORD n = GetFullPathNameW(in.c_str(), MAX_PATH * 4, buf, NULL);

    if (n == 0 || n >= MAX_PATH * 4)
        return wideToUtf8(in);

    std::wstring w(buf, n);

    while (w.size() > 3 && (w.back() == L'\\' || w.back() == L'/'))
        w.pop_back();

    return wideToUtf8(w);
}

static bool hasPackageJson(const std::string& dir)
{
    std::string raw;
    return readFileWide(utf8ToWide(joinPath(dir, "package.json")), &raw);
}

static bool pathExists(const std::string& dir, const char* name, bool wantDir)
{
    std::wstring path = utf8ToWide(name ? joinPath(dir, name) : dir);
    DWORD attr = GetFileAttributesW(path.c_str());

    if (attr == INVALID_FILE_ATTRIBUTES)
        return false;

    return wantDir ? (attr & FILE_ATTRIBUTE_DIRECTORY) != 0
                   : (attr & FILE_ATTRIBUTE_DIRECTORY) == 0;
}

/* App-mode assets live in <exeDir>\agave\ (organized dist) or directly next
 * to the exe (build trees / flat layouts). If the agave\ directory exists it
 * is authoritative: stale flat files must not mask a broken deployment. */
static std::string findResourceDir()
{
    std::string organized = joinPath(g.exeDir, "agave");

    if (pathExists(organized, NULL, true))
        return organized;

    return g.exeDir;
}

static bool checkRequiredRuntime(const std::string& resourceDir)
{
    static const char* required[] = {
        "prelude.js",
        "polyfills.js",
        "app_runtime\\bootstrap.js",
        "app_runtime\\electron.js",
        "app_runtime\\view_bridge.js",
        "app_runtime\\host\\host.js"
    };
    bool ok = true;

    for (size_t i = 0; i < sizeof(required) / sizeof(required[0]); ++i) {
        if (!pathExists(resourceDir, required[i], false)) {
            appLog("FATAL: missing required app runtime resource: %s",
                   joinPath(resourceDir, required[i]).c_str());
            ok = false;
        }
    }

    return ok;
}

/* No-arg startup: look for the app in the conventional relative locations,
 * first next to agave_app.exe (works for double-click / shortcuts with any
 * working directory), then relative to the current directory. */
static bool hasAppDescriptor(const std::string& dir)
{
    return hasPackageJson(dir) || GetFileAttributesW(utf8ToWide(joinPath(dir, "app.manifest.json")).c_str()) != INVALID_FILE_ATTRIBUTES;
}

static std::string findDefaultAppDir()
{
    static const char* candidates[] = { "resources\\app", "resource\\app", "app" };

    for (size_t i = 0; i < sizeof(candidates) / sizeof(candidates[0]); ++i) {
        std::string dir = joinPath(g.exeDir, candidates[i]);

        if (hasAppDescriptor(dir))
            return resolveFullPath(utf8ToWide(dir));
    }

    for (size_t i = 0; i < sizeof(candidates) / sizeof(candidates[0]); ++i) {
        std::string dir = resolveFullPath(utf8ToWide(candidates[i]));

        if (hasAppDescriptor(dir))
            return dir;
    }

    return std::string();
}

static void initHostLogFile()
{
    if (g.newStyle) {
        g.logPath = joinPath(appPathFor("logs"), "host.log");
    } else {
        wchar_t tempDir[MAX_PATH];
        DWORD n = GetTempPathW(MAX_PATH, tempDir);
        if (n > 0 && n < MAX_PATH)
            g.logPath = wideToUtf8(std::wstring(tempDir, n) + L"agave_app.log");
        else
            g.logPath = joinPath(g.exeDir, "agave_app.log");
    }

    g_logFile = _wfopen(utf8ToWide(g.logPath).c_str(), L"a");
    if (!g_logFile)
        g_logFile = fopen(g.logPath.c_str(), "a");
    if (!g_logFile)
        OutputDebugStringA("agave_app: log open failed\n");

    if (g_logFile && !g_earlyLogBuffer.empty()) {
        fputs(g_earlyLogBuffer.c_str(), g_logFile);
        fflush(g_logFile);
        g_earlyLogBuffer.clear();
    }
}

int WINAPI WinMain(HINSTANCE instance, HINSTANCE previous, LPSTR commandLine, int show)
{
    (void)previous;
    (void)commandLine;
    (void)show;

    g.instance = instance;
    g.uiThreadId = GetCurrentThreadId();
    g.exeDir = getExeDir();
    g.resourceDir = findResourceDir();
    g.runtimeDir = joinPath(g.resourceDir, "app_runtime");
    g.systemDpi = 96;

    /* Parse the app directory and host switches from the wide command line
     * (UTF-8 safe) before any logging, so --console captures startup lines. */
    int argc = 0;
    LPWSTR* argv = CommandLineToArgvW(GetCommandLineW(), &argc);
    bool wantDebugConsole = false;

    if (argv && argc > 1) {
        for (int i = 1; i < argc; ++i) {
            std::string arg = wideToUtf8(argv[i]);
            if (arg == "--console") {
                wantDebugConsole = true;
                continue;
            }
            if (g.appDir.empty() && argv[i][0] != L'-') {
                g.appDir = resolveFullPath(argv[i]);
                continue;
            }
            if (!arg.empty())
                g.launchArgs.push_back(arg);
        }
    }

    if (argv)
        LocalFree(argv);

    if (wantDebugConsole)
        setupDebugConsole();

    agbMallocTraceInstall();

    appLog("=== agave_app start (pid %lu) ===", (unsigned long)GetCurrentProcessId());
    appLog("resourceDir=%s", g.resourceDir.c_str());

    /* Keep libagave's bootstrap loader pointed at the resolved resource dir
     * (it defaults to the exe directory, which is wrong for the agave\ layout). */
    SetEnvironmentVariableW(L"AGB_PRELUDE",
                            utf8ToWide(joinPath(g.resourceDir, "prelude.js")).c_str());
    SetEnvironmentVariableW(L"AGB_POLYFILLS",
                            utf8ToWide(joinPath(g.resourceDir, "polyfills.js")).c_str());

    enableDpiAwareness();
    g.systemDpi = systemDpi();

    CoInitializeEx(NULL, COINIT_APARTMENTTHREADED | COINIT_DISABLE_OLE1DDE);

    GdiplusStartupInput gdipInput;
    g.gdiplusStarted = (GdiplusStartup(&g.gdiplusToken, &gdipInput, NULL) == Ok);

    if (g.appDir.empty()) {
        g.appDir = findDefaultAppDir();

        if (!g.appDir.empty())
            appLog("no appDir argument; using default appDir=%s", g.appDir.c_str());
    }

    if (g.appDir.empty()) {
        MessageBoxW(NULL,
                    L"Usage: agave_app.exe [appDir]\n\n"
                    L"No appDir argument was given and no app was found at:\n"
                    L"  .\\resource\\app\n  .\\resources\\app\n  .\\app",
                    L"Agave App", MB_ICONERROR | MB_OK);
        return 1;
    }

    g.hostTestApi = getenv("AGAVE_HOST_TEST_API") != NULL &&
                     getenv("AGAVE_HOST_TEST_API")[0] != 0;

    {
        std::string manifestErr;
        apphost::ManifestResult mr = apphost::discoverHostManifest(g.appDir, &g.manifest, &manifestErr);
        if (mr == apphost::ManifestError) {
            std::string msg = "Invalid app manifest in:\n" + g.appDir + "\n\n" + manifestErr;
            appLog("FATAL manifest: %s", msg.c_str());
            fprintf(stderr, "agave_app: %s\n", msg.c_str());
            fflush(stderr);
            if (!getenv("AGAVE_APP_NO_DIALOG"))
                MessageBoxW(NULL, utf8ToWide(msg).c_str(), L"Agave App - manifest", MB_ICONERROR | MB_OK);
            return 1;
        }
        if (mr == apphost::ManifestNewStyle) {
            g.newStyle = true;
            g.version = g.manifest.version;
            g.name = g.manifest.name;
            g.mainPath = g.manifest.main.empty() ? "" : joinPath(g.appDir, g.manifest.main);
            appLog("manifest style=native id=%s name=%s version=%s api=%d main=%s window=%s",
                   g.manifest.id.c_str(), g.manifest.name.c_str(), g.manifest.version.c_str(),
                   g.manifest.apiVersion, g.mainPath.empty() ? "(none)" : g.mainPath.c_str(),
                   g.manifest.hasWindow ? g.manifest.windowEntry.c_str() : "(none)");

            std::string pathsErr;
            if (!prepareAppPaths(&pathsErr)) {
                std::string msg = "Cannot prepare app-private paths in:\n" + g.appDir + "\n\n" + pathsErr;
                appLog("FATAL paths: %s", msg.c_str());
                fprintf(stderr, "agave_app: %s\n", msg.c_str());
                fflush(stderr);
                if (!getenv("AGAVE_APP_NO_DIALOG"))
                    MessageBoxW(NULL, utf8ToWide(msg).c_str(), L"Agave App - paths", MB_ICONERROR | MB_OK);
                return 1;
            }
            initHostLogFile();
            appLog("=== app host log %s ===", g.logPath.c_str());
            if (g.manifest.hasWeb) {
                const char* backend = getenv("AGB_VIEW_BACKEND");
                if (backend && backend[0] && _stricmp(backend, "local") != 0) {
                    std::string msg = std::string("manifest web.root requires the local view backend (AGB_VIEW_BACKEND=") +
                                      backend + ")";
                    appLog("FATAL web backend: %s", msg.c_str());
                    fprintf(stderr, "agave_app: %s\n", msg.c_str());
                    fflush(stderr);
                    if (!getenv("AGAVE_APP_NO_DIALOG"))
                        MessageBoxW(NULL, utf8ToWide(msg).c_str(), L"Agave App - web", MB_ICONERROR | MB_OK);
                    if (g_logFile) { fclose(g_logFile); g_logFile = NULL; }
                    CoUninitialize();
                    return 1;
                }
                std::string webDir = joinPath(g.appDir, g.manifest.webRoot);
                DWORD webAttr = GetFileAttributesW(utf8ToWide(webDir).c_str());
                if (webAttr == INVALID_FILE_ATTRIBUTES ||
                    !(webAttr & FILE_ATTRIBUTE_DIRECTORY) ||
                    (webAttr & FILE_ATTRIBUTE_REPARSE_POINT)) {
                    std::string msg = "manifest web.root is not a real directory:\n" + webDir;
                    appLog("FATAL web root: %s", msg.c_str());
                    fprintf(stderr, "agave_app: %s\n", msg.c_str());
                    fflush(stderr);
                    if (!getenv("AGAVE_APP_NO_DIALOG"))
                        MessageBoxW(NULL, utf8ToWide(msg).c_str(), L"Agave App - web", MB_ICONERROR | MB_OK);
                    if (g_logFile) { fclose(g_logFile); g_logFile = NULL; }
                    CoUninitialize();
                    return 1;
                }
                if (!agave_webview_register_origin(kVirtualOrigin, onVirtualOriginRequest, NULL)) {
                    std::string msg = std::string("cannot register virtual origin ") + kVirtualOrigin;
                    appLog("FATAL web origin: %s", msg.c_str());
                    fprintf(stderr, "agave_app: %s\n", msg.c_str());
                    fflush(stderr);
                    if (!getenv("AGAVE_APP_NO_DIALOG"))
                        MessageBoxW(NULL, utf8ToWide(msg).c_str(), L"Agave App - web", MB_ICONERROR | MB_OK);
                    if (g_logFile) { fclose(g_logFile); g_logFile = NULL; }
                    CoUninitialize();
                    return 1;
                }
                g.webEnabled = true;
                g.webRootDir = webDir;
                g.webOrigin = kVirtualOrigin;
                appLog("web origin=%s root=%s", g.webOrigin.c_str(), g.webRootDir.c_str());
            }
            if (!setupSingleInstance()) {
                appLog("second instance forwarded arguments; exiting");
                cleanupSingleInstance();
                if (g_logFile) {
                    fclose(g_logFile);
                    g_logFile = NULL;
                }
                CoUninitialize();
                return 0;
            }
            {
                std::wstring appId = utf8ToWide(g.manifest.id);
                HRESULT hr = SetCurrentProcessExplicitAppUserModelID(appId.c_str());
                appLog("AppUserModelId=%s hr=0x%08lx", g.manifest.id.c_str(),
                       (unsigned long)hr);
            }
        } else {
            if (!readPackageMeta()) {
                std::string msg = "Cannot read package.json or app.manifest.json in:\n" + g.appDir;
                appLog("%s", msg.c_str());
                if (!getenv("AGAVE_APP_NO_DIALOG"))
                    MessageBoxW(NULL, utf8ToWide(msg).c_str(), L"Agave App", MB_ICONERROR | MB_OK);
                return 1;
            }
            initHostLogFile();
            appLog("manifest style=legacy main=%s version=%s", g.mainPath.c_str(), g.version.c_str());
        }
    }

    if (!checkRequiredRuntime(g.resourceDir)) {
        std::string msg = "Missing required app runtime resources in:\n" + g.resourceDir +
                          "\n\nA complete agave_app distribution needs prelude.js, polyfills.js "
                          "and app_runtime\\{bootstrap,electron,view_bridge,host\\host}.js.";
        appLog("FATAL: %s", msg.c_str());
        MessageBoxW(NULL, utf8ToWide(msg).c_str(), L"Agave App - missing runtime",
                    MB_ICONERROR | MB_OK);
        return 1;
    }

    appLog("appDir=%s main=%s version=%s", g.appDir.c_str(), g.mainPath.c_str(), g.version.c_str());

    WNDCLASSEXW wc;
    memset(&wc, 0, sizeof(wc));
    wc.cbSize = sizeof(wc);
    wc.lpfnWndProc = appWndProc;
    wc.hInstance = instance;
    wc.hCursor = LoadCursorW(NULL, IDC_ARROW);
    wc.hIcon = (HICON)LoadImageW(instance, MAKEINTRESOURCEW(IDI_AGAVE_APP), IMAGE_ICON,
                                 GetSystemMetrics(SM_CXICON), GetSystemMetrics(SM_CYICON),
                                 LR_DEFAULTCOLOR);
    wc.hIconSm = (HICON)LoadImageW(instance, MAKEINTRESOURCEW(IDI_AGAVE_APP), IMAGE_ICON,
                                   GetSystemMetrics(SM_CXSMICON), GetSystemMetrics(SM_CYSMICON),
                                   LR_DEFAULTCOLOR);
    if (!wc.hIcon)
        appLog("app icon resource %d not found", IDI_AGAVE_APP);
    if (!wc.hIconSm)
        wc.hIconSm = wc.hIcon;
    wc.hbrBackground = NULL;
    wc.lpszClassName = L"AgaveAppWindow";

    appLog("registering window class");
    if (!RegisterClassExW(&wc)) {
        appLog("RegisterClassExW failed: %lu", (unsigned long)GetLastError());
        return 1;
    }
    appLog("window class registered");

    if (g.newStyle) {
        if (!g.mainPath.empty()) {
            if (!startAppRealm()) {
                if (g.appEngine) {
                    antb_engine_destroy(g.appEngine);
                    g.appEngine = NULL;
                }
                return 1;
            }
        } else {
            appLog("native app has no main.js (view-only)");
        }

        if (g.manifest.hasWindow) {
            AppWindow* w = createHostWindow(g.manifest.windowEntry, g.manifest.windowTitle,
                                            g.manifest.width, g.manifest.height,
                                            g.manifest.capabilities.raw.dump(), true,
                                            &g.manifest);
            if (!w) {
                appLog("initial native window creation failed");
                if (g.appEngine) {
                    antb_engine_destroy(g.appEngine);
                    g.appEngine = NULL;
                }
                return 1;
            }
        }
    } else {
        if (!startAppRealm()) {
            if (g.appEngine)
                antb_engine_destroy(g.appEngine);
            return 1;
        }
    }

    /* Run app.whenReady().then(...) and createWindow(). */
    pumpApp();

    UINT_PTR timer = SetTimer(NULL, 1, 10, NULL);
    MSG msg;

    while (GetMessageW(&msg, NULL, 0, 0) > 0) {
        if (msg.hwnd == NULL && msg.message == WM_AGAVE_WEB_REQUEST) {
            handleWebOriginRequest((WebOriginRequestData*)msg.lParam);
            continue;
        }
        if (msg.message == WM_TIMER && msg.hwnd == NULL) {
            pumpApp();
            continue;
        }

        TranslateMessage(&msg);
        DispatchMessageW(&msg);
    }

    if (timer)
        KillTimer(NULL, timer);

    appLog("=== message loop ended ===");

    for (size_t i = 0; i < g.windows.size(); ++i) {
        AppWindow* w = g.windows[i];

        if (!w)
            continue;

        if (w->view) {
            agave_webview_destroy(w->view);
            w->view = NULL;
        }

        if (w->hwnd) {
            DestroyWindow(w->hwnd);
            w->hwnd = NULL;
        }

        delete w;
    }

    g.windows.clear();

    if (g.webEnabled) {
        agave_webview_unregister_origin(kVirtualOrigin);
        g.webEnabled = false;
    }
    g.pendingWebRoutes.clear();

    if (g.appEngine) {
        antb_engine_destroy(g.appEngine);
        g.appEngine = NULL;
    }

    if (g.gdiplusStarted)
        GdiplusShutdown(g.gdiplusToken);

    cleanupSingleInstance();

    CoUninitialize();

    if (g_logFile) {
        fclose(g_logFile);
        g_logFile = NULL;
    }

    return 0;
}