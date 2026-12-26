/*
 * agave_engine.c - a backend DLL on top of the agave engine (libagave.dll).
 *
 * Builds agaveengine.dll, which exports agave_view_ops() the way the shell's
 * backend ABI requires (see browsershell/src/agave_webview.h, AgaveViewOps).
 * This file is an experiment + reference: it maps the 49 host ops onto agave's
 * 36 public functions and shows exactly where the interface is thinner than a
 * real engine.
 *
 * Deliberately self-contained: it cannot include the host's header (its
 * AgaveWebView / AgaveWebViewCallback clash with agave's own header of the same
 * name), so the ABI structs are redeclared here. That collision is itself one
 * of the findings - a backend needs a dependency-free ABI header.
 */

#include <windows.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

/* --- host ABI (must match browsershell/src/agave_webview.h) --------------- */

typedef struct AgaveWebView AgaveWebView;

/* The host -> view direction (ShellHost in the host's shell_host.h). Only the
 * leading members this adapter reads are mirrored, in declaration order, for the
 * same reason as the tables below: the host's header cannot be included here.
 * `size` (first member) says how much of the table the host actually has, so a
 * shorter table is detected instead of read past. */
typedef struct AgHost {
    unsigned size;      /* sizeof(ShellHost) at the host */
    unsigned version;
    void*    user;

    int (*get)(void* user, const char* key, char* out, int cap);
    int (*set)(void* user, const char* key, const char* json);
    int (*del)(void* user, const char* key);
    int (*query)(void* user, const char* q, char* out, int cap);
    int (*action)(void* user, const char* name, const char* json);
    /* Default content of an internal page ("minishell://settings.html"):
     * returns the length, writes min(cap, len); cap == 0 asks for the length. */
    int (*res)(void* user, const char* url, void* out, int cap);
} AgHost;

#define AGW_HOST_PREFIX_SIZE ((unsigned)sizeof(AgHost))

typedef void (*AgFetchFn)(AgaveWebView* view, void* user, const char* url,
                          const void* data, int size);
typedef void (*AgInputFn)(AgaveWebView* view, int kind, int x, int y, void* user);

typedef struct AgCallback {
    void (*on_title)(AgaveWebView* view, const char* title, void* user);
    void (*on_url)(AgaveWebView* view, const char* url, void* user);
    void (*on_progress)(AgaveWebView* view, int percent, int finished, void* user);
    void (*on_status)(AgaveWebView* view, const char* text, void* user);
    int  (*on_new_window)(AgaveWebView* view, AgaveWebView* new_view, const char* url, void* user);
    void (*on_error)(AgaveWebView* view, int code, const char* url, void* user);
    void (*on_crashed)(AgaveWebView* view, int code, const char* report, void* user);
    void (*on_download)(AgaveWebView* view, const void* info, void* user);
    void (*on_message)(AgaveWebView* view, const char* message, void* user);
    void (*on_favicon)(AgaveWebView* view, const char* url, const void* data, int size, void* user);
    void (*on_focus)(AgaveWebView* view, int focused, void* user);
    int  (*on_dialog)(AgaveWebView* view, int type, const char* message,
                      const char* default_value, char* result, int result_size, void* user);
    void (*on_context_menu)(AgaveWebView* view, int x, int y, const char* link_url,
                            const char* image_url, const char* text, int editable, void* user);
    void (*on_close_window)(AgaveWebView* view, void* user);
    void (*on_unresponsive)(AgaveWebView* view, const char* reason, unsigned int busy_ms,
                            const char* stack_path, void* user);
    void (*on_activate_view)(AgaveWebView* view, void* user);
    void (*on_command_dropped)(AgaveWebView* view, const char* kind, const char* reason, void* user);
    void (*on_damage)(AgaveWebView* view, int x, int y, int width, int height, void* user);
} AgCallback;

/* Backend info (host ABI, see the host's agave_webview.h). Declared here for
 * the same reason as the table above: agave's own header cannot coexist with
 * the host's. */
#define AGW_ABI_VERSION 4u
#define AGW_CAP_EVAL   0x0001u
#define AGW_CAP_DAMAGE 0x0004u
#define AGW_CAP_SEARCH 0x0020u
#define AGW_CAP_ZOOM   0x0040u
#define AGW_BACKEND_API __declspec(dllexport)

