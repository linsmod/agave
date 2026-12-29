/*
 * ResourceHandleManagerNet.cpp - timer driven pump for the native backend.
 */

#include "config.h"

#include "ResourceHandleManagerNet.h"
#include <windows.h>
#include <stdio.h>
#include <stdlib.h>
#include "SkipList.h"
#include "HttpCache.h"
#include <vector>

#include "ResourceHandle.h"
#include "ResourceHandleInternal.h"
#include "DeprecatedString.h"
#include "FormData.h"
#include "VirtualOrigin.h"

/* The one diagnostics sink (src/webview/AgbLog.h, header-only). */
#include "../../../../webview/AgbLog.h"

#include <string>

namespace WebCore {

/* set AGB_FONT_LOG=1 to trace the network manager (cache hits, deliveries) */
static bool netLogOn(void)
{
    static bool on = getenv("AGB_FONT_LOG") != 0;
    return on;
}

/* --- data: support -------------------------------------------------------- */

static int base64Value(char c)
{
    if (c >= 'A' && c <= 'Z') return c - 'A';
    if (c >= 'a' && c <= 'z') return c - 'a' + 26;
    if (c >= '0' && c <= '9') return c - '0' + 52;
    if (c == '+') return 62;
    if (c == '/') return 63;
    return -1;
}

static bool base64Decode(const std::string& in, std::string* out)
{
    out->clear();
    out->reserve(in.size() / 4 * 3);

    unsigned bits = 0;
    int have = 0;

    for (size_t i = 0; i < in.size(); ++i) {
        char c = in[i];

        if (c == '=' || c == '\n' || c == '\r' || c == ' ' || c == '\t')
            continue;

        int v = base64Value(c);
        if (v < 0)
            return false;

        bits = (bits << 6) | (unsigned)v;
        have += 6;

        if (have >= 8) {
            have -= 8;
            out->push_back((char)((bits >> have) & 0xFF));
        }
    }

    return true;
}

/* `data:[<mediatype>][;base64],<payload>`. Without a media type the default is
 * `text/plain;charset=US-ASCII`; a non-base64 payload is percent decoded. */
static bool decodeDataUrl(const std::string& url, std::string* mime, std::string* body)
{
    if (url.size() < 5 || strncasecmp(url.c_str(), "data:", 5) != 0)
        return false;

    std::string rest = url.substr(5);
    size_t comma = rest.find(',');

    if (comma == std::string::npos)
        return false;

    std::string header = rest.substr(0, comma);
    std::string payload = rest.substr(comma + 1);

    bool isBase64 = false;
    size_t semi = header.rfind(';');

    if (semi != std::string::npos && header.compare(semi, std::string::npos, ";base64") == 0) {
        isBase64 = true;
        header.erase(semi);
    }

    *mime = header.empty() ? std::string("text/plain;charset=US-ASCII") : header;

    if (isBase64)
        return base64Decode(payload, body);

    /* Percent decoding is octet based; treat '+' as a literal plus (`data:` URLs
     * are not form encoded). */
    for (size_t i = 0; i < payload.size(); ++i) {
        if (payload[i] == '%' && i + 2 < payload.size()) {
            char hex[3] = { payload[i + 1], payload[i + 2], 0 };
            char* end = 0;
            long value = strtol(hex, &end, 16);

            if (end == hex + 2) {
                body->push_back((char)value);
                i += 2;
                continue;
            }
        }
        body->push_back(payload[i]);
    }

    return true;
}

/* --- file:// support ------------------------------------------------------ */

static void percentDecode(std::string* text)
{
    std::string out;
    out.reserve(text->size());

    for (size_t i = 0; i < text->size(); ++i) {
        if ((*text)[i] == '%' && i + 2 < text->size()) {
            char hex[3] = { (*text)[i + 1], (*text)[i + 2], 0 };
            char* end = 0;
            long value = strtol(hex, &end, 16);

            if (end == hex + 2) {
                out.push_back((char)value);
                i += 2;
                continue;
            }
        }

        out.push_back((*text)[i]);
    }

    text->swap(out);
}

static std::string mimeForLocalFile(const std::string& path)
{
    size_t dot = path.rfind('.');
    std::string ext = (dot == std::string::npos) ? std::string() : path.substr(dot + 1);

    /* lowercase */
    for (size_t i = 0; i < ext.size(); ++i)
        ext[i] = (char)tolower((unsigned char)ext[i]);

    if (ext == "html" || ext == "htm")   return "text/html";
    if (ext == "js" || ext == "mjs")     return "application/javascript";
    if (ext == "css")                    return "text/css";
    if (ext == "json")                   return "application/json";
    if (ext == "png")                    return "image/png";
    if (ext == "jpg" || ext == "jpeg")   return "image/jpeg";
    if (ext == "gif")                    return "image/gif";
    if (ext == "webp")                   return "image/webp";
    if (ext == "svg")                    return "image/svg+xml";
    if (ext == "ico")                    return "image/x-icon";
    if (ext == "bmp")                    return "image/bmp";
    if (ext == "txt")                    return "text/plain";
    if (ext == "xml")                    return "text/xml";
    if (ext == "pdf")                    return "application/pdf";
    if (ext == "wasm")                   return "application/wasm";
    if (ext == "ttf")                    return "font/ttf";
    if (ext == "otf")                    return "font/otf";
    if (ext == "woff")                   return "font/woff";
    if (ext == "woff2")                  return "font/woff2";
    if (ext == "mp3")                    return "audio/mpeg";
    if (ext == "wav")                    return "audio/wav";
    if (ext == "ogg")                    return "audio/ogg";
    if (ext == "mp4")                    return "video/mp4";
    if (ext == "webm")                   return "video/webm";

    return "application/octet-stream";
}

/* Converts a file: URL to a local path (percent decoded, query/fragment
 * stripped). "file:///E:/x/y.html" -> "E:/x/y.html",
 * "file://server/share/x" -> "//server/share/x" (UNC). */
static bool localPathForFileUrl(const char* url, std::string* out)
{
    if (!url || !out || strncasecmp(url, "file:", 5) != 0)
        return false;

    const char* rest = url + 5;

    if (!strncmp(rest, "//", 2))
        rest += 2;
    else
        return false;                    /* malformed: file:/x or file:x */

    std::string path(rest);

    size_t cut = path.find_first_of("?#");
    if (cut != std::string::npos)
        path.resize(cut);

    percentDecode(&path);

    if (path.empty())
        return false;

    if (path[0] == '/' && path.size() > 2 && isalpha((unsigned char)path[1]) && path[2] == ':')
        path.erase(0, 1);                /* "/E:/..." -> "E:/..." */

    *out = path;
    return true;
}

static bool readWholeFile(const std::string& path, std::string* body)
{
    FILE* file = fopen(path.c_str(), "rb");

    if (!file)
        return false;

    fseek(file, 0, SEEK_END);
    long size = ftell(file);
    fseek(file, 0, SEEK_SET);

    if (size < 0) {
        fclose(file);
        return false;
    }

    body->resize((size_t)size);

    size_t got = size ? fread(&(*body)[0], 1, (size_t)size, file) : 0;
    fclose(file);

    if (got != (size_t)size) {
        body->clear();
        return false;
    }

    return true;
}

ResourceHandleManager* ResourceHandleManager::sharedInstance()
{
    static ResourceHandleManager* manager = 0;
    if (!manager)
        manager = new ResourceHandleManager();
    return manager;
}

ResourceHandleManager::ResourceHandleManager()
    : m_session(Net::Session::create())
    , m_downloadTimer(this, &ResourceHandleManager::downloadTimerCallback)
{
}

ResourceHandleManager::~ResourceHandleManager()
{
    m_downloadTimer.stop();
    if (m_session) {
        m_session->shutdown();
        delete m_session;
        m_session = 0;
    }
}

void ResourceHandleManager::ensureDownloadTimerArmed()
{
    /* isActive() is true while the timer sits in the ready-to-fire set too
     * (collected but not fired yet); that does not mean it will fire again,
     * so check the heap membership instead. */
    if (!m_downloadTimer.isScheduled())
        m_downloadTimer.startRepeating(0.01);
}

void ResourceHandleManager::add(ResourceHandle* job)
{
    ResourceHandleInternal* d = job->getInternal();

    if (netLogOn())
        fprintf(stderr, "[netmgr] add url=%s\n", d ? d->m_request.url().url().ascii() : "(null d)");

    if (!m_session || !d) {
        job->cancel();
        return;
    }

    /* Virtual app origins: give the registered handler (main document,
     * subresources, fetch/XHR and sync XHR all funnel through the manager)
     * a chance before any network state is touched. */
    {
        Net::Request vreq;
        DeprecatedString u = d->m_request.url().url();
        vreq.url = std::string(u.ascii());
        vreq.method = std::string(d->m_request.httpMethod().utf8().data());
        if (vreq.method.empty())
            vreq.method = "GET";
        const HTTPHeaderMap& headers = d->m_request.httpHeaderFields();
        HTTPHeaderMap::const_iterator hit = headers.begin();
        for (; hit != headers.end(); ++hit) {
            vreq.headers.push_back(std::make_pair(std::string(hit->first.utf8().data()),
                                                  std::string(hit->second.utf8().data())));
        }
        if (FormData* form = d->m_request.httpBody()) {
            Vector<char> flat;
            form->flatten(flat);
            if (!flat.isEmpty())
                vreq.body.assign(flat.data(), (size_t)flat.size());
        }

        VirtualOriginResponse vresp;
        std::string vbody;
        unsigned long long vid = 0;
        int vrc = dispatchVirtualOrigin(vreq, &vresp, &vbody, &vid);
        if (vrc == 1) {
            if (netLogOn())
                fprintf(stderr, "[netmgr] virtual origin sync status=%d bytes=%u url=%s\n",
                        vresp.status, (unsigned)vbody.size(), vreq.url.c_str());
            Net::HttpCache::Entry entry;
            entry.response.status = vresp.status;
            entry.response.statusText = vresp.statusText;
            entry.response.headers = vresp.headers;
            entry.body.swap(vbody);

            job->ref();
            CachedDelivery delivery;
            delivery.handle = job;
            delivery.entry = entry;
            m_cached.push_back(delivery);
            ensureDownloadTimerArmed();
            return;
        }
        if (vrc == 2) {
            if (netLogOn())
                fprintf(stderr, "[netmgr] virtual origin pending id=%llu url=%s\n",
                        vid, vreq.url.c_str());
            d->m_originId = vid;
            job->ref();
            VirtualPending pending;
            pending.handle = job;
            pending.originId = vid;
            m_virtualPending.push_back(pending);
            ensureDownloadTimerArmed();
            return;
        }
    }

    /* Blocklist: drop the request before it reaches the network. The failure is
     * reported from the timer so the caller sees it asynchronously, like a real
     * network error. */
    {
        DeprecatedString urlText = d->m_request.url().url();

        if (Net::isSkippedResource(std::string(urlText.ascii()))) {
            if (netLogOn())
                fprintf(stderr, "[netmgr] skipped by list\n");
            job->ref();
            m_skipped.append(job);

            ensureDownloadTimerArmed();
            return;
        }
    }

    /* data: URLs carry their body in the URL — decode locally and deliver it
     * through the same asynchronous path as a cache hit. Before this they fell
     * through to WinHTTP, which cannot handle the scheme, so `background:
     * url(data:…)` and `<img src="data:…">` never painted (hist-lessons R85). */
    {
        DeprecatedString urlText = d->m_request.url().url();
        std::string mime;
        std::string body;

        if (decodeDataUrl(std::string(urlText.ascii()), &mime, &body)) {
            if (netLogOn())
                fprintf(stderr, "[netmgr] data url mime=%s bytes=%u\n", mime.c_str(), (unsigned)body.size());

            Net::HttpCache::Entry entry;
            entry.response.status = 200;
            entry.response.statusText = "OK";
            entry.response.headers.push_back(std::make_pair(std::string("Content-Type"), mime));
            entry.body.swap(body);

            job->ref();

            CachedDelivery delivery;
            delivery.handle = job;
            delivery.entry = entry;
            m_cached.push_back(delivery);

            ensureDownloadTimerArmed();
            return;
        }
    }

    /* file:// never reaches the network backend: serve it from disk through the
     * same asynchronous path the cache hits use (timer delivered, so the loader
     * keeps its async contract). */
    {
        DeprecatedString urlText = d->m_request.url().url();
        std::string path;

        if (localPathForFileUrl(urlText.ascii(), &path)) {
            if (netLogOn())
                fprintf(stderr, "[netmgr] local file path\n");
            Net::HttpCache::Entry entry;
            std::string body;
            bool ok = readWholeFile(path, &body);

            entry.response.status = ok ? 200 : 404;
            entry.response.statusText = ok ? "OK" : "Not Found";
            entry.response.headers.push_back(std::make_pair(std::string("Content-Type"),
                                                            mimeForLocalFile(path)));
            entry.body.swap(body);

            job->ref();

            CachedDelivery delivery;
            delivery.handle = job;
            delivery.entry = entry;
            m_cached.push_back(delivery);

            ensureDownloadTimerArmed();
            return;
        }
    }

    {
        Net::Request req;

        {
            DeprecatedString u = d->m_request.url().url();
            req.url = std::string(u.ascii());
        }
        req.method = std::string(d->m_request.httpMethod().utf8().data());
        if (req.method.empty())
            req.method = "GET";
        req.timeoutMs = Net::netDefaultTimeoutMs();
        /* The loader needs to see every 3xx so FrameLoader::willSendRequest()
         * runs and the shell can update the address bar. WinHTTP only follows
         * the chain when this stays true. */
        req.followRedirects = false;

        const HTTPHeaderMap& headers = d->m_request.httpHeaderFields();
        HTTPHeaderMap::const_iterator it = headers.begin();
        for (; it != headers.end(); ++it)
            req.headers.push_back(std::make_pair(std::string(it->first.utf8().data()),
                                                 std::string(it->second.utf8().data())));

        /* Cache first: a repeated load of a big module graph would otherwise be
         * hundreds of round trips again. The hit is delivered from the timer so
         * the loader still sees an asynchronous response. */
        {
            Net::HttpCache::Entry cached;

            if (Net::HttpCache::instance().lookup(req, &cached)) {
                agbLog(AGB_LOG_CACHE, "http hit status=%d body=%u url=%s",
                       cached.response.status, (unsigned)cached.body.size(), req.url.c_str());
                CachedDelivery delivery;

                delivery.handle = job;
                delivery.entry = cached;
                m_cached.push_back(delivery);

                job->ref();

                ensureDownloadTimerArmed();
                return;
            }
        }

        if (netLogOn())
            fprintf(stderr, "[netmgr] session start url=%s\n", req.url.c_str());

        agbLog(AGB_LOG_CACHE, "http miss url=%s", req.url.c_str());

        d->m_requestId = m_session->start(req, d);
        if (d->m_requestId == 0) {
            /* report asynchronously to match the loader contract */
            Net::Error err;
            err.code = -1;
            err.text = "could not start request";
            d->onError(err);
            return;
        }
    }

    ensureDownloadTimerArmed();
}

void ResourceHandleManager::cancel(ResourceHandle* job)
{
    ResourceHandleInternal* d = job->getInternal();

    if (!d)
        return;

    d->m_cancelled = true;

    /* Drop a pending virtual-origin request and release the manager's
     * reference. The id is cleared first so a destructor invoked by deref()
     * re-entering cancel() does not take the same entry twice. */
    if (d->m_originId) {
        unsigned long long id = d->m_originId;
        d->m_originId = 0;
        cancelVirtualOriginRequest(id);
        for (size_t i = 0; i < m_virtualPending.size(); ++i) {
            if (m_virtualPending[i].originId == id) {
                ResourceHandle* h = m_virtualPending[i].handle;
                m_virtualPending.erase(m_virtualPending.begin() + (long)i);
                if (h)
                    h->deref();
                break;
            }
        }
    }

    if (m_session && d->m_requestId)
        m_session->cancel(d->m_requestId);

}

/* A 3xx arrived. The handle already called FrameLoader::willSendRequest() and
 * its request() now points at the redirect target; drop the old transfer (its
 * queued data/complete events lose their client and are skipped by the session)
 * and run the normal path again for the new URL. */
void ResourceHandleManager::redirect(ResourceHandle* job)
{
    ResourceHandleInternal* d = job->getInternal();

    if (!d || d->m_cancelled)
        return;

    if (m_session && d->m_requestId) {
        m_session->cancel(d->m_requestId);
        d->m_requestId = 0;
    }

    add(job);
}

void ResourceHandleManager::startSyncJob(ResourceHandle* job)
{
    add(job);
}

void ResourceHandleManager::addCacheLoading(ResourceHandle* job)
{
    /* no disk cache integration yet: fall through to a normal load */
    add(job);
}

void ResourceHandleManager::releaseAllResourceJobs()
{
    ResourceHandleManager* manager = sharedInstance();
    manager->m_downloadTimer.stop();

    /* every live handle cancels itself; force the session to drop what is left */
    if (manager->m_session)
        manager->m_session->shutdown();
    while (!manager->m_virtualPending.empty()) {
        VirtualPending pending = manager->m_virtualPending.back();
        manager->m_virtualPending.pop_back();
        cancelVirtualOriginRequest(pending.originId);
        if (pending.handle)
            pending.handle->deref();
    }
}

void ResourceHandleManager::pump()
{
    if (m_session)
        m_session->pump();
}

void ResourceHandleManager::downloadTimerCallback(Timer<ResourceHandleManager>*)
{
    LARGE_INTEGER freq, t0, t1;
    QueryPerformanceFrequency(&freq);
    QueryPerformanceCounter(&t0);
    if (netLogOn())
        fprintf(stderr, "[netmgr] tick cached=%u skipped=%u pending=%d\n",
                (unsigned)m_cached.size(), (unsigned)m_skipped.size(), m_session ? m_session->pending() : -1);
    /* Cached responses are delivered first, like completed network jobs. */
    if (!m_cached.empty()) {
        std::vector<CachedDelivery> hits;

        hits.swap(m_cached);

        for (size_t i = 0; i < hits.size(); ++i) {
            ResourceHandleInternal* d = hits[i].handle->getInternal();

            if (d && !d->m_cancelled) {
                d->onResponse(hits[i].entry.response);

                if (!hits[i].entry.body.empty())
                    d->onData(hits[i].entry.body.data(), (unsigned int)hits[i].entry.body.size());

                d->onComplete();
            }

            hits[i].handle->deref();
        }
    }

    /* Asynchronous virtual-origin answers completed by the host. */
    if (!m_virtualPending.empty()) {
        for (size_t i = 0; i < m_virtualPending.size();) {
            VirtualPending pending = m_virtualPending[i];
            VirtualOriginResponse vresp;
            if (!takeVirtualOriginResponse(pending.originId, &vresp)) {
                ++i;
                continue;
            }
            m_virtualPending.erase(m_virtualPending.begin() + (long)i);
            ResourceHandleInternal* d = pending.handle ? pending.handle->getInternal() : 0;
            if (d) {
                if (d->m_originId == pending.originId)
                    d->m_originId = 0;
                if (!d->m_cancelled) {
                    Net::Response nr;
                    nr.status = vresp.status;
                    nr.statusText = vresp.statusText;
                    nr.headers = vresp.headers;
                    d->onResponse(nr);
                    if (!vresp.body.empty())
                        d->onData(vresp.body.data(), (unsigned int)vresp.body.size());
                    d->onComplete();
                }
            }
            if (pending.handle)
                pending.handle->deref();
        }
    }

    /* Fail blocklisted requests first, then pump the real session. */
    if (!m_skipped.isEmpty()) {
        Vector<ResourceHandle*> failed;

        failed.swap(m_skipped);

        for (unsigned i = 0; i < failed.size(); ++i) {
            ResourceHandleInternal* d = failed[i]->getInternal();

            if (d) {
                Net::Error error;

                error.code = -2;
                error.text = "skipped by skipres.txt";
                d->onError(error);
            }
            failed[i]->deref();
        }
    }

    pump();
    QueryPerformanceCounter(&t1);
    if (getenv("AGB_PERF_LOG")) {
        double ms = (double)(t1.QuadPart - t0.QuadPart) * 1000.0 / (double)freq.QuadPart;
        if (ms > 100.0)
            fprintf(stderr, "[perf] net.pump %.0fms pending=%d\n", ms, m_session ? m_session->pending() : -1);
    }

    /* Stop the repeating timer only when there is really nothing left to do.
     * New work can arrive *while this callback runs*: delivering a document
     * finishes the load, which runs layout, which requests fonts and other
     * sub-resources. Those land in m_cached/m_skipped after the swap above,
     * so stopping the timer here would strand them with no pump left to
     * deliver them and the resource would stay pending forever (a font stuck
     * in "loading" forever is what that looked like). */
    if ((!m_session || m_session->pending() == 0) && m_cached.empty() &&
        m_skipped.isEmpty() && m_virtualPending.empty())
        m_downloadTimer.stop();
}

} /* namespace WebCore */
