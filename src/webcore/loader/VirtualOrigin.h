/*
 * VirtualOrigin.h - process-wide virtual web origin interception.
 *
 * A host can register a handler for a synthetic https origin (e.g.
 * https://appassets.agave.invalid). Every resource request whose URL has that
 * origin is offered to the handler on the engine thread before any network
 * request is created. The handler may decline (fall through to the network),
 * answer synchronously, or answer asynchronously through
 * completeVirtualOrigin().
 */

#ifndef VirtualOrigin_h
#define VirtualOrigin_h

#include "NetworkTypes.h"
#include <string>

namespace WebCore {

struct VirtualOriginRequest {
    unsigned long long id;
    std::string method;
    std::string url;
    Net::HeaderList headers;
    std::string body;
};

struct VirtualOriginResponse {
    int status;
    std::string statusText;
    Net::HeaderList headers;
    std::string body;

    VirtualOriginResponse() : status(0) {}
};

/* Return 0 = not handled (network path), 1 = sync response filled, 2 = async. */
typedef int (*VirtualOriginHandler)(const VirtualOriginRequest* request,
                                    VirtualOriginResponse* syncResponse,
                                    void* user);

/* Register/unregister an origin handler. `origin` is scheme://host[:port].
 * Only https origins whose host ends in ".invalid" are accepted. Returns false
 * on invalid origin, duplicate registration or invalid handler. */
bool registerVirtualOrigin(const std::string& origin,
                           VirtualOriginHandler handler, void* user);
bool unregisterVirtualOrigin(const std::string& origin);

/* Look up the handler for request.url and dispatch it. On return 1 response/
 * body hold the synchronous answer; on return 2 *requestId identifies the
 * pending request (use takeVirtualOriginResponse/cancelVirtualOriginRequest);
 * on return 0 the request is not for a virtual origin and should continue to
 * the normal network stack. */
int dispatchVirtualOrigin(const Net::Request& request,
                          VirtualOriginResponse* response, std::string* body,
                          unsigned long long* requestId);

/* Called from any thread to submit an asynchronous response for a pending
 * request id. Returns false when the request was cancelled/unknown. */
bool completeVirtualOrigin(unsigned long long requestId,
                           const VirtualOriginResponse& response);

/* Engine-thread poll for a completed asynchronous response. Returns false when
 * no response is ready yet. */
bool takeVirtualOriginResponse(unsigned long long requestId,
                               VirtualOriginResponse* response);

/* Drops a pending or completed request (cancellation / teardown). */
void cancelVirtualOriginRequest(unsigned long long requestId);

/* Origin helpers shared with the public C API bridge. */
bool normalizeVirtualOrigin(const std::string& input, std::string* out);
std::string originOfUrl(const std::string& url);

} /* namespace WebCore */

#endif /* VirtualOrigin_h */