typedef struct AgaveBackendInfo {
    unsigned    size;
    unsigned    abi_version;
    const char* id;
    const char* name;
    const char* version;
    unsigned    capabilities;
    int (*check_deps)(const char* base_dir, char* err, int err_size);
} AgaveBackendInfo;
typedef struct AgViewOps {
    AgaveWebView* (*create)(void* parent, int x, int y, int width, int height, const AgCallback* callbacks, void* user);
    void (*destroy)(AgaveWebView* view);
    AgaveWebView* (*create_popup)(AgaveWebView* from, const char* url);
    void (*set_user)(AgaveWebView* view, void* user);
    void (*set_rect)(AgaveWebView* view, int x, int y, int width, int height);
    void* (*hwnd)(AgaveWebView* view);
    void (*navigate)(AgaveWebView* view, const char* url);
    void (*load_html)(AgaveWebView* view, const char* html, const char* base_url);
    void (*back)(AgaveWebView* view);
    void (*forward)(AgaveWebView* view);
    void (*reload)(AgaveWebView* view);
    void (*reload_hard)(AgaveWebView* view);
    void (*interrupt)(AgaveWebView* view);
    int (*busy)(AgaveWebView* view, int minMs);
    void (*stop)(AgaveWebView* view);
    int (*eval)(AgaveWebView* view, const char* script);
    int (*editor_command)(AgaveWebView* view, const char* command);
    int (*fetch)(AgaveWebView* view, const char* url, AgFetchFn done, void* user);
    void (*set_zoom)(AgaveWebView* view, int percent);
    int (*zoom)(AgaveWebView* view);
    void (*set_resize_edge)(AgaveWebView* view, int pixels);
    void (*set_device_scale)(AgaveWebView* view, int percent);
    int (*device_scale)(AgaveWebView* view);
    void (*set_visible)(AgaveWebView* view, int visible);
    void (*request_frame)(AgaveWebView* view);
    int (*has_frame)(AgaveWebView* view);
    const char* (*url)(AgaveWebView* view);
    const char* (*title)(AgaveWebView* view);
    int (*paint_to)(AgaveWebView* view, void* hdc, int width, int height);
    void (*set_focus)(AgaveWebView* view);
    void (*kill_focus)(AgaveWebView* view);
    int (*context_command)(AgaveWebView* view, int item_id);
    void (*set_input_capture)(AgaveWebView* view, int enabled, AgInputFn fn, void* user);
    void (*set_probe_modifiers)(unsigned modifiers);
    int (*post_message)(AgaveWebView* view, const char* message);
    int (*has_document)(AgaveWebView* view);
    int (*search)(AgaveWebView* view, const char* text, int forward, int case_sensitive);
    int (*can_back)(AgaveWebView* view);
    int (*can_forward)(AgaveWebView* view);
    void (*set_user_agent)(AgaveWebView* view, const char* user_agent);
    void (*set_download_dir)(AgaveWebView* view, const char* directory);
    void (*cancel_download)(AgaveWebView* view, int id);
    void (*set_log)(const char* path_or_null);
    void (*set_profile_dir)(const char* utf8_dir);
    void (*shutdown)(void);
    /* ABI 2: the host hands its services (data, resources, UI) to the view. */
    void (*set_host)(AgaveWebView* view, const AgHost* host);
    /* ABI 3: single-window input forwarding. The agave control reads input from
     * its own child HWND, so this backend leaves these as no-ops. */
    int  (*input_mouse)(AgaveWebView* view, unsigned msg, int x, int y,
                        unsigned keys, unsigned mods, int wheel);
    void (*input_key)(AgaveWebView* view, unsigned msg, unsigned vk, unsigned mods);
    int  (*input_ime)(AgaveWebView* view, void* owner, unsigned msg, unsigned wp, long lp);
} AgViewOps;

/* --- engine API we consume (libagave.dll) --------------------------------- */

typedef struct AgEngineCallback {
    void (*on_title)(AgaveWebView*, const char*, void*);
    void (*on_url)(AgaveWebView*, const char*, void*);
    void (*on_progress)(AgaveWebView*, int, int, void*);
    void (*on_status)(AgaveWebView*, const char*, void*);
    int  (*on_new_window)(AgaveWebView*, AgaveWebView*, const char*, void*);
    void (*on_error)(AgaveWebView*, int, const char*, void*);
    void (*on_crashed)(AgaveWebView*, int, const char*, void*);
    void (*on_download)(AgaveWebView*, const void*, void*);
    void (*on_message)(AgaveWebView*, const char*, void*);
    int  (*on_dialog)(AgaveWebView*, int, const char*, const char*, char*, int, void*);
    void (*on_context_menu)(AgaveWebView*, int, int, const char*, const char*, const char*, int, void*);
    void (*on_close_window)(AgaveWebView*, void*);
    void (*on_unresponsive)(AgaveWebView*, const char*, unsigned int, const char*, void*);
    void (*on_activate_view)(AgaveWebView*, void*);
    void (*on_command_dropped)(AgaveWebView*, const char*, const char*, void*);
} AgEngineCallback;

/* agave's AwgCommandStatus (include/agave_webview.h): queued is 0, not 1. */
#define AGW_CMD_OK 0
#define AGW_CMD_ERR_BAD_ARGS 1

