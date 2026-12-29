/*
 * AgaveWebViewOrigin.cpp - C ABI bridge for virtual app origins.
 *
 * The registry and async completion queue live in VirtualOrigin (engine side,
 * built without the control API so both local and future backends can use it).
 */

#include "agave_webview.h"
#include "VirtualOrigin.h"

#include <map>
#include <mutex>
#include <string>
#include <vector>

using WebCore::VirtualOriginRequest;
using WebCore::VirtualOriginResponse;

namespace {

struct OriginBridge {
    AgaveOriginRequestHandler handler;
    void* user;
};

std::mutex& bridgeMutex()
{
    static std::mutex m;
    return m;
}

std::map<std::string, OriginBridge*>& bridges()
{
    static std::map<std::string, OriginBridge*> m;
    return m;
}

const unsigned long long kMaxOriginResponseBytes = 64ull * 1024ull * 1024ull;

int originTrampoline(const VirtualOriginRequest* in, VirtualOriginResponse* out,
                     void* user)
{
    OriginBridge* bridge = (OriginBridge*)user;
    if (!bridge || !bridge->handler || !in || !out)
        return 0;

    std::vector<AgaveOriginHeader> headers;
    headers.reserve(in->headers.size());
    for (size_t i = 0; i < in->headers.size(); ++i) {
        AgaveOriginHeader h;
        h.name = in->headers[i].first.c_str();
        h.value = in->headers[i].second.c_str();
        headers.push_back(h);
    }

    AgaveOriginRequest req;
    req.id = in->id;
    req.method = in->method.c_str();
    req.url = in->url.c_str();
    req.headers = headers.empty() ? NULL : &headers[0];
    req.header_count = (int)headers.size();
    req.body = in->body.empty() ? NULL
                                : reinterpret_cast<const unsigned char*>(in->body.data());
    req.body_length = (unsigned long long)in->body.size();

    AgaveOriginResponse sync;
    sync.status = 0;
    sync.status_text = NULL;
    sync.headers = NULL;
    sync.header_count = 0;
    sync.body = NULL;
    sync.body_length = 0;

    int rc = bridge->handler(&req, &sync, bridge->user);
    if (rc != 1)
        return rc;
    if (sync.status <= 0)
        sync.status = 500;
    if (sync.header_count < 0 || sync.header_count > 512)
        return 0;
    if (sync.body_length > kMaxOriginResponseBytes)
        return 0;

    out->status = sync.status;
    out->statusText = sync.status_text ? std::string(sync.status_text) : std::string();
    out->headers.clear();
    for (int i = 0; i < sync.header_count; ++i) {
        if (!sync.headers)
            break;
        std::string name = sync.headers[i].name ? sync.headers[i].name : "";
        std::string value = sync.headers[i].value ? sync.headers[i].value : "";
        out->headers.push_back(std::make_pair(name, value));
    }
    out->body.clear();
    if (sync.body && sync.body_length)
        out->body.assign(reinterpret_cast<const char*>(sync.body),
                         (size_t)sync.body_length);
    return 1;
}

} /* namespace */

extern "C" {

AGW_API int agave_webview_register_origin(const char* origin,
                                          AgaveOriginRequestHandler handler,
                                          void* user)
{
    if (!origin || !handler)
        return 0;
    std::string norm;
    if (!WebCore::normalizeVirtualOrigin(origin, &norm))
        return 0;

    OriginBridge* bridge = new OriginBridge();
    bridge->handler = handler;
    bridge->user = user;

    {
        std::lock_guard<std::mutex> lock(bridgeMutex());
        if (bridges().find(norm) != bridges().end()) {
            delete bridge;
            return 0;
        }
    }
    if (!WebCore::registerVirtualOrigin(norm, &originTrampoline, bridge)) {
        delete bridge;
        return 0;
    }
    {
        std::lock_guard<std::mutex> lock(bridgeMutex());
        bridges()[norm] = bridge;
    }
    return 1;
}

AGW_API void agave_webview_unregister_origin(const char* origin)
{
    if (!origin)
        return;
    std::string norm;
    if (!WebCore::normalizeVirtualOrigin(origin, &norm))
        return;
    OriginBridge* bridge = NULL;
    {
        std::lock_guard<std::mutex> lock(bridgeMutex());
        std::map<std::string, OriginBridge*>::iterator it = bridges().find(norm);
        if (it != bridges().end()) {
            bridge = it->second;
            bridges().erase(it);
        }
    }
    WebCore::unregisterVirtualOrigin(norm);
    delete bridge;
}

AGW_API int agave_webview_complete_origin(unsigned long long request_id,
                                          const AgaveOriginResponse* response)
{
    if (!request_id || !response)
        return 0;
    if (response->header_count < 0 || response->header_count > 512)
        return 0;
    if (response->body_length > kMaxOriginResponseBytes)
        return 0;

    VirtualOriginResponse out;
    out.status = response->status > 0 ? response->status : 500;
    out.statusText = response->status_text ? std::string(response->status_text)
                                           : std::string();
    if (response->headers) {
        for (int i = 0; i < response->header_count; ++i) {
            std::string name = response->headers[i].name ? response->headers[i].name : "";
            std::string value = response->headers[i].value ? response->headers[i].value : "";
            out.headers.push_back(std::make_pair(name, value));
        }
    }
    if (response->body && response->body_length)
        out.body.assign(reinterpret_cast<const char*>(response->body),
                        (size_t)response->body_length);
    return WebCore::completeVirtualOrigin(request_id, out) ? 1 : 0;
}

} /* extern "C" */