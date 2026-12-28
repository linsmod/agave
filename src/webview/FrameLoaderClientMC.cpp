
#include "config.h"
#include "macross.h"

#include "Frame.h"
#include "FrameView.h"
#include "FrameTree.h"
#include "FrameLoader.h"
#include "CString.h"
#include "FrameLoaderClientMC.h"
#include "../webcore/platform/network/native/NetLog.h"
#include "AgbLog.h"

#if ENABLE(ANTJS)
#include "AntRuntime.h"
#endif
#include "PlatformString.h"
#include "ResourceRequest.h"
#include "ResourceError.h"
#include "DocumentLoader.h"
#include "HTMLFrameElement.h"
#include "HTMLGenericFormElement.h"
#include "HTMLInputElement.h"
#include "HTMLFrameOwnerElement.h"
#include "HTMLNames.h"
#include "MediaTemplate.h"
#include "MIMETypeRegistry.h"
#include "ResourceResponse.h"
#include "Page.h"
#include "ChromeClientMC.h"
#include "ProgressTracker.h"
#include "HistoryItem.h"
#include "LocalizedStrings.h"
#include <wtf/RefPtr.h>
#include "HTTPParsers.h"
#include "Settings.h"
#include "Debug.h"
#include "MIMETypePS.h"
#include "SchemeExtension.h"
#if PLATFORM(UNIX)
#include <sys/utsname.h>
#endif

#include "WebCallback.h"
#include "DownloadManager.h"
#include "ResourceHandle.h"
#include "WebEngine.h"
#include "WebView.h"

using namespace MaCross;