__declspec(dllimport) AgaveWebView* agave_webview_create(void* parent, int x, int y, int width, int height, const AgEngineCallback* callbacks, void* user);
__declspec(dllimport) void agave_webview_destroy(AgaveWebView* view);
__declspec(dllimport) AgaveWebView* agave_webview_create_popup(AgaveWebView* from, const char* url);
__declspec(dllimport) void agave_webview_set_user(AgaveWebView* view, void* user);
typedef void (*AgDamageFn)(AgaveWebView* view, int x, int y, int width, int height, void* user);
__declspec(dllimport) void agave_webview_set_damage_callback(AgaveWebView* view, AgDamageFn fn, void* user);
__declspec(dllimport) void agave_webview_set_rect(AgaveWebView* view, int x, int y, int width, int height);
__declspec(dllimport) void* agave_webview_hwnd(AgaveWebView* view);
__declspec(dllimport) void agave_webview_navigate(AgaveWebView* view, const char* url);
__declspec(dllimport) void agave_webview_load_html(AgaveWebView* view, const char* html, const char* base_url);
__declspec(dllimport) void agave_webview_back(AgaveWebView* view);
__declspec(dllimport) void agave_webview_forward(AgaveWebView* view);
__declspec(dllimport) void agave_webview_reload(AgaveWebView* view);
__declspec(dllimport) void agave_webview_interrupt(AgaveWebView* view);
__declspec(dllimport) int  agave_webview_busy(AgaveWebView* view, int minMs);
__declspec(dllimport) void agave_webview_stop(AgaveWebView* view);
__declspec(dllimport) int  agave_webview_eval(AgaveWebView* view, const char* script);
__declspec(dllimport) int  agave_webview_editor_command(AgaveWebView* view, const char* command);
__declspec(dllimport) void agave_webview_set_zoom(AgaveWebView* view, int percent);
__declspec(dllimport) int  agave_webview_zoom(AgaveWebView* view);
__declspec(dllimport) void agave_webview_set_device_scale(AgaveWebView* view, int percent);
__declspec(dllimport) int  agave_webview_device_scale(AgaveWebView* view);
__declspec(dllimport) void agave_webview_set_visible(AgaveWebView* view, int visible);
__declspec(dllimport) void agave_webview_request_frame(AgaveWebView* view);
__declspec(dllimport) int  agave_webview_has_frame(AgaveWebView* view);
__declspec(dllimport) const char* agave_webview_url(AgaveWebView* view);
__declspec(dllimport) const char* agave_webview_title(AgaveWebView* view);
__declspec(dllimport) int  agave_webview_paint_to(AgaveWebView* view, void* hdc, int width, int height);
__declspec(dllimport) void agave_webview_set_focus(AgaveWebView* view);
__declspec(dllimport) void agave_webview_set_probe_modifiers(unsigned modifiers);
__declspec(dllimport) int  agave_webview_post_message(AgaveWebView* view, const char* message);
__declspec(dllimport) int  agave_webview_search(AgaveWebView* view, const char* text, int forward, int case_sensitive);
__declspec(dllimport) int  agave_webview_can_back(AgaveWebView* view);
__declspec(dllimport) int  agave_webview_can_forward(AgaveWebView* view);
__declspec(dllimport) void agave_webview_set_user_agent(AgaveWebView* view, const char* user_agent);
__declspec(dllimport) void agave_webview_set_download_dir(AgaveWebView* view, const char* directory);
__declspec(dllimport) void agave_webview_cancel_download(AgaveWebView* view, int id);
__declspec(dllimport) void agave_webview_set_log(const char* path_or_null);

/* --- adapter -------------------------------------------------------------- */

typedef struct AeView {
    AgaveWebView* inner;
    AgCallback cb;        /* host callbacks (we translate to the engine's) */
    void* user;
    int docReady;
    int inputCapture;
    const AgHost* host;
} AeView;

/* The host exports its log file through AGB_LOG_FILE; write there so one file
 * tells the whole story (the engine logs to its own place). */
static int g_viewCount;

static void ae_log(const char* fmt, ...)
{
    char text[512];
    char line[640];
    char path[MAX_PATH];
    va_list args;
    FILE* file;

    va_start(args, fmt);
    _vsnprintf(text, sizeof(text) - 1, fmt, args);
    va_end(args);
    text[sizeof(text) - 1] = 0;

    _snprintf(line, sizeof(line) - 1, "[agave] %s (pid=%lu)\n", text,
              (unsigned long)GetCurrentProcessId());
    line[sizeof(line) - 1] = 0;

    OutputDebugStringA(line);

    if (GetEnvironmentVariableA("AGB_LOG_FILE", path, (DWORD)sizeof(path)) == 0)
        return;

    file = fopen(path, "a");
    if (!file)
        return;
    fputs(line, file);
    fclose(file);
}

static void ae_title(AgaveWebView* v, const char* title, void* user)
{
    AeView* ae = (AeView*)user;
    if (ae && ae->cb.on_title) ae->cb.on_title((AgaveWebView*)ae, title, ae->user);
}

static void ae_url(AgaveWebView* v, const char* url, void* user)
{
    AeView* ae = (AeView*)user;
    if (ae && ae->cb.on_url) ae->cb.on_url((AgaveWebView*)ae, url, ae->user);
}

/* Page-side bridge. The engine exposes __agbPostMessage() and friends, but not
 * the friendly agavePostMessage() that embedder pages are written against -
 * agave's own shell injects a prelude.js for that. A backend DLL has to do the
 * same for its host, otherwise every page script that reports to the shell
 * throws ReferenceError (silently: the eval "ran"). Idempotent, safe to call
 * more than once per document. */
static const char kPageBridge[] =
    "(function(){"
    " var g = window;"
    " if (typeof g.agavePostMessage !== 'function') {"
    "   g.agavePostMessage = function(m){"
    "     try { __agbPostMessage(m == null ? '' : String(m)); } catch (e) {}"
    "   };"
    " }"
    " if (typeof g.alert !== 'function') {"
    "   g.alert = function(m){"
    "     try { __agbDialog(0, String(m == null ? '' : m), ''); } catch (e) {}"
    "   };"
    " }"
    "})();";

static void ae_install_bridge(AeView* ae)
{
    if (ae && ae->inner)
        agave_webview_eval(ae->inner, kPageBridge);
}

static void ae_progress(AgaveWebView* v, int percent, int finished, void* user)
{
    AeView* ae = (AeView*)user;
    if (!ae) return;
    if (finished) {
        ae->docReady = 1;
        ae_install_bridge(ae);
    }
    if (ae->cb.on_progress) ae->cb.on_progress((AgaveWebView*)ae, percent, finished, ae->user);
}

static void ae_status(AgaveWebView* v, const char* text, void* user)
{
    AeView* ae = (AeView*)user;
    if (ae && ae->cb.on_status) ae->cb.on_status((AgaveWebView*)ae, text, ae->user);
}

static int ae_new_window(AgaveWebView* v, AgaveWebView* nv, const char* url, void* user)
{
    AeView* ae = (AeView*)user;
    if (ae && ae->cb.on_new_window) return ae->cb.on_new_window((AgaveWebView*)ae, (AgaveWebView*)nv, url, ae->user);
    return 0;
}

