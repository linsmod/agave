/*
 * VirtualOrigin.cpp - virtual web origin registry and async completion queue.
 */

#include "config.h"

#include "VirtualOrigin.h"

#include <algorithm>
#include <cctype>
#include <cstdio>
#include <map>
#include <mutex>
#include <set>
#include <vector>

namespace WebCore {

namespace {

struct Registration {
    std::string origin;
    VirtualOriginHandler handler;
    void* user;
};

std::mutex& registryMutex()
{
    static std::mutex m;
    return m;
}

std::vector<Registration>& registrations()
{
    static std::vector<Registration> r;
    return r;
}

std::mutex& pendingMutex()
{
    static std::mutex m;
    return m;
}

std::set<unsigned long long>& pendingIds()
{
    static std::set<unsigned long long> s;
    return s;
}

std::map<unsigned long long, VirtualOriginResponse>& completedResponses()
{
    static std::map<unsigned long long, VirtualOriginResponse> m;
    return m;
}

unsigned long long nextRequestId()
{
    static unsigned long long counter = 0;
    /* Caller holds pendingMutex. */
    ++counter;
    if (counter == 0)
        counter = 1;
    return counter;
}

std::string toLowerAscii(const std::string& s)
{
    std::string out = s;
    for (size_t i = 0; i < out.size(); ++i)
        out[i] = (char)std::tolower((unsigned char)out[i]);
    return out;
}

bool isInvalidDomainHost(const std::string& host)
{
    const char* suffix = ".invalid";
    const size_t n = 8;
    return host.size() > n && host.compare(host.size() - n, n, suffix) == 0;
}

bool splitOrigin(const std::string& input, std::string* scheme, std::string* host,
                 int* port)
{
    size_t sep = input.find("://");
    if (sep == std::string::npos || sep == 0)
        return false;
    *scheme = toLowerAscii(input.substr(0, sep));
    std::string rest = input.substr(sep + 3);
    if (rest.empty() || rest.find('/') != std::string::npos ||
        rest.find('?') != std::string::npos || rest.find('#') != std::string::npos ||
        rest.find('@') != std::string::npos)
        return false;

    *port = 0;
    std::string h = rest;
    size_t colon = rest.rfind(':');
    if (colon != std::string::npos) {
        if (rest.find(':') != colon)
            return false; /* IPv6 literals are not accepted for virtual origins. */
        h = rest.substr(0, colon);
        std::string p = rest.substr(colon + 1);
        if (p.empty())
            return false;
        int value = 0;
        for (size_t i = 0; i < p.size(); ++i) {
            if (!std::isdigit((unsigned char)p[i]))
                return false;
            value = value * 10 + (p[i] - '0');
            if (value > 65535)
                return false;
        }
        if (value <= 0)
            return false;
        *port = value;
    }
    if (h.empty())
        return false;
    *host = toLowerAscii(h);
    return true;
}

std::string formatOrigin(const std::string& scheme, const std::string& host, int port)
{
    std::string out = scheme + "://" + host;
    int defaultPort = scheme == "https" ? 443 : (scheme == "http" ? 80 : 0);
    if (port > 0 && port != defaultPort) {
        char buf[16];
        snprintf(buf, sizeof(buf), ":%d", port);
        out += buf;
    }
    return out;
}

void fillDefaultResponseHeaders(VirtualOriginResponse* vresp)
{
    if (!vresp)
        return;
    if (vresp->status <= 0)
        vresp->status = 500;
    if (vresp->status == 204 || vresp->status == 304)
        return;
    bool hasLength = false, hasType = false;
    for (size_t i = 0; i < vresp->headers.size(); ++i) {
        std::string name = toLowerAscii(vresp->headers[i].first);
        if (name == "content-length")
            hasLength = true;
        else if (name == "content-type")
            hasType = true;
    }
    if (!hasLength) {
        char buf[32];
        snprintf(buf, sizeof(buf), "%u", (unsigned)vresp->body.size());
        vresp->headers.push_back(std::make_pair(std::string("Content-Length"), std::string(buf)));
    }
    if (!hasType)
        vresp->headers.push_back(std::make_pair(std::string("Content-Type"),
                                               std::string("application/octet-stream")));
}

} /* namespace */

bool normalizeVirtualOrigin(const std::string& input, std::string* out)
{
    std::string scheme, host;
    int port = 0;
    if (!splitOrigin(input, &scheme, &host, &port))
        return false;
    if (scheme != "https" || !isInvalidDomainHost(host))
        return false;
    if (out)
        *out = formatOrigin(scheme, host, port);
    return true;
}

std::string originOfUrl(const std::string& url)
{
    size_t sep = url.find("://");
    if (sep == std::string::npos || sep == 0)
        return std::string();
    size_t end = url.find_first_of("/?#", sep + 3);
    std::string authority = end == std::string::npos ? url.substr(sep + 3)
                                                     : url.substr(sep + 3, end - sep - 3);
    std::string scheme, host;
    int port = 0;
    if (!splitOrigin(url.substr(0, sep + 3) + authority, &scheme, &host, &port))
        return std::string();
    return formatOrigin(scheme, host, port);
}

bool registerVirtualOrigin(const std::string& origin,
                           VirtualOriginHandler handler, void* user)
{
    std::string norm;
    if (!handler || !normalizeVirtualOrigin(origin, &norm))
        return false;
    std::lock_guard<std::mutex> lock(registryMutex());
    std::vector<Registration>& regs = registrations();
    for (size_t i = 0; i < regs.size(); ++i) {
        if (regs[i].origin == norm)
            return false;
    }
    Registration r;
    r.origin = norm;
    r.handler = handler;
    r.user = user;
    regs.push_back(r);
    return true;
}

bool unregisterVirtualOrigin(const std::string& origin)
{
    std::string norm;
    if (!normalizeVirtualOrigin(origin, &norm))
        return false;
    std::lock_guard<std::mutex> lock(registryMutex());
    std::vector<Registration>& regs = registrations();
    for (size_t i = 0; i < regs.size(); ++i) {
        if (regs[i].origin == norm) {
            regs.erase(regs.begin() + (long)i);
            return true;
        }
    }
    return false;
}

int dispatchVirtualOrigin(const Net::Request& request,
                          VirtualOriginResponse* response, std::string* body,
                          unsigned long long* requestId)
{
    if (requestId)
        *requestId = 0;
    std::string origin = originOfUrl(request.url);
    if (origin.empty())
        return 0;

    VirtualOriginHandler handler = 0;
    void* user = 0;
    {
        std::lock_guard<std::mutex> lock(registryMutex());
        std::vector<Registration>& regs = registrations();
        for (size_t i = 0; i < regs.size(); ++i) {
            if (regs[i].origin == origin) {
                handler = regs[i].handler;
                user = regs[i].user;
                break;
            }
        }
    }
    if (!handler)
        return 0;

    unsigned long long id = 0;
    {
        std::lock_guard<std::mutex> lock(pendingMutex());
        id = nextRequestId();
        pendingIds().insert(id);
    }

    VirtualOriginRequest vreq;
    vreq.id = id;
    vreq.method = request.method.empty() ? std::string("GET") : request.method;
    vreq.url = request.url;
    vreq.headers = request.headers;
    vreq.body = request.body;

    VirtualOriginResponse vresp;
    int rc = handler(&vreq, &vresp, user);

    if (rc == 2) {
        if (requestId)
            *requestId = id;
        else {
            std::lock_guard<std::mutex> lock(pendingMutex());
            pendingIds().erase(id);
        }
        return 2;
    }

    {
        std::lock_guard<std::mutex> lock(pendingMutex());
        pendingIds().erase(id);
    }
    if (rc != 1)
        return 0;

    fillDefaultResponseHeaders(&vresp);
    if (response)
        *response = vresp;
    if (body)
        body->swap(vresp.body);
    return 1;
}

bool completeVirtualOrigin(unsigned long long requestId,
                           const VirtualOriginResponse& response)
{
    if (!requestId)
        return false;
    std::lock_guard<std::mutex> lock(pendingMutex());
    std::set<unsigned long long>& pending = pendingIds();
    std::set<unsigned long long>::iterator it = pending.find(requestId);
    if (it == pending.end())
        return false;
    pending.erase(it);
    VirtualOriginResponse copy = response;
    fillDefaultResponseHeaders(&copy);
    completedResponses()[requestId] = copy;
    return true;
}

bool takeVirtualOriginResponse(unsigned long long requestId,
                               VirtualOriginResponse* response)
{
    if (!requestId || !response)
        return false;
    std::lock_guard<std::mutex> lock(pendingMutex());
    std::map<unsigned long long, VirtualOriginResponse>& done = completedResponses();
    std::map<unsigned long long, VirtualOriginResponse>::iterator it = done.find(requestId);
    if (it == done.end())
        return false;
    *response = it->second;
    done.erase(it);
    return true;
}

void cancelVirtualOriginRequest(unsigned long long requestId)
{
    if (!requestId)
        return;
    std::lock_guard<std::mutex> lock(pendingMutex());
    pendingIds().erase(requestId);
    completedResponses().erase(requestId);
}

} /* namespace WebCore */