namespace WebCore {

/* True when this client belongs to the page's main frame. The Ant JS window is
 * one object per engine, so only the main frame may deliver window events. */
static bool isMainFrameClient(Frame* frame)
{
    return frame && frame->page() && frame->page()->mainFrame() == frame;
}

/* [nav] lines: navigation decisions the browser makes on its own (link clicks,
 * location changes, form submits, history moves, redirects, popups). The type
 * comes from NavigationAction, so a log reader can tell a page script from a
 * user click without guessing from the URL. */
static const char* navTypeName(NavigationType type)
{
    switch (type) {
    case NavigationTypeLinkClicked:     return "link";
    case NavigationTypeFormSubmitted:   return "form";
    case NavigationTypeBackForward:     return "back-forward";
    case NavigationTypeReload:          return "reload";
    case NavigationTypeFormResubmitted: return "form-resubmitted";
    case NavigationTypeOther:           break;
    }

    return "other";
}

static const char* navFrameName(Frame* frame)
{
    return isMainFrameClient(frame) ? "main" : "sub";
}

FrameLoaderClientMC::FrameLoaderClientMC()
    : m_frame(0)
    , m_firstData(false)
{
}

FrameLoaderClientMC::~FrameLoaderClientMC()
{
}

void FrameLoaderClientMC::frameLoaderDestroyed()
{
    m_frame = 0;
    delete this;
}

bool FrameLoaderClientMC::hasWebView() const
{
    return true;
}

bool FrameLoaderClientMC::hasFrameView() const
{
    return true;
}

void FrameLoaderClientMC::dispatchDidReceiveResponse(DocumentLoader* loader, unsigned long identifier, const ResourceResponse& response)
{
    m_response = response;
    m_firstData = true;
    
    if ((!loader->isLoadingSubresources()) && (loader->frame() == m_frame->page()->mainFrame())) {
        if (equalIgnoringCase(loader->request().httpMethod(), "POST"))
            loader->request().setHTTPMethod("GET");
    }

    if (cb_set_status) {
        String status_msg = statusTransferDefaultLabel() + String::fromUTF8(response.url().url().utf8().data());
        cb_set_status(m_frame->view()->containingView(), status_msg.utf8().data());
    }
}

/* A response the server marked as an attachment is a download whatever it
 * contains; anything the engine cannot render is a download too. */
static bool isAttachmentResponse(const ResourceResponse& response)
{
    String header = response.httpHeaderField("Content-Disposition");

    if (header.isEmpty())
        return false;

    CString value = header.utf8();
    const char* s = value.data();
    static const char attachment[] = "attachment";

    while (*s == ' ' || *s == '\t')
        ++s;

    for (unsigned i = 0; attachment[i]; ++i) {
        char c = s[i];

        if (c >= 'A' && c <= 'Z')
            c = (char)(c - 'A' + 'a');

        if (c != attachment[i])
            return false;
    }

    return true;
}

void FrameLoaderClientMC::dispatchDecidePolicyForMIMEType(FramePolicyFunction policyFunction, 
                                                                    const String& MIMEType, const ResourceRequest& request)
{
    if (!policyFunction || !m_frame)
        return;

    PolicyAction policy = PolicyUse;
    DocumentLoader* loader = m_frame->loader()->activeDocumentLoader();
    const ResourceResponse* response = loader ? &loader->response() : 0;
    bool isMedia = MIMETypeRegistry::isSupportedMediaMIMEType(MIMEType)
                || MIMETypeRegistry::isMediaPathExtension(request.url().path());

    /* A top-level navigation to a media resource is not a document load at
     * all: like about:blank, the frame gets a locally generated page - blank
     * plus one <video|audio src=URL> - and the element fetches the media
     * itself, once. The response is dropped here, before any body byte is
     * read, so nothing is downloaded twice. */
    if (isMedia && response && !isAttachmentResponse(*response)) {
        KURL url = request.url();
        bool isAudio = MIMEType.startsWith("audio/", false)
                    || MediaTemplate::urlLooksLikeAudio(url);

        agbLog(AGB_LOG_NAV, "media template replaces the load url=%s type=%s",
               url.url().utf8().data(), MIMEType.isEmpty() ? "(none)" : MIMEType.utf8().data());

        (m_frame->loader()->*policyFunction)(PolicyIgnore);
        MediaTemplate::load(m_frame, url, isAudio);
        return;
    }

    if (response && isAttachmentResponse(*response))
        policy = PolicyDownload;
    else if (!MIMEType.isEmpty() && !canShowMIMEType(MIMEType)
             /* "application/octet-stream" for a .mp4: the extension decides,
              * same as Chrome (the media document takes over below). */
             && !MIMETypeRegistry::isMediaPathExtension(request.url().path()))
        /* An empty MIME type must stay on the display path: the content
         * sniffer decides, and isSupportedNonImageMIMEType() reports false for
         * "" - which would turn an untyped HTML page into a download. */
        policy = PolicyDownload;

    if (policy == PolicyDownload)
        agbLog(AGB_LOG_NAV, "download mime=%s url=%s",
               MIMEType.isEmpty() ? "(none)" : MIMEType.utf8().data(),
               request.url().url().utf8().data());

    (m_frame->loader()->*policyFunction)(policy);
}

void FrameLoaderClientMC::dispatchDecidePolicyForNewWindowAction(FramePolicyFunction policyFunction, const NavigationAction& action,
                                                                     const ResourceRequest& request, const String& frameName)
{
    if (!policyFunction || !m_frame)
        return;

    agbLog(AGB_LOG_NAV, "new-window %s type=%s name=%s url=%s",
              navFrameName(m_frame), navTypeName(action.type()),
              frameName.isEmpty() ? "(none)" : frameName.utf8().data(),
              request.url().url().utf8().data());

    (m_frame->loader()->*policyFunction)(PolicyUse);
}

void FrameLoaderClientMC::dispatchDecidePolicyForNavigationAction(FramePolicyFunction policyFunction, const NavigationAction& action,
                                                                                                   const ResourceRequest& request)
{
    if (!policyFunction || !m_frame)
        return;

    if (m_frame->page() && m_frame == m_frame->page()->mainFrame()) {
        bool allowed;

        if (m_navPolicyChecked) {
            allowed = m_navPolicyAllowed;
            m_navPolicyChecked = false;
        } else {
            int isRedirect = m_redirectPending ? 1 : 0;

            m_redirectPending = false;
            allowed = navigationAllowedByHost(request.url(), isRedirect);
        }

        if (!allowed) {
            (m_frame->loader()->*policyFunction)(PolicyIgnore);
            return;
        }
    }

    agbLog(AGB_LOG_NAV, "request %s type=%s method=%s url=%s",
              navFrameName(m_frame), navTypeName(action.type()),
              request.httpMethod().utf8().data(),
              request.url().url().utf8().data());

    (m_frame->loader()->*policyFunction)(PolicyUse);
}

void FrameLoaderClientMC::dispatchWillSubmitForm(FramePolicyFunction policyFunction, PassRefPtr<FormState> form)
{
    if (!policyFunction || !m_frame)
        return;

    if (form && form->form()) {
        HTMLFormElement* formElement = form->form();
        CString name = formElement->name().utf8();

        if (!name.length())
            name = formElement->id().utf8();

        agbLog(AGB_LOG_NAV, "submit %s form=%s action=%s",
                  navFrameName(m_frame),
                  name.length() ? name.data() : "(unnamed)",
                  formElement->action().utf8().data());
    }

	if (cb_save_submit_form) {
		int passCount = 0;
		Vector<HTMLGenericFormElement*> items = form->form()->formElements;
		for (size_t i = 0; i < items.size(); i++) {
			if (items[i]->isPassWordField())
				passCount++;
		}

		if (1 == passCount) {
			// I think it is a login form. save it
			CString base = m_frame->loader()->baseURL().url().utf8();
			CString target = form->form()->action().utf8();
			CString fname = form->form()->name().utf8();
			if (!fname.length())
				fname = form->form()->id().utf8();

			int itemsCount = 0;
			for (size_t i = 0; i < items.size(); i++) {
				if (items[i]->isPassWordField() || items[i]->isTextField()) {
					itemsCount++;
				}
			}
	
			for (size_t i = 0; i < items.size(); i++) {
				if (items[i]->isPassWordField() || items[i]->isTextField()) {
					String iname = items[i]->name().domString();
					if (iname.isEmpty())
						iname = items[i]->id();

					CString name = iname.utf8();
					CString value = reinterpret_cast<HTMLInputElement*>(items[i])->value().utf8();

					itemsCount--;
					if (!cb_save_submit_form(base.data(), fname.data(), target.data(), name.data(), 
												value.data(), itemsCount == 0 ? TRUE : FALSE))
						return;
					/*
					FIXME: menulist, radio and check are not save and auto fill in this version.
					if (items[i]->isRadioButton() || items[i]->isCheckBox()) {
					bool c = reinterpret_cast<HTMLInputElement*>(items[i])->isChecked();
					}
					*/
				}
			}
		}
	}

    (m_frame->loader()->*policyFunction)(PolicyUse);
}

PassRefPtr<DocumentLoader> FrameLoaderClientMC::createDocumentLoader(const ResourceRequest& request, const SubstituteData& substituteData)
{
    RefPtr<DocumentLoader> loader = new DocumentLoader(request, substituteData);
    return loader.release();
}

static String agentOS()
{
#if PLATFORM(UNIX)
    struct utsname name;
    if (uname(&name) != -1)
        return String::format("%s %s", name.sysname, name.machine);
    else
        return "Unknown";
#elif PLATFORM(WINCE)
    return "Windows CE";
#elif PLATFORM(WIN32)
    return "Windows NT";
#else
    return "Unknown";
#endif
}

String composeUserAgent(void)
{
    // This is a liberal interpretation of http://www.mozilla.org/build/revised-user-agent-strings.html
    // See also http://developer.apple.com/internet/safari/faq.html#anchor2
    String ua;

    // Product
    ua += "Mozilla/5.0 ";

    // Comment
    ua += "(MaCross; "; // Platform
    ua += "U; ";  // Security
    ua += agentOS() + "; "; // OS-or-CPU
    ua += defaultLanguage() + ";) "; // Localization information

    ua += "MaCross/";
	ua += VERSION;
    ua += " (Compatible Gecko 1.8, Firefox/1.5.0)";

    return ua;
}

String FrameLoaderClientMC::userAgent(const KURL& url)
{
    static String UA;
	if (UA.isEmpty())
		UA = composeUserAgent();

    if (cb_user_agent_custom) {
		String usa = String(cb_user_agent_custom(url.url().utf8().data()));
		if (!usa.isEmpty() && !usa.isNull())
			return usa;
		else
        	return UA;
    } else {
        return UA;
    }
}

bool FrameLoaderClientMC::canShowMIMEType(const String& MIMEType) const
{
    if (MIMETypeRegistry::isSupportedImageMIMEType(MIMEType))
        return true;

    if (MIMETypeRegistry::isSupportedNonImageMIMEType(MIMEType))
        return true;

    /* audio/video are rendered, not downloaded: the document is the built-in
     * player (MediaDocument), the same way Chrome shows a bare .mp4. */
    if (MIMETypeRegistry::isSupportedMediaMIMEType(MIMEType))
        return true;

    /* A server that labels a .mp4 "application/octet-stream" (common with
     * CDNs and file servers): the extension is what says "play this", which is
     * exactly how Chrome decides. */
    if (m_frame) {
        DocumentLoader* loader = m_frame->loader()->activeDocumentLoader();

        if (loader && MIMETypeRegistry::isMediaPathExtension(loader->response().url().path()))
            return true;
    }

    return false;
}

void FrameLoaderClientMC::committedLoad(DocumentLoader* loader, const char* data, int length)
{
    FrameLoader *fl = loader->frameLoader();

    /* A loader that has been replaced (reload, navigation) must not install its
     * document any more: binding it would point the view at the wrong document
     * and rebind the realm underneath the load that is actually running. */
    if (fl && loader != fl->documentLoader() && loader != fl->provisionalDocumentLoader())
        return;

#if ENABLE(ANTJS)
    /* The new document is committed and about to be parsed: give it its own
     * realm NOW. The previous document's realm (its globals, its module
     * registry, its timers) was stopped with that document, and the new realm
     * has to exist before the parser registers the page's module graph. */
    if (isMainFrameClient(m_frame) && m_frame && m_frame->document()) {
        AntRuntime::beginNewRealm();
        AntRuntime::bindDocument(m_frame->document());
    }
#endif

    if (m_firstData) {
        String encoding = loader->overrideEncoding();
        bool userChosen = !encoding.isNull();
        if (encoding.isEmpty())
            encoding = loader->response().textEncodingName();
        fl->setEncoding(encoding, userChosen);
        m_firstData = false;
    }

    fl->addData(data, length);
}

void FrameLoaderClientMC::willChangeTitle(DocumentLoader* loader)
{
    // no need for, dispatchDidReceiveTitle is the right callback
}

bool FrameLoaderClientMC::navigationAllowedByHost(const KURL& url, int isRedirect) const
{
    _mc_view* view;

    if (!cb_allow_navigation || !m_frame)
        return true;

    view = m_frame->view() ? m_frame->view()->containingView() : 0;
    if (!view)
        return true;

    if (!cb_allow_navigation(view, url.url().utf8().data(), isRedirect ? 1 : 0)) {
        agbLog(AGB_LOG_NAV, "rejected by host url=%s redirect=%d",
               url.url().utf8().data(), isRedirect ? 1 : 0);
        return false;
    }

    return true;
}

void FrameLoaderClientMC::dispatchDidSetLocation(const KURL& location)
{
    m_navPolicyChecked = false;
    m_navPolicyAllowed = true;

    if (m_frame == m_frame->page()->mainFrame()) {
        int isRedirect = m_redirectPending ? 1 : 0;

        m_redirectPending = false;
        m_navPolicyChecked = true;
        m_navPolicyAllowed = navigationAllowedByHost(location, isRedirect);

        /* A rejected navigation must not update the page URL; the policy call
         * that follows consumes the cached rejection and ignores the load. */
        if (!m_navPolicyAllowed)
            return;
    }

    if (cb_set_location && (m_frame == m_frame->page()->mainFrame())) 
        cb_set_location(m_frame->view()->containingView(), location.url().utf8().data());
}

void FrameLoaderClientMC::dispatchDidReceiveTitle(const String& title)
{
    if (cb_set_title && (m_frame == m_frame->page()->mainFrame()))
        cb_set_title(m_frame->view()->containingView(), title.utf8().data());   
}

void FrameLoaderClientMC::didChangeTitle(DocumentLoader* l)
{
    // no need for, dispatchDidReceiveTitle is the right callback
}

void FrameLoaderClientMC::setTitle(const String& title, const KURL& url)
{
    // no need for, dispatchDidReceiveTitle is the right callback
}

PassRefPtr<Frame> FrameLoaderClientMC::createFrame(const KURL& url, const String& name, HTMLFrameOwnerElement* ownerElement,
            const String& referrer, ScrollbarMode modeScrolling, int marginWidth, int marginHeight)
{
    FrameLoaderClientMC *client = new FrameLoaderClientMC;
    Frame* frame = new Frame(m_frame->page(), ownerElement, client);
    client->setFrame(frame);
    FrameView* frameView = new FrameView(frame);
    frame->setView(frameView);
    frameView->setContainingView(m_frame->view()->containingView());
    frameView->deref();
    frame->init();

    RefPtr<Frame> childFrame(adoptRef(frame));

    childFrame->view()->setScrollbarsMode(modeScrolling);
    if (marginWidth != -1)
        childFrame->view()->setMarginWidth(marginWidth);
    if (marginHeight != -1)
        childFrame->view()->setMarginHeight(marginHeight);

    m_frame->tree()->appendChild(childFrame);
    childFrame->tree()->setName(name);
    FrameLoadType childLoadType = FrameLoadTypeRedirectWithLockedHistory;
    childFrame->loader()->load(url, referrer, childLoadType, String(), 0, 0);

    if (!childFrame->tree()->parent())
        return 0;

    return childFrame.release();
}

Widget* FrameLoaderClientMC::createPlugin(const IntSize& pluginSize, Element* ownerElement, const KURL& URL, 
                                            const Vector<String>& paramNames, const Vector<String>& paramValues,
		                                    const String& mimeType, bool loadManually)
{
	return NULL;
}

void FrameLoaderClientMC::forceLayout()
{
    m_frame->view()->setNeedsLayout();
    m_frame->view()->layout();
}

void FrameLoaderClientMC::postProgressStartedNotification()
{
	if (m_frame) { 
		if (cb_loading_progress && m_frame->loader()->isLoadingMainFrame())
			cb_loading_progress(m_frame->view()->containingView(), 0, FALSE);
	}
}

void FrameLoaderClientMC::postProgressEstimateChangedNotification()
{
	if (m_frame && m_frame->page()) {
		unsigned percent = (unsigned)(m_frame->page()->progress()->estimatedProgress()*100);
		if (cb_loading_progress && m_frame->loader()->isLoadingMainFrame()) 
			cb_loading_progress(m_frame->view()->containingView(), percent, FALSE);
	}
}

void FrameLoaderClientMC::postProgressFinishedNotification()
{
	if (m_frame) {
		if (cb_loading_progress && m_frame->loader()->isLoadingMainFrame())
			cb_loading_progress(m_frame->view()->containingView(), 100, TRUE);
	}
}

bool FrameLoaderClientMC::shouldGoToHistoryItem(HistoryItem* item) const
{
    if(item) 
        return true;

    return false;
}

void FrameLoaderClientMC::assignIdentifierToInitialRequest(unsigned long identifier, DocumentLoader*, const ResourceRequest& request)
{
    if (cb_set_status)  {
        String status_msg = statusConnectDefaultLabel() + 
							String::fromUTF8(request.url().url().utf8().data());
		if(m_frame->view())
        	cb_set_status(m_frame->view()->containingView(), status_msg.utf8().data());
    }
}

void FrameLoaderClientMC::frameLoadCompleted()
{
    m_frame->loader()->setPreviousHistoryItem(0);
}

void FrameLoaderClientMC::setMainFrameDocumentReady(bool)
{
    if (cb_set_status) 
        cb_set_status(m_frame->view()->containingView(), statusDoneDefaultLabel().utf8().data());
}

Frame* FrameLoaderClientMC::dispatchCreatePage(const ResourceRequest& request,
                                               const String& frameName)
{
    agbLog(AGB_LOG_NAV, "popup open (window.open/target=_blank)");

    if (cb_open_window){
        FloatRect windowRect = m_frame->page()->chrome()->windowRect();

        WindowFeatures features = {
            windowRect.x(), true,
            windowRect.y(), true,
            windowRect.width(), true,
            windowRect.height(), true,
            true, true, true,
            true, true, true,
            false, false };

        unsigned int styles = 0x3F; // a full feature window not modal.
        /* The URL and the target name are known here - hand them to the host.
         * An in-process host returns a view and the loader loads into it; a host
         * whose views live in another process returns NULL, and the URL it just
         * received is what its own window/tab navigates to. */
        _mc_view* view = cb_open_window(request.url().url().utf8().data(),
                                        frameName.isNull() ? "_blank" : frameName.utf8().data(),
                                        styles, NULL);
        if (view){
            view->view->mainframe()->page()->chrome()->setWindowFeature(features);
            return view->view->mainframe();
       }  else {
            agbLog(AGB_LOG_NAV, "popup blocked by host");
            return NULL;
       }
    } else {
        agbLog(AGB_LOG_NAV, "popup blocked: host has no open-window hook");
        return NULL;
    }
}

void FrameLoaderClientMC::dispatchWillFirstLayout()
{
    WebView* view = m_frame->view()->containingView()->view;
	if (view && (m_frame == m_frame->page()->mainFrame())) {
		if (cb_start_layout)
			cb_start_layout(m_frame->view()->containingView());

		view->firstLayout();
	}
}

ObjectContentType FrameLoaderClientMC::objectContentType(const KURL& url, const String& _mimeType)
{
    if (url.isEmpty())
        return ObjectContentNone;

    String mimeType = _mimeType;
    if (! mimeType.length())
        mimeType = MIMETypeRegistry::getMIMETypeForPath(url.url());

    if (! mimeType.length())
        return ObjectContentFrame;

    if (MIMETypeRegistry::isSupportedImageMIMEType(mimeType))
        return ObjectContentImage;

    if (MIMETypeRegistry::isSupportedNonImageMIMEType(mimeType))
        return ObjectContentFrame;

    if (url.protocol() == "about")
        return ObjectContentFrame;

    return ObjectContentNone;
}

bool FrameLoaderClientMC::canHandleRequest(const ResourceRequest& req) const
{
	if (cb_allow_main_request && !cb_allow_main_request(req.url().url().utf8().data())) {
        agbLog(AGB_LOG_NAV, "blocked by host url=%s", req.url().url().utf8().data());
		return false;
    }

    if(isSupportedInternalScheme(req.url().protocol().latin1()))
        return true;

    return false;
}

void FrameLoaderClientMC::dispatchDidFailProvisionalLoad(const ResourceError& err)
{
    agbLog(AGB_LOG_NAV, "fail provisional code=%d url=%s", err.errorCode(), err.failingURL().utf8().data());

    if (cb_error) 
        cb_error((_mc_error)err.errorCode(), err.failingURL().utf8().data());
}

void FrameLoaderClientMC::dispatchDidFailLoad(const ResourceError& err)
{
    agbLog(AGB_LOG_NAV, "fail load code=%d url=%s", err.errorCode(), err.failingURL().utf8().data());

    if (cb_error) 
        cb_error((_mc_error)err.errorCode(), err.failingURL().utf8().data());
}

//not implements
void FrameLoaderClientMC::setMainDocumentError(DocumentLoader* l, const ResourceError& err)
{
    notImplemented();
}

void FrameLoaderClientMC::didFinishLoad()
{
    notImplemented();
}

bool FrameLoaderClientMC::privateBrowsingEnabled() const
{
    notImplemented();
    return false;
}

void FrameLoaderClientMC::makeDocumentView()
{
    notImplemented();
}

void FrameLoaderClientMC::makeRepresentation(DocumentLoader*)
{
    notImplemented();
}

void FrameLoaderClientMC::setDocumentViewFromCachedPage(CachedPage*)
{
    notImplemented();
}


void FrameLoaderClientMC::forceLayoutForNonHTML()
{
    notImplemented();
}

void FrameLoaderClientMC::setCopiesOnScroll()
{
    notImplemented();
}

void FrameLoaderClientMC::detachedFromParent2()
{
    notImplemented();
}

void FrameLoaderClientMC::detachedFromParent3()
{
#if ENABLE(ANTJS)
    /* The frame's document is going away: drop its realm (a no-op unless the
     * frame has its own realm under AGB_PER_FRAME_REALM). Doing it here means
     * an iframe that is removed or navigates away does not keep a whole JS
     * world (global + intrinsics) alive until the next main-frame navigation. */
    if (m_frame && !isMainFrameClient(m_frame))
        AntRuntime::forgetFrameRealm(m_frame->document());
#else
    notImplemented();
#endif
}

void FrameLoaderClientMC::detachedFromParent4()
{
    notImplemented();
}

void FrameLoaderClientMC::dispatchWillSendRequest(DocumentLoader*, unsigned long identifier, ResourceRequest&, 
                                                                                     const ResourceResponse& redirectResponse)
{
    /* Record whether the top-level policy check that follows is for a redirect
     * target (MainResourceLoader::willSendRequest runs ResourceLoader::
     * willSendRequest first, then checkNavigationPolicy on the new request). */
    if (m_frame && m_frame->page() && m_frame == m_frame->page()->mainFrame())
        m_redirectPending = !redirectResponse.isNull();
}

void FrameLoaderClientMC::dispatchDidReceiveAuthenticationChallenge(DocumentLoader*, unsigned long identifier, 
                                                                                      const AuthenticationChallenge&)
{
    notImplemented();
}

void FrameLoaderClientMC::dispatchDidCancelAuthenticationChallenge(DocumentLoader*, unsigned long identifier, 
                                                                                      const AuthenticationChallenge&)
{
    notImplemented();
}

void FrameLoaderClientMC::dispatchDidReceiveContentLength(DocumentLoader*, unsigned long identifier, int lengthReceived)
{
    notImplemented();
}

void FrameLoaderClientMC::dispatchDidFinishLoading(DocumentLoader*, unsigned long identifier)
{
    notImplemented();
}

void FrameLoaderClientMC::dispatchDidFailLoading(DocumentLoader*, unsigned long identifier, const ResourceError& err)
{
    agbLog(AGB_LOG_NAV, "fail resource id=%lu code=%d url=%s", identifier, err.errorCode(),
           err.failingURL().utf8().data());
}

bool FrameLoaderClientMC::dispatchDidLoadResourceFromMemoryCache(DocumentLoader*, const ResourceRequest&,
                                                                                  const ResourceResponse&, int length)
{
    notImplemented();
    return false;
}

void FrameLoaderClientMC::dispatchDidHandleOnloadEvents()
{
    Net::logEvent("page.onload-events", "");
    notImplemented();
}

void FrameLoaderClientMC::dispatchDidReceiveServerRedirectForProvisionalLoad()
{
    DocumentLoader* loader = m_frame ? m_frame->loader()->activeDocumentLoader() : 0;

    if (loader)
        agbLog(AGB_LOG_NAV, "redirect %s from=%s to=%s",
                  navFrameName(m_frame),
                  loader->originalRequestCopy().url().url().utf8().data(),
                  loader->request().url().url().utf8().data());
}

void FrameLoaderClientMC::dispatchDidCancelClientRedirect()
{
    if (m_frame)
        agbLog(AGB_LOG_NAV, "client-redirect finished %s", navFrameName(m_frame));
}

void FrameLoaderClientMC::dispatchWillPerformClientRedirect(const KURL& url, double interval, double)
{
    if (m_frame)
        agbLog(AGB_LOG_NAV, "client-redirect %s url=%s in=%.1fs",
                  navFrameName(m_frame), url.url().utf8().data(), interval);
}

void FrameLoaderClientMC::dispatchDidChangeLocationWithinPage()
{
    notImplemented();
}

void FrameLoaderClientMC::dispatchWillClose()
{
    Net::logEvent("page.willclose", "");

#if ENABLE(ANTJS)
    /* The document that is going away gets its teardown events first
     * (pagehide, unload). The Ant JS window is one object per engine, so
     * only the main frame may deliver them. */
    if (isMainFrameClient(m_frame))
        AntRuntime::documentWillUnload();
    else
        /* Frames get the same teardown (pagehide/unload in their own realm)
         * and their realm is dropped here instead of leaking until the next
         * main-frame navigation. */
        AntRuntime::frameDocumentWillUnload(m_frame ? m_frame->document() : 0);
#endif
}
void FrameLoaderClientMC::dispatchDidReceiveIcon()
{
    notImplemented();
}

void FrameLoaderClientMC::dispatchDidStartProvisionalLoad()
{
    Net::logEvent("page.start", "");
    notImplemented();
}

void FrameLoaderClientMC::dispatchDidCommitLoad()
{
    /* Lifecycle timeline (on by default, AGB_EVT_LOG=0 silences). */
    agbLog(AGB_LOG_EVT, "commit %s",
           (m_frame && m_frame->document()) ? m_frame->document()->URL().utf8().data() : "(none)");
    Net::logEvent("page.commit", "");
    notImplemented();
}

void FrameLoaderClientMC::dispatchDidFinishDocumentLoad()
{
    Net::logEvent("page.domready", "");

    /* The document's own DOMContentLoaded event is dispatched by
     * Document::finishedParsing() (which also flushes the deferred modules
     * first, so the order is modules -> DCL). Dispatching another one here was
     * the known double-DCL (P0-c) and also re-ran the parent's handlers for an
     * iframe; frames are now covered by the same document event. */
    (void)m_frame;
}

void FrameLoaderClientMC::dispatchDidFinishLoad()
{
    Net::logEvent("page.load", "url=%s", m_frame && m_frame->document() ? m_frame->document()->URL().utf8().data() : "");
#if ENABLE(ANTJS)
    /* Chrome order: the load event, then pageshow (persisted=false). Pages use
     * pageshow for "restored from cache" bookkeeping and for the counterpart of
     * their pagehide cleanup, so it has to exist even without a bfcache. */
    if (isMainFrameClient(m_frame)) {
        AntRuntime::dispatchWindowEventFor(m_frame ? m_frame->document() : 0, "load");
        AntRuntime::dispatchWindowEventFor(m_frame ? m_frame->document() : 0, "pageshow");
    } else {
        AntRuntime::dispatchFrameDocumentEvent(m_frame ? m_frame->document() : 0, "load");
        AntRuntime::dispatchFrameDocumentEvent(m_frame ? m_frame->document() : 0, "pageshow");
    }
#endif

    /* Report progress 100 / finished: hosts use this to stop their frame loop,
     * and without it `progress` stayed at -1 forever. Call the callback directly
     * because postProgressFinishedNotification() is guarded by isLoadingMainFrame(),
     * which is already false by the time the load has finished. */
    if (cb_loading_progress && m_frame && m_frame->view())
        cb_loading_progress(m_frame->view()->containingView(), 100, TRUE);
}


void FrameLoaderClientMC::dispatchShow()
{
    notImplemented();
}

void FrameLoaderClientMC::cancelPolicyCheck()
{
    notImplemented();
}

void FrameLoaderClientMC::dispatchUnableToImplementPolicy(const ResourceError& err)
{
    /* Not forwarded to cb_error: the policy check that follows (stopLoadingForPolicyChange)
     * fails the provisional load with ERR_NET_INTERRUPTED_BY_POLICY, and that callback is the
     * one the host acts on. Reporting both would double-fire on_error. */
    agbLog(AGB_LOG_NAV, "cannot implement code=%d url=%s", err.errorCode(),
           err.failingURL().utf8().data());
}

void FrameLoaderClientMC::dispatchDidLoadMainResource(DocumentLoader*)
{
    notImplemented();
}

void FrameLoaderClientMC::revertToProvisionalState(DocumentLoader*)
{
    notImplemented();
}

void FrameLoaderClientMC::clearUnarchivingState(DocumentLoader*)
{
    notImplemented();
}

void FrameLoaderClientMC::startDownload(const ResourceRequest&)
{
    notImplemented();
}

void FrameLoaderClientMC::finishedLoading(DocumentLoader*)
{
    notImplemented();
}

void FrameLoaderClientMC::finalSetupForReplace(DocumentLoader*)
{
    notImplemented();
}

void FrameLoaderClientMC::updateGlobalHistoryForStandardLoad(const KURL&)
{
    notImplemented();
}

void FrameLoaderClientMC::updateGlobalHistoryForReload(const KURL&)
{
    notImplemented();
}

ResourceError FrameLoaderClientMC::policyError(int code, const KURL& failingURL, const char* description) const
{
    return ResourceError("AgaveErrorDomain", code, failingURL.url(), String::fromUTF8(description));
}

/* A cancelled load is not a failure. Every superseded navigation cancels the previous main
 * resource, and a non-null error here would turn each of those into a reported load error
 * (ResourceLoader::didCancel -> didFailToLoad -> dispatchDidFailLoading). Keep it null: that
 * is what tells FrameLoader "nothing happened", which is exactly right. */
ResourceError FrameLoaderClientMC::cancelledError(const ResourceRequest&)
{
    return ResourceError();
}

/* Reached from ResourceLoader::wasBlocked() when ResourceHandle::portAllowed() refused the
 * port. Returning null here made the whole blocked-port class of failures invisible: the
 * loader reported an error, FrameLoader dropped it, the host waited for a load that had
 * already ended. */
ResourceError FrameLoaderClientMC::blockedError(const ResourceRequest& request)
{
    return policyError(ERR_NET_BLOCKED_PORT, request.url(),
                       "The port is in the blocked port list");
}

ResourceError FrameLoaderClientMC::cannotShowURLError(const ResourceRequest& request)
{
    return policyError(ERR_NET_UNSUPPORTED_URL, request.url(),
                       "The URL cannot be shown");
}

ResourceError FrameLoaderClientMC::interruptForPolicyChangeError(const ResourceRequest& request)
{
    return policyError(ERR_NET_INTERRUPTED_BY_POLICY, request.url(),
                       "The load was interrupted by a policy decision");
}

ResourceError FrameLoaderClientMC::cannotShowMIMETypeError(const ResourceResponse& response)
{
    return policyError(ERR_NET_UNSUPPORTED_MIME, response.url(),
                       "The MIME type cannot be displayed");
}

ResourceError FrameLoaderClientMC::fileDoesNotExistError(const ResourceResponse& response)
{
    return policyError(ERR_NET_FILE_READ_ERROR, response.url(),
                       "The file does not exist");
}

bool FrameLoaderClientMC::shouldFallBack(const ResourceError&)
{
    notImplemented();
    return false;
}

void FrameLoaderClientMC::setDefersLoading(bool)
{
    notImplemented();
}

bool FrameLoaderClientMC::willUseArchive(ResourceLoader*, const ResourceRequest&, const KURL& originalURL) const
{
    notImplemented();
    return false;
}

bool FrameLoaderClientMC::isArchiveLoadPending(ResourceLoader*) const
{
    notImplemented();
    return false;
}

void FrameLoaderClientMC::cancelPendingArchiveLoad(ResourceLoader*)
{
    notImplemented();
}

void FrameLoaderClientMC::clearArchivedResources()
{
    notImplemented();
}

bool FrameLoaderClientMC::representationExistsForURLScheme(const String&) const
{
    notImplemented();
    return false;
}

String FrameLoaderClientMC::generatedMIMETypeForURLScheme(const String&) const
{
    notImplemented();
    return String();
}

void FrameLoaderClientMC::saveViewStateToItem(HistoryItem*)
{
    notImplemented();
}

void FrameLoaderClientMC::restoreViewState()
{
    notImplemented();
}

void FrameLoaderClientMC::provisionalLoadStarted()
{
    notImplemented();
}

void FrameLoaderClientMC::prepareForDataSourceReplacement()
{
    notImplemented();
}

void FrameLoaderClientMC::saveDocumentViewToCachedPage(CachedPage*)
{
    notImplemented();
}

bool FrameLoaderClientMC::canCachePage() const
{
    notImplemented();
    return false;
}

void FrameLoaderClientMC::download(ResourceHandle* handle, const ResourceRequest& request, const ResourceRequest&, const ResourceResponse& response)
{
    if (!handle)
        return;

    DownloadManager::shared().start(handle, request, response);
}

void FrameLoaderClientMC::redirectDataToPlugin(Widget* pluginWidget)
{
    notImplemented();
}

Widget* FrameLoaderClientMC::createJavaAppletWidget(const IntSize&, Element*, const KURL& baseURL,
                                                     const Vector<String>& paramNames, const Vector<String>& paramValues)
{
    notImplemented();
    return NULL;
}

String FrameLoaderClientMC::overrideMediaType() const
{
    /* No override for this port; FrameView::mediaType() no longer even asks.
     * Don't notImplemented() here - it used to log a FIXME per element. */
    return String();
}

void FrameLoaderClientMC::windowObjectCleared() const
{
    notImplemented();
}

void FrameLoaderClientMC::dispatchDidFirstLayout()
{
    Net::logEvent("page.firstlayout", "");
    notImplemented();
}
}