static void ae_error(AgaveWebView* v, int code, const char* url, void* user)
{
    AeView* ae = (AeView*)user;
    if (ae && ae->cb.on_error) ae->cb.on_error((AgaveWebView*)ae, code, url, ae->user);
}

static void ae_crashed(AgaveWebView* v, int code, const char* report, void* user)
{
    AeView* ae = (AeView*)user;
    if (ae && ae->cb.on_crashed) ae->cb.on_crashed((AgaveWebView*)ae, code, report, ae->user);
}

static void ae_download(AgaveWebView* v, const void* info, void* user)
{
    AeView* ae = (AeView*)user;
    if (ae && ae->cb.on_download) ae->cb.on_download((AgaveWebView*)ae, info, ae->user);
}

static void ae_message(AgaveWebView* v, const char* message, void* user)
{
    AeView* ae = (AeView*)user;
    ae_log("message: %.80s", message ? message : "");
    if (ae && ae->cb.on_message) ae->cb.on_message((AgaveWebView*)ae, message, ae->user);
}

static int ae_dialog(AgaveWebView* v, int type, const char* message, const char* def,
                     char* result, int size, void* user)
{
    AeView* ae = (AeView*)user;
    if (ae && ae->cb.on_dialog) return ae->cb.on_dialog((AgaveWebView*)ae, type, message, def, result, size, ae->user);
    return 0;
}

static void ae_context_menu(AgaveWebView* v, int x, int y, const char* link,
                            const char* image, const char* text, int editable, void* user)
{
    AeView* ae = (AeView*)user;
    if (ae && ae->cb.on_context_menu) ae->cb.on_context_menu((AgaveWebView*)ae, x, y, link, image, text, editable, ae->user);
}

static void ae_close_window(AgaveWebView* v, void* user)
{
    AeView* ae = (AeView*)user;
    if (ae && ae->cb.on_close_window) ae->cb.on_close_window((AgaveWebView*)ae, ae->user);
}

static void ae_unresponsive(AgaveWebView* v, const char* reason, unsigned int ms,
                            const char* stack, void* user)
{
    AeView* ae = (AeView*)user;
    if (ae && ae->cb.on_unresponsive) ae->cb.on_unresponsive((AgaveWebView*)ae, reason, ms, stack, ae->user);
}

static void ae_activate(AgaveWebView* v, void* user)
{
    AeView* ae = (AeView*)user;
    if (ae && ae->cb.on_activate_view) ae->cb.on_activate_view((AgaveWebView*)ae, ae->user);
}

static void ae_dropped(AgaveWebView* v, const char* kind, const char* reason, void* user)
{
    AeView* ae = (AeView*)user;
    ae_log("dropped %s: %s", kind ? kind : "", reason ? reason : "");
    if (ae && ae->cb.on_command_dropped) ae->cb.on_command_dropped((AgaveWebView*)ae, kind, reason, ae->user);
}

static void ae_damage(AgaveWebView* v, int x, int y, int width, int height, void* user)
{
    AeView* ae = (AeView*)user;
    (void)v;
    if (ae && ae->cb.on_damage)
        ae->cb.on_damage((AgaveWebView*)ae, x, y, width, height, ae->user);
}

static int ae_check_runtime_scripts(char* err, int err_size);

static AgaveWebView* ae_create(void* parent, int x, int y, int width, int height,
                               const AgCallback* callbacks, void* user)
{
    AgEngineCallback ecb;
    AeView* ae;
    char scriptErr[256];

    /* check_deps refuses the DLL before it is loaded, but a host that ignores
     * AgaveBackendInfo::check_deps must not get a view that silently runs
     * without the window prelude / polyfills. */
    scriptErr[0] = 0;
    if (!ae_check_runtime_scripts(scriptErr, (int)sizeof(scriptErr))) {
        ae_log("refusing view: %s", scriptErr[0] ? scriptErr : "missing runtime scripts");
        return NULL;
    }

    ae = (AeView*)calloc(1, sizeof(*ae));
    if (!ae)
        return NULL;

    if (callbacks)
        ae->cb = *callbacks;
    ae->user = user;

    memset(&ecb, 0, sizeof(ecb));
    ecb.on_title = ae_title;
    ecb.on_url = ae_url;
    ecb.on_progress = ae_progress;
    ecb.on_status = ae_status;
    ecb.on_new_window = ae_new_window;
    ecb.on_error = ae_error;
    ecb.on_crashed = ae_crashed;
    ecb.on_download = ae_download;
    ecb.on_message = ae_message;
    ecb.on_dialog = ae_dialog;
    ecb.on_context_menu = ae_context_menu;
    ecb.on_close_window = ae_close_window;
    ecb.on_unresponsive = ae_unresponsive;
    ecb.on_activate_view = ae_activate;
    ecb.on_command_dropped = ae_dropped;

    ae->inner = agave_webview_create(parent, x, y, width, height, &ecb, ae);
    ae_log("create #%d", ae->inner ? ++g_viewCount : g_viewCount);

    if (!ae->inner) {
        free(ae);
        return NULL;
    }

    agave_webview_set_damage_callback(ae->inner, ae_damage, ae);
    return (AgaveWebView*)ae;
}

static void ae_destroy(AgaveWebView* view)
{
    AeView* ae = (AeView*)view;

    if (!ae)
        return;

    if (ae->inner) {
        agave_webview_destroy(ae->inner);
        --g_viewCount;
    }

    free(ae);
}

