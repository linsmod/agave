#include "app_manifest.h"

#include <windows.h>

#include <cctype>
#include <cstdio>
#include <cstring>

namespace apphost {

namespace {

std::wstring utf8ToWideLocal(const std::string& s)
{
    if (s.empty())
        return std::wstring();
    int n = MultiByteToWideChar(CP_UTF8, 0, s.data(), (int)s.size(), NULL, 0);
    if (n <= 0)
        return std::wstring();
    std::wstring out((size_t)n, L'\0');
    MultiByteToWideChar(CP_UTF8, 0, s.data(), (int)s.size(), &out[0], n);
    return out;
}

bool readUtf8File(const std::string& path, std::string* out)
{
    std::wstring wide = utf8ToWideLocal(path);
    if (wide.empty())
        return false;
    HANDLE f = CreateFileW(wide.c_str(), GENERIC_READ,
                           FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE,
                           NULL, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, NULL);
    if (f == INVALID_HANDLE_VALUE)
        return false;
    LARGE_INTEGER size;
    if (!GetFileSizeEx(f, &size) || size.QuadPart < 0 || size.QuadPart > 16 * 1024 * 1024) {
        CloseHandle(f);
        return false;
    }
    std::string data;
    data.resize((size_t)size.QuadPart);
    size_t got = 0;
    while (got < data.size()) {
        DWORD chunk = 0;
        DWORD want = (DWORD)((data.size() - got) > 65536 ? 65536 : (data.size() - got));
        if (!ReadFile(f, &data[got], want, &chunk, NULL) || chunk == 0)
            break;
        got += chunk;
    }
    CloseHandle(f);
    data.resize(got);
    if (data.size() >= 3 && (unsigned char)data[0] == 0xEF &&
        (unsigned char)data[1] == 0xBB && (unsigned char)data[2] == 0xBF) {
        data.erase(0, 3);
    }
    *out = data;
    return true;
}

bool fileExistsAt(const std::string& path)
{
    std::wstring wide = utf8ToWideLocal(path);
    if (wide.empty())
        return false;
    DWORD attr = GetFileAttributesW(wide.c_str());
    return attr != INVALID_FILE_ATTRIBUTES && !(attr & FILE_ATTRIBUTE_DIRECTORY);
}

bool fail(std::string* error, const std::string& msg)
{
    if (error)
        *error = msg;
    return false;
}

bool parseCapabilitySet(const Json& caps, CapabilitySet* out, std::string* error)
{
    if (!caps.isObject())
        return fail(error, "capabilities must be an object");
    out->raw = Json::makeObject();
    for (size_t i = 0; i < caps.props.size(); ++i) {
        const std::string& service = caps.props[i].first;
        const Json& v = caps.props[i].second;
        if (v.isBool()) {
            out->raw.set(service, Json::makeBool(v.boolean));
            continue;
        }
        if (v.isArray()) {
            Json arr = Json::makeArray();
            for (size_t k = 0; k < v.items.size(); ++k) {
                if (!v.items[k].isString() || v.items[k].string.empty())
                    return fail(error, "capabilities." + service + " entries must be non-empty strings");
                arr.push(Json::makeString(v.items[k].string));
            }
            out->raw.set(service, arr);
            continue;
        }
        return fail(error, "capabilities." + service + " must be a boolean or an array of method names");
    }
    return true;
}

bool validateManifestObject(const Json& root, HostManifest* out, std::string* error)
{
    if (!root.isObject())
        return fail(error, "manifest root must be a JSON object");

    const Json* id = root.find("id");
    if (!id || !id->isString() || id->string.empty())
        return fail(error, "id is required and must be a non-empty string");
    if (id->string.find('/') != std::string::npos ||
        id->string.find('\\') != std::string::npos ||
        id->string == "." || id->string == "..") {
        return fail(error, "id must not contain path separators");
    }
    out->id = id->string;

    if (const Json* api = root.find("apiVersion")) {
        if (!api->isNumber() || api->number != (double)(int)api->number)
            return fail(error, "apiVersion must be an integer");
        int v = (int)api->number;
        if (v < 1)
            return fail(error, "apiVersion must be >= 1");
        if (v > 1) {
            char buf[96];
            snprintf(buf, sizeof(buf), "unsupported apiVersion %d (this host supports 1)", v);
            return fail(error, buf);
        }
        out->apiVersion = v;
    } else {
        out->apiVersion = 1;
    }

    if (const Json* name = root.find("name")) {
        if (!name->isString())
            return fail(error, "name must be a string");
        out->name = name->string;
    }
    if (const Json* version = root.find("version")) {
        if (!version->isString())
            return fail(error, "version must be a string");
        out->version = version->string;
    }
    if (out->name.empty())
        out->name = out->id;
    if (out->version.empty())
        out->version = "0.0.0";

    if (const Json* single = root.find("singleInstance")) {
        if (!single->isBool())
            return fail(error, "singleInstance must be a boolean");
        out->singleInstance = single->boolean;
    }

    if (const Json* qt = root.find("quitTimeoutMs")) {
        if (!qt->isNumber() || qt->number != (double)(int)qt->number)
            return fail(error, "quitTimeoutMs must be an integer");
        int v = (int)qt->number;
        if (v < 1 || v > 60000)
            return fail(error, "quitTimeoutMs must be in 1..60000");
        out->quitTimeoutMs = v;
    }

    if (const Json* main = root.find("main")) {
        if (!main->isString())
            return fail(error, "main must be a relative path string");
        if (!main->string.empty()) {
            std::string norm;
            std::string why;
            if (!normalizeRelativeEntry(main->string, &norm, &why))
                return fail(error, "main: " + why);
            out->main = norm;
        }
    }

    if (const Json* web = root.find("web")) {
        if (!web->isObject())
            return fail(error, "web must be an object");
        const Json* rootDir = web->find("root");
        if (!rootDir || !rootDir->isString() || rootDir->string.empty())
            return fail(error, "web.root is required and must be a relative directory path");
        std::string normRoot;
        std::string why;
        if (!normalizeRelativeEntry(rootDir->string, &normRoot, &why))
            return fail(error, "web.root: " + why);
        out->webRoot = normRoot;
        out->hasWeb = true;
    }

    if (const Json* window = root.find("window")) {
        if (!window->isObject())
            return fail(error, "window must be an object");
        const Json* entry = window->find("entry");
        if (!entry || !entry->isString() || entry->string.empty())
            return fail(error, "window.entry is required and must be a relative path");
        std::string norm;
        std::string why;
        if (!normalizeRelativeEntry(entry->string, &norm, &why))
            return fail(error, "window.entry: " + why);
        if (out->hasWeb) {
            std::string lowEntry = norm;
            std::string lowRoot = out->webRoot;
            for (size_t i = 0; i < lowEntry.size(); ++i)
                lowEntry[i] = (char)tolower((unsigned char)lowEntry[i]);
            for (size_t i = 0; i < lowRoot.size(); ++i)
                lowRoot[i] = (char)tolower((unsigned char)lowRoot[i]);
            if (lowEntry.size() <= lowRoot.size() + 1 ||
                lowEntry.compare(0, lowRoot.size(), lowRoot) != 0 ||
                lowEntry[lowRoot.size()] != '/')
                return fail(error, "window.entry must be inside web.root when web is configured");
        }
        out->windowEntry = norm;
        out->hasWindow = true;

        if (const Json* title = window->find("title")) {
            if (!title->isString())
                return fail(error, "window.title must be a string");
            out->windowTitle = title->string;
        }
        if (out->windowTitle.empty())
            out->windowTitle = out->name;

        if (const Json* size = window->find("size")) {
            if (!size->isArray() || size->items.size() != 2 ||
                !size->items[0].isNumber() || !size->items[1].isNumber())
                return fail(error, "window.size must be [width, height]");
            int w = (int)size->items[0].number;
            int h = (int)size->items[1].number;
            if (w < 100 || h < 100)
                return fail(error, "window.size width and height must be >= 100");
            out->width = w;
            out->height = h;
        }
        if (const Json* minSize = window->find("minSize")) {
            if (!minSize->isArray() || minSize->items.size() != 2 ||
                !minSize->items[0].isNumber() || !minSize->items[1].isNumber())
                return fail(error, "window.minSize must be [width, height]");
            int w = (int)minSize->items[0].number;
            int h = (int)minSize->items[1].number;
            if (w < 100 || h < 100 || minSize->items[0].number != (double)w ||
                minSize->items[1].number != (double)h)
                return fail(error, "window.minSize width and height must be integers >= 100");
            out->minWidth = w;
            out->minHeight = h;
        }
        if (const Json* icon = window->find("icon")) {
            if (!icon->isString())
                return fail(error, "window.icon must be a relative path string");
            std::string normIcon;
            std::string iwhy;
            if (!normalizeRelativeEntry(icon->string, &normIcon, &iwhy))
                return fail(error, "window.icon: " + iwhy);
            std::string low = normIcon;
            for (size_t i = 0; i < low.size(); ++i)
                low[i] = (char)tolower((unsigned char)low[i]);
            if (low.size() < 4 ||
                (low.compare(low.size() - 4, 4, ".png") != 0 &&
                 low.compare(low.size() - 4, 4, ".ico") != 0))
                return fail(error, "window.icon must be a .png or .ico file");
            out->windowIcon = normIcon;
        }
        if (const Json* bg = window->find("backgroundColor")) {
            if (!bg->isString() || bg->string.size() != 7 || bg->string[0] != '#')
                return fail(error, "window.backgroundColor must be #RRGGBB");
            for (size_t i = 1; i < bg->string.size(); ++i) {
                char c = bg->string[i];
                bool hex = (c >= '0' && c <= '9') || (c >= 'a' && c <= 'f') ||
                           (c >= 'A' && c <= 'F');
                if (!hex)
                    return fail(error, "window.backgroundColor must be #RRGGBB");
            }
            out->windowBackground = bg->string;
        }
        if (const Json* frame = window->find("frame")) {
            if (!frame->isString() ||
                (frame->string != "custom" && frame->string != "system"))
                return fail(error, "window.frame must be \"custom\" or \"system\"");
            out->windowFrame = frame->string == "system" ? WindowFrameSystem
                                                         : WindowFrameCustom;
        }
        struct WindowBoolField {
            const char* name;
            bool* target;
        };
        WindowBoolField boolFields[] = {
            {"resizable", &out->windowResizable},
            {"minimizable", &out->windowMinimizable},
            {"maximizable", &out->windowMaximizable},
            {"closable", &out->windowClosable},
        };
        for (size_t i = 0; i < sizeof(boolFields) / sizeof(boolFields[0]); ++i) {
            if (const Json* v = window->find(boolFields[i].name)) {
                if (!v->isBool())
                    return fail(error, std::string("window.") + boolFields[i].name +
                                            " must be a boolean");
                *boolFields[i].target = v->boolean;
            }
        }
    }

    if (out->main.empty() && !out->hasWindow)
        return fail(error, "manifest must define main or window.entry");

    if (const Json* caps = root.find("capabilities")) {
        if (!parseCapabilitySet(*caps, &out->capabilities, error))
            return false;
    } else {
        out->capabilities = CapabilitySet();
        out->capabilities.raw = Json::makeObject();
    }

    return true;
}

} // namespace

bool normalizeRelativeEntry(const std::string& input, std::string* out,
                            std::string* error)
{
    std::string s = input;
    for (size_t i = 0; i < s.size(); ++i) {
        if (s[i] == '\\')
            s[i] = '/';
    }
    if (s.empty())
        return fail(error, "path is empty");
    if (s[0] == '/')
        return fail(error, "absolute path is not allowed");
    if (s.size() >= 2 && s[1] == ':' && ((s[0] >= 'A' && s[0] <= 'Z') || (s[0] >= 'a' && s[0] <= 'z')))
        return fail(error, "drive path is not allowed");

    std::string norm;
    size_t start = 0;
    while (start <= s.size()) {
        size_t slash = s.find('/', start);
        std::string seg = slash == std::string::npos ? s.substr(start) : s.substr(start, slash - start);
        if (seg.empty()) {
            if (slash == std::string::npos)
                break;
            start = slash + 1;
            continue;
        }
        if (seg == "." || seg == "..")
            return fail(error, "path escape ('..' / '.') is not allowed");
        if (!norm.empty())
            norm.push_back('/');
        norm += seg;
        if (slash == std::string::npos)
            break;
        start = slash + 1;
    }
    if (norm.empty())
        return fail(error, "path is empty");
    *out = norm;
    return true;
}

bool CapabilitySet::allows(const std::string& module, const std::string& method) const
{
    const Json* v = raw.find(module);
    if (!v)
        return false;
    if (v->isBool())
        return v->boolean;
    if (v->isArray()) {
        for (size_t i = 0; i < v->items.size(); ++i) {
            if (v->items[i].isString() && v->items[i].string == method)
                return true;
        }
    }
    return false;
}

bool CapabilitySet::isSubsetOf(const CapabilitySet& parent, std::string* why) const
{
    for (size_t i = 0; i < raw.props.size(); ++i) {
        const std::string& service = raw.props[i].first;
        const Json& childVal = raw.props[i].second;
        const Json* parentVal = parent.raw.find(service);
        if (!parentVal) {
            if (why)
                *why = "capability '" + service + "' is not declared by the app manifest";
            return false;
        }
        bool parentAll = parentVal->isBool() && parentVal->boolean;
        if (childVal.isBool()) {
            if (childVal.boolean && !parentAll) {
                if (why)
                    *why = "capability '" + service + "' cannot be widened to true";
                return false;
            }
            continue;
        }
        if (childVal.isArray()) {
            if (parentAll)
                continue;
            if (!parentVal->isArray()) {
                if (why)
                    *why = "capability '" + service + "' is not allowed";
                return false;
            }
            for (size_t k = 0; k < childVal.items.size(); ++k) {
                bool found = false;
                for (size_t p = 0; p < parentVal->items.size(); ++p) {
                    if (parentVal->items[p].isString() &&
                        parentVal->items[p].string == childVal.items[k].string) {
                        found = true;
                        break;
                    }
                }
                if (!found) {
                    if (why)
                        *why = "capability '" + service + "." + childVal.items[k].string +
                               "' is not declared by the app manifest";
                    return false;
                }
            }
            continue;
        }
        if (why)
            *why = "capability '" + service + "' has an invalid shape";
        return false;
    }
    return true;
}

ManifestResult discoverHostManifest(const std::string& appDir,
                                    HostManifest* out,
                                    std::string* error)
{
    *out = HostManifest();
    std::string manifestPath = appDir + "/app.manifest.json";
    if (fileExistsAt(manifestPath)) {
        std::string raw;
        if (!readUtf8File(manifestPath, &raw))
            { fail(error, "cannot read app.manifest.json"); return ManifestError; }
        Json root;
        std::string perr;
        if (!parseJson(raw, &root, &perr))
            { fail(error, "app.manifest.json: " + perr); return ManifestError; }
        if (!validateManifestObject(root, out, error))
            { *error = "app.manifest.json: " + *error; return ManifestError; }
        return ManifestNewStyle;
    }

    std::string pkgPath = appDir + "/package.json";
    if (!fileExistsAt(pkgPath))
        return ManifestLegacy;
    std::string raw;
    if (!readUtf8File(pkgPath, &raw))
        return ManifestLegacy;
    Json root;
    std::string perr;
    if (!parseJson(raw, &root, &perr) || !root.isObject())
        return ManifestLegacy;
    const Json* appHost = root.find("appHost");
    if (!appHost)
        return ManifestLegacy;
    if (!appHost->isObject()) {
        fail(error, "package.json#appHost must be an object");
        return ManifestError;
    }
    HostManifest m;
    if (!validateManifestObject(*appHost, &m, error)) {
        *error = "package.json#appHost: " + *error;
        return ManifestError;
    }
    if (const Json* pkgName = root.find("name")) {
        if (pkgName->isString() && pkgName->string.size() &&
            (!appHost->find("name")))
            m.name = pkgName->string;
    }
    if (const Json* pkgVersion = root.find("version")) {
        if (pkgVersion->isString() && pkgVersion->string.size() &&
            (!appHost->find("version")))
            m.version = pkgVersion->string;
    }
    if (m.name.empty())
        m.name = m.id;
    *out = m;
    return ManifestNewStyle;
}

} // namespace apphost