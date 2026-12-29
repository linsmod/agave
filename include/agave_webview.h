/*
 * agave_webview.h - embeddable WebView control (C API)
 *
 * The control is a normal child window: create it with a parent HWND and a
 * rectangle, and the host's own message loop drives it. Everything else -
 * the engine thread, the render buffer, input translation - is internal.
 *
 *   AgaveWebView* view = agave_webview_create(hwnd, 0, 0, 800, 600, &cb, NULL);
 *   agave_webview_navigate(view, "https://example.com");
 *   ...
 *   agave_webview_destroy(view);
 *
 * Link with libagave.dll.a, copy libagave.dll and antjsb.dll next to the host
 * executable.
 *
 * Callbacks are invoked on the control's engine thread. Do not call back into
 * the control synchronously from them beyond the functions documented as
 * thread safe (navigate/eval/set_zoom are queued and safe).
 */

#ifndef AGAVE_WEBVIEW_H
#define AGAVE_WEBVIEW_H

/* MC_DOWNLOAD_INFO (download callbacks) and the _mc_error codes. */
#include "macross.h"

#ifdef __cplusplus
extern "C" {
#endif

#if defined(_WIN32)
#  if defined(AGW_BUILD_DLL)
#    define AGW_API __declspec(dllexport)
#  elif defined(AGW_USE_DLL)
#    define AGW_API __declspec(dllimport)
#  else
#    define AGW_API
#  endif
#else
#  define AGW_API
#endif

typedef struct AgaveWebView AgaveWebView;

typedef struct AgaveWebViewCallback {
    /* Calling convention: every callback below except on_new_window runs on the
     * thread that owns the control's window (the UI thread), so a host may touch
     * its own windows/widgets from them. The engine thread only records state and
     * posts a message; on_new_window is synchronous by contract (it decides
     * whether the popup survives) and therefore runs on the engine thread. */
    /* Page title changed (UTF-8). */
    void (*on_title)(AgaveWebView* view, const char* title, void* user);
    /* Main frame URL changed (UTF-8). */
    void (*on_url)(AgaveWebView* view, const char* url, void* user);
    /* Load progress, 0..100; finished is non-zero when the load completed. */
    void (*on_progress)(AgaveWebView* view, int percent, int finished, void* user);
    /* Status bar text (hovered link etc). */
    void (*on_status)(AgaveWebView* view, const char* text, void* user);
    /* Page asked to open a new window. `new_view` is a freshly created control
     * (already parented to the same host window); the host may reparent or
     * resize it (e.g. into a new tab) and must return non-zero to keep it.
     * Return 0 to block the popup - the control is destroyed for you.
     *
     * Legacy hosts (on_before_navigate == NULL): called synchronously on the
     * engine thread. New-style hosts (on_before_navigate != NULL): delivered
     * asynchronously on the origin control's UI thread; the engine keeps
     * running while the host decides, and the popup starts with no injected
     * host until the host accepts it and injects a child capability set. */
    int (*on_new_window)(AgaveWebView* view, AgaveWebView* new_view,
                         const char* url, void* user);
    /* Navigation failed. */
    void (*on_error)(AgaveWebView* view, int code, const char* url, void* user);
    /* The engine process for this view died (not a navigation error): code is
     * its exit code, `report` is what the dying process wrote about itself -
     * environment info and a symbol-resolved stack ("" when it left none).
     * Optional - when it is NULL a crash is reported through on_error instead,
     * and either way the view is respawn-ready: the next
     * navigate/reload/load_html brings a fresh renderer up. Hosts show their
     * "page crashed" UI here; the report is what makes that page useful. */
    void (*on_crashed)(AgaveWebView* view, int code, const char* report, void* user);
    /* A download job changed state (started / progress / finished / failed /
     * cancelled). `info` is only valid during the call; copy what you keep.
     * Runs on the UI thread, but the job itself lives in the engine, so it
     * survives the page navigating away. */
    void (*on_download)(AgaveWebView* view, const MC_DOWNLOAD_INFO* info, void* user);
    /* The page called window.agavePostMessage(text). */
    void (*on_message)(AgaveWebView* view, const char* message, void* user);
    /* alert()/confirm()/prompt(). type is 0/1/2. Return non-zero to accept
     * (confirm OK / prompt accepted); for prompt fill `result` with the answer. */
    int (*on_dialog)(AgaveWebView* view, int type, const char* message,
                     const char* default_value, char* result, int result_size,
                     void* user);
    /* Right click: the host decides whether/where to show a menu. Any of the
     * strings may be empty; `x`/`y` are in control coordinates. */
    void (*on_context_menu)(AgaveWebView* view, int x, int y,
                            const char* link_url, const char* image_url,
                            const char* text, void* user);
    /* The page called window.close(); runs on the engine thread, so keep the
     * work short (post to your own thread if you touch GUI state). */
    void (*on_close_window)(AgaveWebView* view, void* user);

    /* A page script has been running with nobody waiting on it for the whole
     * unresponsive budget (AGB_UNRESPONSIVE_MS, 12 s by default). Nothing was
     * killed: this is advisory, the host decides (browsers show an
     * "unresponsive page" prompt offering to wait or close the page). A
     * navigation or a stop request blocked by a script is a different verdict
     * and is still aborted, without this callback.
     *
     * Runs on the UI thread (a dialog belongs here). `busy_ms` is how long the
     * script had been running; `stack_path` is a fresh per-event file holding
     * the live JS stack ("" when no stack could be captured - e.g. the page was
     * busy outside JS). The control also logs the same facts to
     * agb_watchdog.txt. One notice per busy streak. */
    void (*on_unresponsive)(AgaveWebView* view, const char* reason,
                            unsigned int busy_ms, const char* stack_path,
                            void* user);

    /* A view the host already has should be shown now: a page navigated it
     * through a named target (target="foo" / window.open(url,"foo")) and the
     * browser semantics are "that tab comes forward". Fires on the engine
     * thread - post to your UI thread instead of switching widgets inline.
     * Optional; hosts with a single view or no tab strip can ignore it. */
    void (*on_activate_view)(AgaveWebView* view, void* user);

    /* A command the host issued could not be delivered to the page: the view
     * had no page yet, the engine was not in a state to run it, or - the case
     * this exists for - the document it was issued against was replaced by a
     * navigation before the command reached the front of the queue. The command
     * is dropped, never retried and never run against the page that replaced
     * it. Without this callback the same situations were silent: the command
     * simply never happened.
     *
     * `kind` is "eval", "mouse", "key", "text", "search", ... and `reason` is one
     * of the AGW_REASON_* strings above. Runs on the engine thread: keep it
     * cheap and do not call back into the control synchronously. */
    void (*on_command_dropped)(AgaveWebView* view, const char* kind,
                               const char* reason, void* user);

    /* Top-level navigation policy (before any network request is issued,
     * including each HTTP redirect target). Runs on the engine thread, so keep
     * it cheap and do not call back into the control synchronously. Return
     * non-zero to allow the navigation, 0 to reject it: a rejected navigation
     * sends no request, does not update the page URL, and is logged as
     * "[nav] rejected by host". Optional; NULL allows everything (legacy).
     * `is_redirect` is non-zero when this decision is for a redirect target. */
    int (*on_before_navigate)(AgaveWebView* view, const char* url,
                              int is_redirect, void* user);
} AgaveWebViewCallback;

/* Creates the control as a child of `parent`. Returns NULL on failure. */
AGW_API AgaveWebView* agave_webview_create(void* parent, int x, int y, int width, int height,
                                           const AgaveWebViewCallback* callbacks, void* user);

/* Destroys the control (stops its engine work, frees the buffer). */
AGW_API void agave_webview_destroy(AgaveWebView* view);

/* Creates a popup control as a child of the same host window as `from`, sized
 * like `from`. Used to implement window.open(); hosts may also call it. */
AGW_API AgaveWebView* agave_webview_create_popup(AgaveWebView* from, const char* url);

/* Re-points the control's callbacks at another owner (the `user` pointer
 * passed to the callbacks). A popup inherits it from the view it was opened
 * from; when the host puts the popup in its own tab it calls this with the
 * new tab's state. */
AGW_API void agave_webview_set_user(AgaveWebView* view, void* user);

/* Optional repaint notification: `x,y,width,height` is the changed region in
 * page-local device pixels (width/height <= 0 means the whole view). Runs on
 * the UI thread that owns the control. The host invalidates its page layer and
 * pulls the next frame through agave_webview_paint_to() from WM_PAINT; the
 * callback must not paint synchronously. Pass NULL to detach. */
typedef void (*AgaveDamageCallback)(AgaveWebView* view, int x, int y,
                                    int width, int height, void* user);
AGW_API void agave_webview_set_damage_callback(AgaveWebView* view,
                                               AgaveDamageCallback cb, void* user);

/* Moves / resizes the control. */
AGW_API void agave_webview_set_rect(AgaveWebView* view, int x, int y, int width, int height);

/* The HWND of the control, for hosts that want to subclass or focus it. */
AGW_API void* agave_webview_hwnd(AgaveWebView* view);

/* Navigation (thread safe, queued). */
AGW_API void agave_webview_navigate(AgaveWebView* view, const char* url);
AGW_API void agave_webview_load_html(AgaveWebView* view, const char* html, const char* base_url);
AGW_API void agave_webview_back(AgaveWebView* view);
AGW_API void agave_webview_forward(AgaveWebView* view);
AGW_API void agave_webview_reload(AgaveWebView* view);
/* Abort the running page script (does not need the command queue, so it works
 * while a script is stuck in a loop). Call agave_webview_reload() afterwards:
 * the aborted page's state is not trustworthy. */
AGW_API void agave_webview_interrupt(AgaveWebView* view);
/* 1 when a queued command has been running for at least minMs (0 = busy at all).
 * Lets the host decide whether Reload means "interrupt, then reload". */
AGW_API int  agave_webview_busy(AgaveWebView* view, int minMs);
AGW_API void agave_webview_stop(AgaveWebView* view);

/* ---- command delivery -----------------------------------------------------
 *
 * Every host entry point (navigate/eval/input/...) queues a command for the
 * engine thread. `agave_webview_eval` reports what happened *at the call*:
 * whether the command was accepted. Acceptance is not execution - a queued
 * command can still fail later (the document it was written for is replaced
 * before it runs), and that is reported through on_command_dropped.
 *
 * The split is deliberate: a status code where the host branches, text where
 * the host only shows the reason (the renderer sends the same text across the
 * process boundary, so a second numeric channel would be a second thing to keep
 * in sync).
 */
typedef enum {
    AGW_CMD_OK = 0,            /* queued; the engine will run it */
    AGW_CMD_ERR_BAD_ARGS = 1,  /* view or script is NULL */
    AGW_CMD_ERR_NO_VIEW = 2,   /* the view has been destroyed */
    AGW_CMD_ERR_QUEUE_FULL = 3 /* the control's command ring is full */
} AgwCommandStatus;

/* Why a queued command did not run. Stable strings (only additions): a host may
 * compare them, localize them, or just log them. Valid for the callback only. */
#define AGW_REASON_NO_PAGE             "no page yet"
#define AGW_REASON_NO_DOCUMENT         "no live document"
#define AGW_REASON_DOCUMENT_REPLACED   "document replaced by a navigation"
#define AGW_REASON_RENDERER            "renderer refused the command"
#define AGW_REASON_PAYLOAD             "payload buffer unavailable"

/* Runs a script in the page (thread safe, queued). See AgwCommandStatus: OK
 * means "queued", not "ran". The outcome, when it fails, arrives through
 * on_command_dropped. */
AGW_API int agave_webview_eval(AgaveWebView* view, const char* script);

/* Per-view bootstrap injection (thread safe, queued). `source` is inline
 * JavaScript evaluated in the view's top-level document realm before its own
 * scripts; pass NULL to clear the per-view override (back to the legacy global
 * preload) or "" to disable injection for this view. `top_level_only` non-zero
 * keeps iframe realms and Workers free of the script. The setting survives a
 * backend view re-create (crash recovery) and does not affect other views or
 * popups. Process backend returns AGW_CMD_ERR_BAD_ARGS until its protocol
 * carries the same field. */
AGW_API int agave_webview_set_preload_source(AgaveWebView* view, const char* source,
                                             int top_level_only);

/* Runs an editing command on the focused frame (thread safe, queued): the same
 * names Editor::execCommand knows - "Copy", "Cut", "Paste", "SelectAll",
 * "Delete", "Undo", "Redo", the Move* family. Used by the host's context menu;
 * a command the current selection cannot use (e.g. Copy with nothing selected)
 * does nothing. */
AGW_API int agave_webview_editor_command(AgaveWebView* view, const char* command);

/* Zoom: 100 is normal. */
AGW_API void agave_webview_set_zoom(AgaveWebView* view, int percent);
AGW_API int  agave_webview_zoom(AgaveWebView* view);

/* Display device scale: device pixels per CSS pixel in percent of 96 DPI (150
 * on a 150% Windows display = GetDpiForWindow() * 100 / 96). It multiplies with
 * the zoom above, exactly like a browser: window.devicePixelRatio is
 * zoom * device_scale / 100 and innerWidth is the view width divided by that.
 * Keeping the user's zoom apart from the DPI is what makes Ctrl+= on a 150%
 * monitor zoom the page without lying about devicePixelRatio. Default 100. */
AGW_API void agave_webview_set_device_scale(AgaveWebView* view, int percent);
AGW_API int  agave_webview_device_scale(AgaveWebView* view);

/* Page Visibility (tab switch, minimize): sets document.hidden /
 * document.visibilityState and fires `visibilitychange`. Queued like the other
 * commands; call it whenever the host shows/hides a tab. */
AGW_API void agave_webview_set_visible(AgaveWebView* view, int visible);

/* Cold-switch warm-up for a hidden view. The engine skips layout+paint for a
 * hidden view, and a resize while it was hidden replaced its surface, so the
 * next show had no frame to display (it painted an empty client for one or
 * more frames). request_frame() asks for exactly one frame to be laid out,
 * painted and published into the paint mirror even though the view is hidden;
 * has_frame() says whether the mirror currently holds a frame for the current
 * surface size. A host switching tabs can therefore ask first and only show
 * the view once a frame exists - the usual path (valid frame) stays instant.
 * Both are safe from any thread; has_frame() is a cheap lock read. */
AGW_API void agave_webview_request_frame(AgaveWebView* view);
AGW_API int  agave_webview_has_frame(AgaveWebView* view);

/* Last known state (valid on any thread, copied under lock). */
AGW_API const char* agave_webview_url(AgaveWebView* view);
AGW_API const char* agave_webview_title(AgaveWebView* view);

/* Paints the last rendered frame into `hdc`, scaled to width x height. The
 * control keeps its own mirror buffer, so this works while the window is
 * hidden: it is the headless screenshot path (PrintWindow needs a window that
 * gets WM_PAINT, which a hidden one never does). */
AGW_API int agave_webview_paint_to(AgaveWebView* view, void* hdc, int width, int height);

/* Focus handling, mostly for hosts with several controls. */
AGW_API void agave_webview_set_focus(AgaveWebView* view);

/* Modifier bits for input simulation (see
 * agave_webview_set_probe_modifiers). Values match PlatformKeyboardEvent. */
#define AGW_MOD_ALT   0x1
#define AGW_MOD_CTRL  0x2
#define AGW_MOD_SHIFT 0x4

/* Test/probe hook: reports these modifiers as held for every mouse and key
 * event the control turns into an engine event, on top of the real keyboard
 * state. A headless run has no keyboard to press, and posting a WM_KEYDOWN
 * cannot change GetKeyState(), so this is how Ctrl+A/C or Shift+click are
 * exercised without touching the user's keyboard. Pass 0 to clear. */
AGW_API void agave_webview_set_probe_modifiers(unsigned modifiers);

/* Host -> page: calls window.onAgaveMessage(text) in the page (if defined). */
AGW_API void agave_webview_post_message(AgaveWebView* view, const char* message);

/* Find in page (queued, fire-and-forget): highlights and scrolls to the next
 * match. Returns non-zero when the request was queued. */
AGW_API int agave_webview_search(AgaveWebView* view, const char* text,
                                 int forward, int case_sensitive);

/* History availability, driven by the engine's history status callback. */
AGW_API int agave_webview_can_back(AgaveWebView* view);
AGW_API int agave_webview_can_forward(AgaveWebView* view);

/* Per-control overrides (thread safe, queued). */
AGW_API void agave_webview_set_user_agent(AgaveWebView* view, const char* user_agent);
AGW_API void agave_webview_set_download_dir(AgaveWebView* view, const char* directory);
/* Cancel a download job by the id on_download reported (thread safe, queued). */
AGW_API void agave_webview_cancel_download(AgaveWebView* view, int id);

/* Process-wide net log / debug switches (optional, call before create). */
AGW_API void agave_webview_set_log(const char* path_or_null);

/* ---- virtual app origin (generic resource interception) ------------------
 *
 * A virtual origin is a synthetic https origin (scheme https, host ending in
 * ".invalid") hosted by the application. Requests for that origin are offered
 * to the registered handler on the engine thread before any network request is
 * made, covering the main document, subresources, iframes, fetch/XHR and sync
 * XHR. Other origins continue through the normal network stack unchanged.
 *
 * Handler return values:
 *   0  decline: continue with the normal network path
 *   1  handled synchronously: fill `sync_response` before returning
 *   2  pending: answer later from any thread with
 *      agave_webview_complete_origin(request->id, &response)
 *
 * Header arrays are borrowed for the duration of the call. Response bodies may
 * be binary (body_length bytes at body); the first implementation caps a
 * response at 64 MiB. Register/unregister are process-wide and thread safe.
 */
typedef struct AgaveOriginHeader {
    const char* name;
    const char* value;
} AgaveOriginHeader;

typedef struct AgaveOriginRequest {
    unsigned long long id;
    const char* method;
    const char* url;
    const AgaveOriginHeader* headers;
    int header_count;
    const unsigned char* body;
    unsigned long long body_length;
} AgaveOriginRequest;

typedef struct AgaveOriginResponse {
    int status;
    const char* status_text;
    const AgaveOriginHeader* headers;
    int header_count;
    const unsigned char* body;
    unsigned long long body_length;
} AgaveOriginResponse;

typedef int (*AgaveOriginRequestHandler)(const AgaveOriginRequest* request,
                                         AgaveOriginResponse* sync_response,
                                         void* user);

/* Returns 1 on success, 0 for invalid/duplicate origin or handler. */
AGW_API int agave_webview_register_origin(const char* origin,
                                          AgaveOriginRequestHandler handler,
                                          void* user);
AGW_API void agave_webview_unregister_origin(const char* origin);

/* Completes a pending request created by handler return 2. Returns 1 when the
 * request was still pending, 0 when it was cancelled/unknown. */
AGW_API int agave_webview_complete_origin(unsigned long long request_id,
                                          const AgaveOriginResponse* response);

#ifdef __cplusplus
}
#endif

#endif /* AGAVE_WEBVIEW_H */