static AgaveWebView* ae_create_popup(AgaveWebView* from, const char* url)
{
    AeView* src = (AeView*)from;
    AgaveWebView* inner;

    if (!src || !src->inner)
        return NULL;

    inner = agave_webview_create_popup(src->inner, url);
    return inner ? (AgaveWebView*)inner : NULL;
}

static void ae_set_user(AgaveWebView* view, void* user)
{
    ((AeView*)view)->user = user;
}

static void ae_set_rect(AgaveWebView* view, int x, int y, int width, int height)
{
    AeView* ae = (AeView*)view;
    if (ae && ae->inner) agave_webview_set_rect(ae->inner, x, y, width, height);
}

static void* ae_hwnd(AgaveWebView* view)
{
    AeView* ae = (AeView*)view;
    return ae && ae->inner ? agave_webview_hwnd(ae->inner) : NULL;
}

/* --- internal pages (minishell://) --------------------------------------- */

/* The shell does not intercept minishell://: the view is expected to fetch the
 * default content with host->res() and render it however it likes. Before this,
 * the URL went straight to libagave, which has no such scheme handler, so the
 * view stayed at libagave's "AGAVE LOCAL RENDERER" placeholder forever - it
 * looked exactly like a rendering bug.
 *
 * Same URLs the shell publishes in shell_host.h / shell_pages.c. */
static const char kInternalNotFound[] =
    "<!DOCTYPE html><html><head><meta charset=\"utf-8\"><title>Not found</title>"
    "</head><body style=\"font:14px 'Segoe UI',sans-serif;padding:32px\">"
    "<h1>Page not found</h1><p>This internal page does not exist in the "
    "minishell backend.</p></body></html>";

static int urlHasPrefix(const char* url, const char* prefix)
{
    if (!url || !prefix)
        return 0;

    for (; *prefix; ++url, ++prefix) {
        char a = *url;
        char b = *prefix;

        if (a >= 'A' && a <= 'Z') a = (char)(a - 'A' + 'a');
        if (b >= 'A' && b <= 'Z') b = (char)(b - 'A' + 'a');

        if (a != b)
            return 0;
    }

    return 1;
}

static void ae_show_internal_note(AeView* ae, const char* url)
{
    agave_webview_load_html(ae->inner, kInternalNotFound, url);
    ae_log("internal page %s: the host has no resource for it", url);
}

/* Renders "minishell://x" from the host's resource table. Returns 1 when the URL
 * was an internal page (handled or not), 0 for everything else. */
static int ae_navigate_internal(AeView* ae, const char* url)
{
    const char* blob;
    char* html;
    int len, got;

    if (!urlHasPrefix(url, "minishell://"))
        return 0;

    if (urlHasPrefix(url, "minishell://newtab"))
        blob = "minishell://newtab.html";
    else if (urlHasPrefix(url, "minishell://settings"))
        blob = "minishell://settings.html";
    else if (urlHasPrefix(url, "minishell://downloads"))
        blob = "minishell://downloads.html";
    else
        blob = NULL;

    if (!blob || !ae->host || !ae->host->res ||
        ae->host->size < AGW_HOST_PREFIX_SIZE) {
        ae_show_internal_note(ae, url);
        return 1;
    }

    len = ae->host->res(ae->host->user, blob, NULL, 0);

    if (len <= 0) {
        ae_show_internal_note(ae, url);
        return 1;
    }

    html = (char*)malloc((size_t)len + 1);

    if (!html) {
        ae_show_internal_note(ae, url);
        return 1;
    }

    got = ae->host->res(ae->host->user, blob, html, len);

    if (got <= 0) {
        free(html);
        ae_show_internal_note(ae, url);
        return 1;
    }

    html[got] = 0;
    ae->docReady = 0;
    /* Diagnostic: AGAVE_DUMP_INTERNAL=<path> writes the fetched page out, which
     * is how a page that only crashes inside the engine gets bisected without a
     * debugger. */
    {
        const char* dump = getenv("AGAVE_DUMP_INTERNAL");

        if (dump && dump[0]) {
            FILE* f = fopen(dump, "wb");

            if (f) {
                fwrite(html, 1, (size_t)got, f);
                fclose(f);
                ae_log("internal page dumped to %s", dump);
            }
        }
    }
    /* base_url is the pretty URL, like the built-in engine passes: the page's
     * own links and the address bar agree, and no network is touched. */
    agave_webview_load_html(ae->inner, html, url);
    ae_log("internal page %s len=%d (host->res %s)", url, got, blob);
    free(html);
    return 1;
}

static void ae_navigate(AgaveWebView* view, const char* url)
{
    AeView* ae = (AeView*)view;

    ae_log("navigate %s", url ? url : "");

    if (!ae || !ae->inner)
        return;

    if (ae_navigate_internal(ae, url))
        return;

    ae->docReady = 0;
    agave_webview_navigate(ae->inner, url);
}

static void ae_load_html(AgaveWebView* view, const char* html, const char* base_url)
{
    AeView* ae = (AeView*)view;
    if (ae && ae->inner) { ae->docReady = 0; agave_webview_load_html(ae->inner, html, base_url); }
}
static void ae_back(AgaveWebView* view)
{
    AeView* ae = (AeView*)view;
    if (ae && ae->inner) agave_webview_back(ae->inner);
}

static void ae_forward(AgaveWebView* view)
{
    AeView* ae = (AeView*)view;
    if (ae && ae->inner) agave_webview_forward(ae->inner);
}

static void ae_reload(AgaveWebView* view)
{
    AeView* ae = (AeView*)view;
    if (ae && ae->inner) agave_webview_reload(ae->inner);
}

static void ae_reload_hard(AgaveWebView* view)
{
    ae_reload(view);   /* the engine has no cache-bypass variant */
}

