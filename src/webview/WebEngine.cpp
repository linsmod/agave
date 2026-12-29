/*
** webengine.cpp: webengine implements.
**
** Copyright(C) 2009 Zhang Ji Peng (onecoolx@gmail.com)
**
*/
#include "config.h"
#include "macross.h"

#include <picasso/picasso.h>

#include "SharedTimer.h"
#include <wtf/FastMalloc.h>

#include "KURL.h"
#include "ResourceHandle.h"
#include "ResourceRequest.h"
#include "FrameLoader.h"
#include "ProxyPlatform.h"
#include "CookieManager.h"
#include "CacheManager.h"
#include "GraphicsContext.h"
#include "ImageDecodeService.h"
#include "ImageDecodeStats.h"
#include "PlatformScrollBar.h"
#include "PopupMenu.h"
#include "WebView.h"
#include "ProgressiveRepaint.h"
#include "InternalPages.h"
#include "Settings.h"
#include "CookieJar.h"
#include "WebEngine.h"
#include <windows.h>
#include <stdlib.h>
#include <stdio.h>
#include "WebEncoding.h"
#include "WebCallback.h"
#include "DownloadManager.h"
#include "Language.h"
#include "SchemeExtension.h"
#if ENABLE(JSNATIVEBINDING)
#include "NativeBinding.h"
#endif
#include "CertificateMC.h"
#include "GCController.h"
#include "Cache.h"
#include "AgbLog.h"

#if ENABLE(ANTJS)
#include "AntRuntime.h"
#endif

#if ENABLE(QJS)
#include "global.h"
#endif

namespace WebCore {
extern void setPixelFormat(_mc_format format);
extern void setScreenSize(int w, int h);
extern ps_color_format pixelFormat(void);
extern void globalDataSave(void);
}

using namespace WTF;
using namespace WebCore;
using namespace MaCross;