static void ae_interrupt(AgaveWebView* view)
{
    AeView* ae = (AeView*)view;
    if (ae && ae->inner) agave_webview_interrupt(ae->inner);
}

static int ae_busy(AgaveWebView* view, int minMs)
{
    AeView* ae = (AeView*)view;
    return ae && ae->inner ? agave_webview_busy(ae->inner, minMs) : 0;
}

static void ae_stop(AgaveWebView* view)
{
    AeView* ae = (AeView*)view;
    if (ae && ae->inner) agave_webview_stop(ae->inner);
}

static int ae_eval(AgaveWebView* view, const char* script)
{
    AeView* ae = (AeView*)view;
    /* The host ABI says "non-zero = queued"; agave returns AgwCommandStatus with
     * AGW_CMD_OK == 0. Translate, or the host thinks every script was refused. */
    int status = ae && ae->inner ? agave_webview_eval(ae->inner, script)
                                 : AGW_CMD_ERR_BAD_ARGS;
    int ok = status == AGW_CMD_OK;

    ae_log("eval %d bytes -> status=%d (%s)", script ? (int)strlen(script) : 0,
           status, ok ? "queued" : "refused");
    return ok;
}

static int ae_editor_command(AgaveWebView* view, const char* command)
{
    AeView* ae = (AeView*)view;
    int status = ae && ae->inner ? agave_webview_editor_command(ae->inner, command)
                                 : AGW_CMD_ERR_BAD_ARGS;

    return status == AGW_CMD_OK;
}

static int ae_fetch(AgaveWebView* view, const char* url, AgFetchFn done, void* user)
{
    (void)view; (void)url; (void)done; (void)user;
    return 0;   /* the engine exposes no request API: favicons cannot be served */
}

static void ae_set_zoom(AgaveWebView* view, int percent)
{
    AeView* ae = (AeView*)view;
    if (ae && ae->inner) agave_webview_set_zoom(ae->inner, percent);
}

static int ae_zoom(AgaveWebView* view)
{
    AeView* ae = (AeView*)view;
    return ae && ae->inner ? agave_webview_zoom(ae->inner) : 100;
}

static void ae_set_resize_edge(AgaveWebView* view, int pixels)
{
    (void)view; (void)pixels;   /* engine owns its own hit testing */
}

static void ae_set_device_scale(AgaveWebView* view, int percent)
{
    AeView* ae = (AeView*)view;
    if (ae && ae->inner) agave_webview_set_device_scale(ae->inner, percent);
}

static int ae_device_scale(AgaveWebView* view)
{
    AeView* ae = (AeView*)view;
    return ae && ae->inner ? agave_webview_device_scale(ae->inner) : 100;
}

static void ae_set_visible(AgaveWebView* view, int visible)
{
    AeView* ae = (AeView*)view;
    if (ae && ae->inner) agave_webview_set_visible(ae->inner, visible);
}

static void ae_request_frame(AgaveWebView* view)
{
    AeView* ae = (AeView*)view;
    if (ae && ae->inner) agave_webview_request_frame(ae->inner);
}

static int ae_has_frame(AgaveWebView* view)
{
    AeView* ae = (AeView*)view;
    return ae && ae->inner ? agave_webview_has_frame(ae->inner) : 0;
}

static const char* ae_url_of(AgaveWebView* view)
{
    AeView* ae = (AeView*)view;
    return ae && ae->inner ? agave_webview_url(ae->inner) : "";
}

static const char* ae_title_of(AgaveWebView* view)
{
    AeView* ae = (AeView*)view;
    return ae && ae->inner ? agave_webview_title(ae->inner) : "";
}

static int ae_paint_to(AgaveWebView* view, void* hdc, int width, int height)
{
    AeView* ae = (AeView*)view;
    return ae && ae->inner ? agave_webview_paint_to(ae->inner, hdc, width, height) : 0;
}

static void ae_set_focus(AgaveWebView* view)
{
    AeView* ae = (AeView*)view;
    if (ae && ae->inner) agave_webview_set_focus(ae->inner);
}

static void ae_kill_focus(AgaveWebView* view)
{
    AeView* ae = (AeView*)view;
    HWND hwnd;

    if (!ae || !ae->inner)
        return;

    hwnd = (HWND)agave_webview_hwnd(ae->inner);

    if (hwnd && GetFocus() == hwnd)
        SetFocus(NULL);   /* the engine has no kill_focus entry point */
}

static int ae_context_command(AgaveWebView* view, int item_id)
{
    (void)view; (void)item_id;
    return 0;   /* the context callback carries no command ids */
}

static void ae_set_input_capture(AgaveWebView* view, int enabled, AgInputFn fn, void* user)
{
    AeView* ae = (AeView*)view;
    (void)fn; (void)user;
    if (ae) ae->inputCapture = enabled;   /* no engine equivalent */
}

static void ae_set_probe_modifiers(unsigned modifiers)
{
    agave_webview_set_probe_modifiers(modifiers);
}

static int ae_post_message(AgaveWebView* view, const char* message)
{
    AeView* ae = (AeView*)view;
    return ae && ae->inner ? agave_webview_post_message(ae->inner, message) : 0;
}

static int ae_has_document(AgaveWebView* view)
{
    AeView* ae = (AeView*)view;
    return ae ? ae->docReady : 0;
}

static int ae_search(AgaveWebView* view, const char* text, int forward, int case_sensitive)
{
    AeView* ae = (AeView*)view;
    return ae && ae->inner ? agave_webview_search(ae->inner, text, forward, case_sensitive) : 0;
}

static int ae_can_back(AgaveWebView* view)
{
    AeView* ae = (AeView*)view;
    return ae && ae->inner ? agave_webview_can_back(ae->inner) : 0;
}

static int ae_can_forward(AgaveWebView* view)
{
    AeView* ae = (AeView*)view;
    return ae && ae->inner ? agave_webview_can_forward(ae->inner) : 0;
}

static void ae_set_user_agent(AgaveWebView* view, const char* user_agent)
{
    AeView* ae = (AeView*)view;
    if (ae && ae->inner) agave_webview_set_user_agent(ae->inner, user_agent);
}

static void ae_set_download_dir(AgaveWebView* view, const char* directory)
{
    AeView* ae = (AeView*)view;
    if (ae && ae->inner) agave_webview_set_download_dir(ae->inner, directory);
}

static void ae_cancel_download(AgaveWebView* view, int id)
{
    AeView* ae = (AeView*)view;
    if (ae && ae->inner) agave_webview_cancel_download(ae->inner, id);
}

static void ae_set_log(const char* path_or_null)
{
    agave_webview_set_log(path_or_null);
}

static void ae_set_profile_dir(const char* utf8_dir)
{
    (void)utf8_dir;   /* the engine has no profile-root switch in this API */
}

static void ae_shutdown(void)
{
    /* libagave has no process-wide shutdown entry in this API. */
}

/* Remembers the host table. The adapter does not use it yet - internal pages and
 * menus still come from agave's own shell - but this is the hook a fuller
 * adapter needs, and it proves the ABI round trip. */
static void ae_set_host(AgaveWebView* view, const AgHost* host)
{
    AeView* ae = (AeView*)view;

    if (!ae)
        return;

    ae->host = host;
    ae_log("set_host %s", host ? "attached" : "detached");
}

/* The agave control receives mouse/keyboard/IME through its own child window
 * procedure, so the host's single-window forwarding must be a no-op here. */
static int ae_input_mouse(AgaveWebView* view, unsigned msg, int x, int y,
                          unsigned keys, unsigned mods, int wheel)
{
    (void)view; (void)msg; (void)x; (void)y;
    (void)keys; (void)mods; (void)wheel;
    return 0;
}

static void ae_input_key(AgaveWebView* view, unsigned msg, unsigned vk, unsigned mods)
{
    (void)view; (void)msg; (void)vk; (void)mods;
}

static int ae_input_ime(AgaveWebView* view, void* owner, unsigned msg, unsigned wp, long lp)
{
    (void)view; (void)owner; (void)msg; (void)wp; (void)lp;
    return 0;
}

static const AgViewOps kAgaveEngineOps = {
    ae_create,
    ae_destroy,
    ae_create_popup,
    ae_set_user,
    ae_set_rect,
    ae_hwnd,
    ae_navigate,
    ae_load_html,
    ae_back,
    ae_forward,
    ae_reload,
    ae_reload_hard,
    ae_interrupt,
    ae_busy,
    ae_stop,
    ae_eval,
    ae_editor_command,
    ae_fetch,
    ae_set_zoom,
    ae_zoom,
    ae_set_resize_edge,
    ae_set_device_scale,
    ae_device_scale,
    ae_set_visible,
    ae_request_frame,
    ae_has_frame,
    ae_url_of,
    ae_title_of,
    ae_paint_to,
    ae_set_focus,
    ae_kill_focus,
    ae_context_command,
    ae_set_input_capture,
    ae_set_probe_modifiers,
    ae_post_message,
    ae_has_document,
    ae_search,
    ae_can_back,
    ae_can_forward,
    ae_set_user_agent,
    ae_set_download_dir,
    ae_cancel_download,
    ae_set_log,
    ae_set_profile_dir,
    ae_shutdown,
    ae_set_host,
    ae_input_mouse,
    ae_input_key,
    ae_input_ime,
};

__declspec(dllexport) const AgViewOps* agave_view_ops(void)
{
    return &kAgaveEngineOps;
}

static int ae_find_exe_dir(wchar_t* out, size_t out_chars)
{
    wchar_t* slash;
    DWORD length;

    if (!out || out_chars < 2)
        return 0;

    out[0] = 0;
    length = GetModuleFileNameW(NULL, out, (DWORD)out_chars);
    if (length == 0 || (size_t)length >= out_chars)
        return 0;

    slash = wcsrchr(out, L'\\');
    if (!slash)
        return 0;

    slash[1] = 0;   /* keep the trailing backslash */
    return 1;
}

/* A readable, non-empty file. An empty prelude.js would load without a warning
 * in libagave and still leave pages without the event facade, so size is part
 * of the dependency contract. */
static int ae_file_is_nonempty(const wchar_t* path)
{
    HANDLE file;
    LARGE_INTEGER size;
    int ok = 0;

    if (!path || !path[0])
        return 0;

    file = CreateFileW(path, GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE,
                       NULL, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, NULL);
    if (file == INVALID_HANDLE_VALUE)
        return 0;

    if (GetFileSizeEx(file, &size) && size.QuadPart > 0)
        ok = 1;
    CloseHandle(file);
    return ok;
}

/* 1 when the env override names a readable, non-empty file, mirroring
 * libagave's evalScriptFile(): a set-but-missing path falls back to the normal
 * lookup. */
static int ae_env_file_exists(const wchar_t* name)
{
    wchar_t path[MAX_PATH * 2];
    DWORD n;

    if (!name || !name[0])
        return 0;

    n = GetEnvironmentVariableW(name, path, (DWORD)(sizeof(path) / sizeof(path[0])));
    if (n == 0 || (size_t)n >= sizeof(path) / sizeof(path[0]))
        return 0;

    return ae_file_is_nonempty(path);
}