#ifdef __cplusplus
extern "C" {
#endif /* __cplusplus */

// webview functions
MaCrossView* macross_view_create(MC_BYTE* buffer, int width, int height, int pitch, void *user_data)
{
	if (!buffer || width <= 0 || height <= 0)
		return 0;

	MaCrossView * p = (MaCrossView*)fastMalloc(sizeof(MaCrossView));
	memset(p, 0, sizeof(MaCrossView));
	if (p) {
		p->view = new WebView(p, buffer, width, height, pitch);
		p->data = user_data;
		p->jscontext = AntRuntime::createContext();

		if (p->jscontext && p->view && p->view->page())
			AntRuntime::registerPageContext(p->view->page(), p->jscontext);

		return p;
	} else
		return 0;
}

void* macross_view_additional_data(MaCrossView* view)
{
	if (!view)
		return 0;

	return view->data;
}

/* The view's JS context (AntRuntime's RuntimeState*), opaque to the caller.
 * The control uses it to attribute a stuck script to one view; the pointer is
 * stable for the life of the view (navigations swap the engine inside it). */
void* macross_view_js_context(MaCrossView* view)
{
	if (!view)
		return 0;

	return view->jscontext;
}

MC_STATUS macross_view_destroy(MaCrossView* view)
{
	if (!view)
		return MC_STATUS_FAILED;

	if (view->view && view->view->page())
		AntRuntime::registerPageContext(view->view->page(), 0);

	/* The view is going away: run the same document teardown a navigation
	 * runs (pagehide -> visibilitychange -> unload -> realm stop) while the
	 * DOM and the VM are both still alive. It also cancels the realm's
	 * in-flight resources and releases the nodes its JS wrapped; doing that
	 * only in destroyContext() (after the DOM is gone) was the tab-close
	 * lifecycle gap (R141). destroyContext() keeps it as the fallback for a
	 * view that never bound a document. */
	if (view->jscontext) {
		AntRuntime::activateContext(view->jscontext);
		AntRuntime::documentWillUnload();
	}

	/* Tear the DOM down first: destroying the VM before the frames can leave
	 * frame teardown calling into a dead engine. */
	delete view->view;
	view->view = 0;

	if (view->jscontext) {
		AntRuntime::destroyContext(view->jscontext);
		view->jscontext = 0;
	}

	fastFree(view);
	return MC_STATUS_SUCCESS;
}

/* The half of a view update that is not painting: page title polling (the
 * legacy loader never delivers didReceiveTitle) and the delivery of async XHR
 * results / JS timers. A hidden view still runs both - a background tab keeps
 * loading and its tab caption keeps updating - it just does not lay out or
 * paint (see AgaveWebView.c's engine loop). */
static void pumpViewWork(MaCrossView* view)
{
	AntRuntime::activateContext(view->jscontext);

	/* One browser frame elapses per pump: progressive repaint uses this
	 * boundary to decide whether a large fill already ran in this frame. */
	WebCore::progressiveRepaintAdvanceFrame();

	/* The legacy loader never delivers didReceiveTitle on this port, so hosts
	 * never saw a page title. Poll document.title once per frame instead. */
	{
		WebCore::String title;

		if (view->view->mainDocumentTitle(title)) {
			CString utf8 = title.utf8();

			if (getenv("AGB_TITLE_DEBUG"))
				fprintf(stderr, "[title] '%s' last='%s' cb=%p\n",
				        utf8.data() ? utf8.data() : "(null)",
				        view->lastTitle, (void*)cb_set_title);

			if (utf8.data() && strcmp(utf8.data(), view->lastTitle)) {
				strncpy(view->lastTitle, utf8.data(), sizeof(view->lastTitle) - 1);
				view->lastTitle[sizeof(view->lastTitle) - 1] = 0;

				if (cb_set_title)
					cb_set_title(view, view->lastTitle);
			}
		}
	}

	/* Async XHR results and JS timers are delivered after painting: the page may
	 * detach nodes, which must not happen while the paint traversal holds
	 * render object pointers. A pump-only update has no paint to wait for. */
	AntRuntime::pumpAsyncRequests();
}

MC_STATUS macross_view_update(MaCrossView* view, const MC_RECT* rc)
{
	if (!view)
		return MC_STATUS_FAILED;

	AntRuntime::activateContext(view->jscontext);

	/* Coalesced rendering frame: rAF callbacks mutate the DOM here, before
	 * paintView() lays out and paints, so their changes reach this frame. */
	AntRuntime::runAnimationFrames();

	if (rc) {
		view->view->setDirtyRect(rc->x, rc->y, rc->w, rc->h);
	}
	{
		LARGE_INTEGER freq, t0, t1, t2;
		double paintMs = 0.0;
		double jsMs = 0.0;
		double decodeMs = 0.0;

		QueryPerformanceFrequency(&freq);
		QueryPerformanceCounter(&t0);
		view->view->paintView();
		QueryPerformanceCounter(&t1);

		{
			QueryPerformanceCounter(&t2);
			pumpViewWork(view);
			{
				LARGE_INTEGER t3;
				QueryPerformanceCounter(&t3);
				jsMs = (double)(t3.QuadPart - t2.QuadPart) * 1000.0 / (double)freq.QuadPart;
			}
		}

		paintMs = (double)(t1.QuadPart - t0.QuadPart) * 1000.0 / (double)freq.QuadPart;

		/* Decode time is a subset of paint (see ImageDecodeStats.h): reported
		 * here too so the macross-level "update" line separates
		 * "the page is slow" from "one image decoded synchronously". */
		decodeMs = WebCore::imageDecodeStatsPeekMs();

		if (getenv("AGB_PERF_LOG") && (paintMs + jsMs) > 100.0)
			fprintf(stderr, "[perf] update paint=%.0fms js=%.0fms decode=%.0fms\n", paintMs, jsMs, decodeMs);
	}

	return MC_STATUS_SUCCESS;
}

/* Update a view nobody can see: title + async work, no layout, no paint. */
MC_STATUS macross_view_pump(MaCrossView* view)
{
	if (!view)
		return MC_STATUS_FAILED;

	pumpViewWork(view);
	return MC_STATUS_SUCCESS;
}

MC_STATUS macross_interrupt_view(MaCrossView* view)
{
	if (!view)
		return MC_STATUS_FAILED;

	/* Deliberately does not touch view->view: the caller may be a watchdog
	 * thread while the engine thread is stuck inside this view's script. */
	AntRuntime::interruptScripts();
	return MC_STATUS_SUCCESS;
}

MC_STATUS macross_view_resize(MaCrossView* view, MC_BYTE* buffer, int width, int height, int pitch)
{
	if (!view || !buffer || width <= 0 || height <= 0)
		return MC_STATUS_FAILED;

	view->view->resizeView(buffer, width, height, pitch);
	return MC_STATUS_SUCCESS;
}

MC_STATUS macross_view_set_minimum_layout_size(MaCrossView* view, const MC_SIZE *size)
{
	if (!view)
		return MC_STATUS_FAILED;

	if (size && size->w && size->h) 
		view->view->setMinLayoutSize(size->w, size->h);
	else 
		view->view->clearMinLayoutSize();

	return MC_STATUS_SUCCESS;
}


MC_STATUS macross_set_callback(const MC_CALLBACK_INFO* info)
{
	if (!info)
		return MC_STATUS_FAILED;

	_set_callback(info);
	return MC_STATUS_SUCCESS;
}

MC_STATUS macross_set_download_dir(const char* utf8_directory)
{
	if (!utf8_directory || !utf8_directory[0])
		return MC_STATUS_FAILED;

	DownloadManager::shared().setDirectory(String::fromUTF8(utf8_directory));
	return MC_STATUS_SUCCESS;
}

MC_STATUS macross_cancel_download(int id)
{
	return DownloadManager::shared().cancel(id) ? MC_STATUS_SUCCESS : MC_STATUS_FAILED;
}

MC_STATUS macross_keyboard_event(MaCrossView* view, const MC_KEY_EVENT *event)
{
	if (!view || !event)
		return MC_STATUS_FAILED;

	bool ret = false;
	switch(event->type) {
	case EVT_KEY_UP:
		{
			ret = view->view->keyUp(event->key, event->modifier);
		}
		break;
	case EVT_KEY_DOWN:
		{
			ret = view->view->keyDown(event->key, event->modifier);
		}
		break;
	}

	if (ret)
		return MC_STATUS_SUCCESS;
	else
		return MC_STATUS_FAILED;
}

MC_STATUS macross_mouse_event(MaCrossView* view, const MC_MOUSE_EVENT *event) 
{
	if (!view || !event)
		return MC_STATUS_FAILED;

	bool ret = false;
	switch (event->type) {
	case EVT_MOUSE_UP:
		{
			ret = view->view->mouseUp(event->button, event->modifier, event->point.x, event->point.y);
		}
		break;
	case EVT_MOUSE_DOWN:
		{
			ret = view->view->mouseDown(event->button, event->modifier, event->point.x, event->point.y);
		}
		break;
	case EVT_MOUSE_MOVE:
		{
			ret = view->view->mouseMove(event->button, event->modifier, event->point.x, event->point.y);
		}
		break;
	case EVT_MOUSE_WHEEL:
		{
			ret = view->view->mouseWheel(event->button, event->modifier, event->point.x, event->point.y);
		}
		break;
	}

	if (ret)
		return MC_STATUS_SUCCESS;
	else
		return MC_STATUS_FAILED;
}

MC_STATUS macross_context_menu_event(MaCrossView* view, const MC_CONTEXT_EVENT *event)
{
	if (!view || !event)
		return MC_STATUS_FAILED;

	bool ret = view->view->contextMenu(event->modifier, event->point.x, event->point.y);
	
	if (ret)
		return MC_STATUS_SUCCESS;
	else
		return MC_STATUS_FAILED;
}

MC_STATUS macross_view_set_focus(MaCrossView* view)
{
	if (!view)
		return MC_STATUS_FAILED;

	view->view->setFocus();
	return MC_STATUS_SUCCESS;
}

MC_STATUS macross_view_kill_focus(MaCrossView* view)
{
	if (!view)
		return MC_STATUS_FAILED;

	view->view->killFocus();
	return MC_STATUS_SUCCESS;
}

MC_STATUS macross_view_input_text(MaCrossView* view, const char* text)
{
	if (!view || !text)
		return MC_STATUS_FAILED;

	if (view->view->textInput(text))
		return MC_STATUS_SUCCESS;
	else
		return MC_STATUS_FAILED;
}

MC_STATUS macross_view_set_encoding(MaCrossView* view, MC_ENCODING_NAME encoding)
{
	if (!view)
		return MC_STATUS_FAILED;

	view->view->setEncodingName(encoding);
	return MC_STATUS_SUCCESS;
}

MC_STATUS macross_view_get_encoding(MaCrossView* view, MC_ENCODING_NAME* encoding)
{
	if (!view || !encoding)
		return MC_STATUS_FAILED;

	*encoding = view->view->encodingName();
	return MC_STATUS_SUCCESS;
}

MC_STATUS macross_view_set_rendering_mode(MaCrossView* view, MC_RENDERING_MODE mode, int space)
{
	if (!view)
		return MC_STATUS_FAILED;

	view->view->setRenderMode(mode, space);
	return MC_STATUS_SUCCESS;
}

MC_STATUS macross_view_get_rendering_mode(MaCrossView* view, MC_RENDERING_MODE* mode)
{
	if (!view || !mode)
		return MC_STATUS_FAILED;

	*mode = (MC_RENDERING_MODE)view->view->renderMode();
	return MC_STATUS_SUCCESS;
}

void macross_set_open_window_hook(MC_OPEN_WINDOW_HOOK hook)
{
    AntRuntime::setOpenWindowHook((AntRuntime::OpenWindowHook)hook);
}

void macross_set_post_message_hook(MC_POST_MESSAGE_HOOK hook)
{
    AntRuntime::setPostMessageHook((AntRuntime::PostMessageHook)hook);
}

void macross_set_dialog_hook(MC_DIALOG_HOOK hook)
{
    AntRuntime::setDialogHook((AntRuntime::DialogHook)hook);
}

void macross_set_preload_script(const char* utf8_path)
{
    AntRuntime::setPreloadScript(utf8_path);
}

void macross_set_preload_script_source(const char* utf8_source)
{
    AntRuntime::setPreloadScriptSource(utf8_source);
}

MC_STATUS macross_view_set_preload_source(MaCrossView* view, const char* utf8_source,
                                          int top_level_only)
{
    if (!view || !view->jscontext)
        return MC_STATUS_FAILED;

    AntRuntime::setContextPreloadSource(view->jscontext, utf8_source, top_level_only);
    return MC_STATUS_SUCCESS;
}

MC_STATUS macross_view_set_scale_factor(MaCrossView* view, int scale)
{
	if (!view)
		return MC_STATUS_FAILED;

	view->view->setScaleFactor(scale);
	return MC_STATUS_SUCCESS;
}

/* Page Visibility: the runtime state is per view, so activate it before
 * touching document.hidden (the getter reads the active state). */
MC_STATUS macross_view_set_visible(MaCrossView* view, int visible)
{
	if (!view)
		return MC_STATUS_FAILED;

	AntRuntime::activateContext(view->jscontext);
	AntRuntime::setViewVisible(visible ? 1 : 0);
	return MC_STATUS_SUCCESS;
}

MC_STATUS macross_view_get_scale_factor(MaCrossView* view, int* scale)
{
	if (!view || !scale)
		return MC_STATUS_FAILED;

	*scale = view->view->scaleFactor();
	return MC_STATUS_SUCCESS;
}

/* Display DPI: device pixels per CSS pixel, in percent of 96 DPI. Kept apart
 * from the page zoom above so a monitor change and Ctrl+= cannot overwrite each
 * other; the engine multiplies them (Frame::pageZoomFactor). */
MC_STATUS macross_view_set_device_scale_factor(MaCrossView* view, int scale)
{
	if (!view)
		return MC_STATUS_FAILED;

	view->view->setDeviceScaleFactor(scale);
	return MC_STATUS_SUCCESS;
}

MC_STATUS macross_view_get_device_scale_factor(MaCrossView* view, int* scale)
{
	if (!view || !scale)
		return MC_STATUS_FAILED;

	*scale = view->view->deviceScaleFactor();
	return MC_STATUS_SUCCESS;
}

MC_STATUS macross_view_set_view_source(MaCrossView* view, MC_BOOL enable)
{
	if (!view)
		return MC_STATUS_FAILED;

    view->view->setViewSource((enable ? true : false));
	return MC_STATUS_SUCCESS;
}

MC_STATUS macross_view_set_position(MaCrossView* view, int x, int y)
{
	if (!view)
		return MC_STATUS_FAILED;

    view->view->setContentsPosition(x, y);
	return MC_STATUS_SUCCESS;
}

MC_STATUS macross_view_get_position(MaCrossView* view, int* x, int* y)
{
	if (!view || !x || !y)
		return MC_STATUS_FAILED;

    view->view->contentsPosition(x, y);
	return MC_STATUS_SUCCESS;
}

MC_STATUS macross_view_load_html(MaCrossView* view, const char* htmlstr, const char* url)
{
	if (!view || !htmlstr)
		return MC_STATUS_FAILED;

	view->view->loadHtml(htmlstr, url);
	return MC_STATUS_SUCCESS;
}

MC_STATUS macross_view_open_url(MaCrossView* view, const char* url)
{
	if (!view || !url)
		return MC_STATUS_FAILED;

	agbLog(AGB_LOG_NAV, "open url=%s", url);
	AntRuntime::activateContext(view->jscontext);
	view->view->loadUrl(url, false);
	return MC_STATUS_SUCCESS;
}

MC_STATUS macross_view_get_contents_size(MaCrossView* view, MC_SIZE* size)
{
	if (!view || !size)
		return MC_STATUS_FAILED;

    *size = view->view->contentsSize();
	return MC_STATUS_SUCCESS;
}

MC_STATUS macross_view_open_url_quietly(MaCrossView* view, const char* url)
{
	if (!view || !url)
		return MC_STATUS_FAILED;

	AntRuntime::activateContext(view->jscontext);
	view->view->loadUrl(url, true);
	return MC_STATUS_SUCCESS;
}

MC_STATUS macross_view_forward(MaCrossView* view)
{
	if (!view)
		return MC_STATUS_FAILED;

	agbLog(AGB_LOG_NAV, "forward");
	view->view->forward();
	return MC_STATUS_SUCCESS;
}

MC_STATUS macross_view_backward(MaCrossView* view)
{
	if (!view)
		return MC_STATUS_FAILED;

	agbLog(AGB_LOG_NAV, "back");
	view->view->backward();
	return MC_STATUS_SUCCESS;
}

MC_STATUS macross_view_stop(MaCrossView* view)
{
	if (!view)
		return MC_STATUS_FAILED;

	agbLog(AGB_LOG_NAV, "stop");
	view->view->stop();
	return MC_STATUS_SUCCESS;
}

MC_STATUS macross_view_reload(MaCrossView* view)
{
	if (!view)
		return MC_STATUS_FAILED;

	agbLog(AGB_LOG_NAV, "reload");
	view->view->reload();
	return MC_STATUS_SUCCESS;
}

MC_STATUS macross_view_reflow(MaCrossView* view)
{
	if (!view)
		return MC_STATUS_FAILED;

	view->view->reflow();
	return MC_STATUS_SUCCESS;
}

MC_STATUS macross_view_repaint(MaCrossView* view)
{
	if (!view)
		return MC_STATUS_FAILED;

	view->view->repaint();
	return MC_STATUS_SUCCESS;
}

MC_BOOL macross_view_search_text(MaCrossView* view, const char* str, 
													MC_BOOL forward, MC_BOOL caseSen, MC_BOOL wrap)
{
    if (!view || !str)
        return FALSE;

    return view->view->search(str, forward, (caseSen ? true : false), 
												(wrap ? true : false)) ? TRUE : FALSE;
}

int macross_view_mark_all_matches_text(MaCrossView* view, const char *str, 
													MC_BOOL caseSen, MC_BOOL high, unsigned int limit)
{
    if (!view || !str)
        return -1;

   return view->view->markAll(str, (caseSen ? true : false), (high ? true : false), limit);
}

MC_BOOL macross_view_unmark_all_matches(MaCrossView* view)
{
    if (!view)
        return FALSE;

    view->view->unmarkAll();
    return TRUE;
}

MC_BOOL macross_view_get_text_multiplier(MaCrossView* view, int *factor)
{
    if (!view || !factor)
        return FALSE;

    *factor = view->view->textScale();
    return TRUE;
}

MC_BOOL macross_view_set_text_multiplier(MaCrossView* view, int factor)
{
    if (!view)
        return FALSE;

    view->view->setTextScale(factor);
    return TRUE;
}

MC_BOOL macross_view_eval_script(MaCrossView* view, const char* script)
{
    if (!view)
        return FALSE;

    /* FALSE means "nothing ran" (no live document / no engine), which the host
     * reports as a dropped command; a script that throws is still TRUE. */
    return view->view->executeScript(script) ? TRUE : FALSE;
}

MC_BOOL macross_view_exec_editor_command(MaCrossView* view, const char* command)
{
    if (!view || !command || !command[0])
        return FALSE;

    /* The command names are ASCII keys of Editor's command map. A disabled
     * command (Copy with an empty selection, Paste into a read-only page) is a
     * no-op and still "recognised"; only an unknown name fails. */
    return view->view->execEditorCommand(command) ? TRUE : FALSE;
}

unsigned macross_view_document_epoch(MaCrossView* view)
{
    return view ? view->view->documentEpoch() : 0;
}

void macross_view_set_host_id(MaCrossView* view, int host_id)
{
    if (!view)
        return;

    view->hostId = host_id;
#if ENABLE(ANTJS)
    AntRuntime::setContextHostId(view->jscontext, host_id);
#endif
}

MC_BOOL macross_view_context_info(MaCrossView* view, MC_CONTEXT_INFO* out)
{
    if (!view || !out)
        return FALSE;

    memset(out, 0, sizeof(*out));
    out->view_id = view->hostId;
    out->pid = (unsigned long)GetCurrentProcessId();

#if ENABLE(ANTJS)
    {
        AntRuntime::ContextInfo info;

        if (AntRuntime::contextInfo(view->jscontext, &info)) {
            out->realm_generation = info.realmGeneration;
            out->document_generation = info.documentGeneration;
            out->engine = info.engine;
            out->realm = info.realm;
            out->document = info.document;
            out->slot = info.slot;
            out->main_frame = info.mainFrame;
            out->hidden = info.hidden;
        }
    }
#endif

    return TRUE;
}

MC_STATUS macross_menu_resize(MC_POPUP_MENU* menu, int width, int height)
{
	if (!menu || width <= 0 || height <= 0)
		return MC_STATUS_FAILED;

    PopupMenu * popup = (PopupMenu *)menu->handle;
    if (popup)
        popup->resizeScrollbar(width, height);

	return MC_STATUS_SUCCESS;
}

MC_STATUS macross_menu_update(MC_POPUP_MENU* menu, const MC_RECT* rect)
{
	if (!menu)
		return MC_STATUS_FAILED;

    Settings *settings = Settings::globalSettings();
	ps_canvas * canvas = ps_canvas_create_with_data(menu->buffer, pixelFormat(), 
										menu->rect.w, menu->rect.h, menu->pitch);
	ps_context* context = ps_context_create(canvas, NULL);
	ps_set_text_antialias(context, settings->textAntialias() ? True : False);
	GraphicsContext gc(context);
    PopupMenu * popup = (PopupMenu *)menu->handle;
    if (popup) {
		IntRect crt = popup->clientRect();
		if (rect) {
			IntRect brt(rect->x, rect->y, rect->w, rect->h);
			crt.unite(brt);
		}
    	popup->paint(crt, &gc);
	}
	ps_context_unref(context);
	ps_canvas_unref(canvas);
	return MC_STATUS_SUCCESS;
}

MC_STATUS macross_menu_hide(MC_POPUP_MENU* menu)
{
	if (!menu)
		return MC_STATUS_FAILED;

    PopupMenu * popup = (PopupMenu *)menu->handle;
	if (popup && popup->client())
		popup->client()->hidePopup();

	return MC_STATUS_SUCCESS;
}

MC_STATUS macross_menu_keyboard_event(MC_POPUP_MENU* menu, const MC_KEY_EVENT* event)
{
	if (!menu || !event)
		return MC_STATUS_FAILED;

    /* Shared with the in-view popup: see PopupMenu::handleKeyEvent. */
    PopupMenu * popup = (PopupMenu *)menu->handle;
    if (popup)
        popup->handleKeyEvent(*event);

	return MC_STATUS_SUCCESS;
}

MC_STATUS macross_menu_mouse_event(MC_POPUP_MENU* menu, const MC_MOUSE_EVENT* event)
{
	if (!menu || !event)
		return MC_STATUS_FAILED;

    /* Shared with the in-view popup: see PopupMenu::handleMouseEvent. */
    PopupMenu * popup = (PopupMenu *)menu->handle;
    if (popup)
        popup->handleMouseEvent(*event);

	return MC_STATUS_SUCCESS;
}

#if ENABLE(SSLFILE)
MC_BOOL macross_set_certificate_dir(const char * path)
{
    if(!path)
        return FALSE;

    WebCore::CString _path(path, strlen(path));
    WebCore::setCaPath(_path);
    return TRUE;   
}
#endif

MC_BOOL macross_set_proxy(const MC_PROXY *p)
{
	if (!p) {
		setProxyEnabled(false);
		return TRUE;
	}
	
	if (!p->Host || !p->Port || !p->UserName || !p->PassWord) 
		return FALSE;

	int type = (int)p->Type;
	if (type < 0 || type > 2)
		return FALSE;

	setProxyEnabled(true);

	ProxyItem item(p->UserName, p->PassWord, p->Host, p->Port, (int)p->Type);

    setProxy(item);
	return TRUE;
}

MC_BOOL macross_set_config(const MC_CONFIG *config)
{
	if (!config)
		return FALSE;

    Settings *settings = Settings::globalSettings();

	setDefaultLanguage(config->language);
    settings->setStandardFontFamily(AtomicString(config->std_font));
    settings->setFixedFontFamily(AtomicString(config->fixed_font));
    settings->setSerifFontFamily(AtomicString(config->serif_font));
    settings->setSansSerifFontFamily(AtomicString(config->sans_serif_font));
	if (config->default_encoding != -1)
    	settings->setDefaultTextEncodingName(String(Encodings[config->default_encoding]));
    settings->setDefaultFontSize(config->fontsize);
    settings->setDefaultFixedFontSize(config->fixed_fontsize);
	settings->setScrollBarWidth(config->scrollbar_width);
    settings->setLoadsImagesAutomatically(config->autoload_images == TRUE);
    settings->setAutoDetectEncoding(config->autodetect_encoding == TRUE);
    settings->setJavaScriptEnabled(config->enable_javascript==TRUE);
    settings->setPluginsEnabled(config->enable_plugin == TRUE);
    setCookiesEnabled(config->enable_cookies == TRUE);
    settings->setJavaScriptCanOpenWindowsAutomatically(config->block_popup == FALSE);
    settings->setShowAllAtOnce(config->show_at_once == TRUE);
	settings->setTextAntialias(config->text_antialias == TRUE);

	return TRUE;
}

MC_BOOL macross_get_config(MC_CONFIG *config)
{
	if (!config)
		return FALSE;

    Settings *settings = Settings::globalSettings();

    strncpy(config->language, defaultLanguage().latin1().data(), FIELD_MAX);
    strncpy(config->std_font, settings->standardFontFamily().domString().latin1().data(), FIELD_MAX);
    strncpy(config->serif_font, settings->serifFontFamily().domString().latin1().data(), FIELD_MAX);
    strncpy(config->fixed_font, settings->fixedFontFamily().domString().latin1().data(), FIELD_MAX);
    strncpy(config->sans_serif_font,settings->sansSerifFontFamily().domString().latin1().data(),FIELD_MAX);
    config->fontsize = settings->defaultFontSize();
    config->fixed_fontsize = settings->defaultFixedFontSize();
	config->scrollbar_width = settings->scrollBarWidth();

    for (int i = 0; i < EncodingNum; i++) {
        if (strcmp(Encodings[i], settings->defaultTextEncodingName().latin1().data()) == 0){
    		config->default_encoding = (MC_ENCODING_NAME)i;
            break;
		}
    }
    config->autoload_images = settings->loadsImagesAutomatically() ? TRUE : FALSE;
    config->autodetect_encoding = settings->autoDetectEncoding();
    config->enable_javascript = settings->isJavaScriptEnabled() ? TRUE : FALSE;
    config->enable_cookies = cookiesEnabled() ? TRUE : FALSE;
    config->enable_plugin = settings->arePluginsEnabled() ? TRUE : FALSE;
    config->block_popup= settings->JavaScriptCanOpenWindowsAutomatically() ? FALSE: TRUE;
    config->show_at_once = settings->showAllAtOnce() ? TRUE : FALSE;
	config->text_antialias = settings->textAntialias() ? TRUE : FALSE;

	return TRUE;
}

MC_STATUS macross_shrink_cache_memory(void)
{
	if (!cache()->disabled()){
		cache()->prune();
		WebCore::gcController().garbageCollectSoon();
		return MC_STATUS_SUCCESS;
	} else
		return MC_STATUS_FAILED;
}

unsigned long macross_get_cache_memory_size(void)
{
	if (!cache()->disabled()){
		return cache()->getSize();
	} else
		return 0;
}

unsigned long macross_set_disk_cache_size(unsigned long size)
{
	unsigned long old = (unsigned long)CacheManager::sharedInstance()->getCacheMaxSize();
	if (size)
		CacheManager::sharedInstance()->setCacheMaxSize((size_t)size);
	return old;
}

MC_STATUS macross_clear_disk_cache(void)
{
	if (CacheManager::sharedInstance()->freeAllItems())
		return MC_STATUS_SUCCESS;
	else
		return MC_STATUS_FAILED;
}

MC_STATUS macross_clear_cookies(void)
{
	if (CookieManager::sharedInstance()->removeAll())
		return MC_STATUS_SUCCESS;
	else
		return MC_STATUS_FAILED;
}

MC_RESPONSE macross_network_request(MC_REQUEST_TYPE type, const char* url, cb_network_callback f, unsigned int t)
{
	KURL rurl(url);
	if (!rurl.isValid())
		return RESPONSE_INVALID_URL;

	ResourceRequest request(rurl);
	request.setHTTPUserAgent(composeUserAgent());
	request.setTimeoutInterval((t < 5) ? 5 : ((t > 300) ? 300 : t));
	if (type == REQUEST_POST) {
		request.setHTTPMethod("POST");
		if (!rurl.query().isEmpty()) {
			request.setHTTPBody(new FormData(rurl.query().utf8()));
		}
	}

	if (request.isEmpty() || request.isNull())
		return RESPONSE_INVALID_URL;

	ResourceResponse response;
	ResourceError error;
	Vector<char> data;
	ResourceHandle::loadResourceSynchronously(request, error, response, data);

	if (f && !data.isEmpty()){
		f(response.httpStatusCode(), (unsigned char*)data.data(), data.size(), TRUE);
	}

	if (response.httpStatusCode() == 200)
		return RESPONSE_OK;
	else
		return RESPONSE_ERROR;
}

#if ENABLE(JSNATIVEBINDING)
MC_BOOL macross_js_define_class(JSNativeClass *cls)
{
    return DefineJSNativeClass(cls) ? TRUE : FALSE;
}

MC_BOOL macross_js_undefine_class(JSNativeClass *cls)
{
    return UndefineJSNativeClass(cls) ? TRUE : FALSE;
}

const JSClassRef macross_js_lookup_class(const char* name)
{
    return LookupJSNativeClass(name);
}

MC_BOOL macross_js_define_function(JSNativeFunction *func)
{
    return DefineJSNativeFunction(func) ? TRUE : FALSE;
}

MC_BOOL macorss_js_undefine_function(JSNativeFunction *func)
{
    return UndefineJSNativeFunction(func) ? TRUE : FALSE;
}
#endif /* ENABLE(JSNATIVEBINDING) */

#if ENABLE(SCHEMEEXTENSION)
MC_BOOL macross_register_scheme(const char * scheme, cb_scheme_callback cb, void* data)
{
    return RegisterSchemeHandler(scheme, cb, data) ? TRUE : FALSE;
}

MC_BOOL macross_unregister_scheme(const char* scheme)
{
    return UnregisterSchemeHandler(scheme) ? TRUE : FALSE;
}
#endif

// global functions
static bool g_initialize = false;

MC_STATUS macross_initialize(MC_PIXEL_FORMAT format, int w, int h)
{
	if (!g_initialize || w <=0 || h <= 0) {
		if (!ps_initialize())
			return MC_STATUS_FAILED;

#if ENABLE(ANTJS)
		/* Task 1-2: bring up the Ant engine (antjsb.dll) alongside the legacy
		 * one. The JSC API layer still uses KJS until task 2 replaces it. */
		if (!AntRuntime::start())
			return MC_STATUS_FAILED;
#endif

#if ENABLE(QJS)
        mescal::_global_initialize();
        GCController::init(GLOBAL()->runtime);
#endif

		/* The browser's own pages (agave://...) are served by a loader-level
		 * scheme provider, so navigate/reload/iframe/window.open all get them
		 * from the engine (R162). Every process does this: a renderer serves
		 * its own internal pages. */
		agaveRegisterInternalPages();

		WebCore::setPixelFormat(format);	
		WebCore::setScreenSize(w, h);
		WebCore::eventInitialize();
		
		_init_callback();
		/* Hosts usually register their callbacks before initializing; keep them. */
		_reapply_callback();
		g_initialize = true;
	}
	return MC_STATUS_SUCCESS;
}

void macross_shutdown(void)
{
	if (g_initialize) {
		/* Stop the image decode workers before the graphics device and the
		 * rest of the engine go away: they decode into plain buffers, but a
		 * job still running at ps_shutdown() has no business outliving it. */
		WebCore::ImageDecodeService::shared().shutdown();

		WebCore::eventShatdown();
		globalDataSave();
#if ENABLE(ANTJS)
		AntRuntime::stop();
#endif
#if ENABLE(QJS)
        mescal::_global_shutdown();
#endif
		ps_shutdown();
		g_initialize = false;
	}
}

void macross_event_dispatch(void)
{
	if (g_initialize) {
		/* Drain finished image decodes here as well as in paintView(): a page (or
		 * a whole document) can be torn down while a worker is decoding, and with
		 * no paint happening the finished frame would sit in the service holding
		 * its pixels. The engine loop pumps this every iteration. */
		WebCore::ImageDecodeService::shared().poll();

		WebCore::eventDispatch();
	}
}

#ifdef __cplusplus
}
#endif /* __cplusplus */