/* The window prelude / polyfills / internal.js are runtime payload, not
 * optional extras: without prelude.js pages have no event facade, listeners
 * never fire and hover/input look broken even though the engine renders. They
 * are resolved exactly like libagave's openBootstrapScriptFile():
 *   $AGB_<NAME> (if readable) -> <exeDir>\agave\name if that dir exists
 *   (authoritative) -> <exeDir>\name.
 * The exe dir is the host executable's directory, never the process CWD. */
static int ae_check_runtime_scripts(char* err, int err_size)
{
    static const struct {
        const wchar_t* env;
        const char* envName;
        const wchar_t* file;
        const char* fileName;
    } scripts[] = {
        { L"AGB_PRELUDE",   "AGB_PRELUDE",   L"prelude.js",   "prelude.js" },
        { L"AGB_POLYFILLS", "AGB_POLYFILLS", L"polyfills.js", "polyfills.js" },
        { L"AGB_INTERNAL",  "AGB_INTERNAL",  L"internal.js",  "internal.js" },
    };
    wchar_t exeDir[MAX_PATH * 2];
    wchar_t agaveDir[MAX_PATH * 4];
    wchar_t path[MAX_PATH * 4];
    DWORD attr;
    int hasAgaveDir = 0;
    size_t i;

    if (ae_find_exe_dir(exeDir, sizeof(exeDir) / sizeof(exeDir[0]))) {
        _snwprintf(agaveDir, sizeof(agaveDir) / sizeof(agaveDir[0]),
                   L"%sagave", exeDir);
        agaveDir[sizeof(agaveDir) / sizeof(agaveDir[0]) - 1] = 0;
        attr = GetFileAttributesW(agaveDir);
        hasAgaveDir = attr != INVALID_FILE_ATTRIBUTES && (attr & FILE_ATTRIBUTE_DIRECTORY);
    } else {
        exeDir[0] = 0;
    }

    for (i = 0; i < sizeof(scripts) / sizeof(scripts[0]); ++i) {
        if (ae_env_file_exists(scripts[i].env))
            continue;

        path[0] = 0;
        if (exeDir[0]) {
            _snwprintf(path, sizeof(path) / sizeof(path[0]),
                       hasAgaveDir ? L"%s\\%s" : L"%s%s",
                       hasAgaveDir ? agaveDir : exeDir, scripts[i].file);
            path[sizeof(path) / sizeof(path[0]) - 1] = 0;
        }

        if (path[0] && ae_file_is_nonempty(path))
            continue;

        if (err && err_size > 0) {
            char narrow[MAX_PATH * 4];
            narrow[0] = 0;
            if (path[0])
                WideCharToMultiByte(CP_UTF8, 0, path, -1, narrow, (int)sizeof(narrow),
                                    NULL, NULL);
            _snprintf(err, (size_t)err_size - 1, "missing or empty %s%s%s",
                      scripts[i].fileName,
                      narrow[0] ? " (" : "", narrow[0] ? narrow : "");
            if (narrow[0]) {
                size_t used = strlen(err);
                if (used + 1 < (size_t)err_size) {
                    err[used] = ')';
                    err[used + 1] = 0;
                }
            }
            err[err_size - 1] = 0;
        }
        return 0;
    }

    return 1;
}

/* antjsb.dll is loaded by libagave at run time (the JS bridge). libagave.dll
 * itself is resolved by the loader before this runs, so only the runtime
 * payload is left to check - and it lives next to this DLL, which the host
 * passes as `base_dir` (never the process CWD). The JS bootstrap scripts are
 * checked against the host exe directory because that is where libagave loads
 * them from (see ae_check_runtime_scripts). */
static int ae_check_deps(const char* base_dir, char* err, int err_size)
{
    static const char* required[] = { "antjsb.dll" };
    char scriptErr[256];
    size_t i;

    for (i = 0; i < sizeof(required) / sizeof(required[0]); ++i) {
        char path[MAX_PATH * 2];
        wchar_t wide[MAX_PATH * 2];

        path[0] = 0;
        _snprintf(path, sizeof(path), "%s\\%s", base_dir ? base_dir : ".", required[i]);
        path[sizeof(path) - 1] = 0;

        wide[0] = 0;
        MultiByteToWideChar(CP_UTF8, 0, path, -1, wide,
                            (int)(sizeof(wide) / sizeof(wide[0])));

        if (!wide[0] || GetFileAttributesW(wide) == INVALID_FILE_ATTRIBUTES) {
            if (err && err_size > 0) {
                _snprintf(err, (size_t)err_size - 1, "missing %s in %s", required[i],
                          base_dir ? base_dir : ".");
                err[err_size - 1] = 0;
            }
            return 0;
        }
    }

    scriptErr[0] = 0;
    if (!ae_check_runtime_scripts(scriptErr, (int)sizeof(scriptErr))) {
        if (err && err_size > 0) {
            _snprintf(err, (size_t)err_size - 1, "%s", scriptErr);
            err[err_size - 1] = 0;
        }
        return 0;
    }

    return 1;
}

static const AgaveBackendInfo kAgaveInfo = {
    sizeof(AgaveBackendInfo),
    AGW_ABI_VERSION,
    "agaveengine",
    "Agave (libagave)",
    "1.0",
    AGW_CAP_EVAL | AGW_CAP_SEARCH | AGW_CAP_ZOOM | AGW_CAP_DAMAGE,
    ae_check_deps
};

AGW_BACKEND_API const AgaveBackendInfo* agave_backend_info(void)
{
    return &kAgaveInfo;
}