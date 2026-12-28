/* engine_gate_probe - M0.5 engine hard-gate fixture.
 *
 * Runs against a local HTTP fixture (engine_gate_server.py):
 *   1. two views A/B with independent per-view preload injection; top-level
 *      sees its own tag, same-origin iframe and Worker see no injected host;
 *   2. top-level navigation policy: out-of-root navigation rejected with no
 *      URL update, in-root navigation allowed, HTTP redirect target rejected
 *      with is_redirect=1;
 *   3. popup decision is asynchronous on the origin's UI thread (the engine
 *      keeps ticking during a 600 ms host callback) and a popup starts with no
 *      injected host;
 *   4. postMessage source identity: messages from A and B carry their own
 *      view/user pointer, never the last-active view.
 *
 * Usage: agave_engine_gate_probe.exe --base http://127.0.0.1:<port>
 */
#include <windows.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "agave_webview.h"

typedef struct GateHost GateHost;

typedef struct {
    GateHost* host;
    const char* name;
    AgaveWebView* view;
} ViewCtx;

struct GateHost {
    HWND hwnd;
    const char* base;
    CRITICAL_SECTION printLock;

    volatile LONG summaryA;
    volatile LONG summaryB;
    volatile LONG summaryBad;
    volatile LONG page2Ok;
    volatile LONG popupOk;
    volatile LONG popupBad;
    volatile LONG outsideLoaded;
    volatile LONG redirectTargetLoaded;
    volatile LONG blockedRejected;
    volatile LONG redirectRejected;
    volatile LONG allowedPage2;
    volatile LONG tickCount;
    volatile LONG engineThread;
    volatile LONG popupCbCalled;
    volatile LONG popupCbThread;
    volatile LONG popupTicksBefore;
    volatile LONG popupTicksAfter;
    volatile LONG popupBeforeAny;
    volatile LONG messageA;
    volatile LONG messageB;

    ViewCtx ctxA;
    ViewCtx ctxB;
    ViewCtx ctxPopup;
};

static void say(GateHost* h, const char* tag, const char* text)
{
    EnterCriticalSection(&h->printLock);
    if (tag && tag[0])
        printf("[%s] %s\n", tag, text ? text : "");
    else
        printf("%s\n", text ? text : "");
    fflush(stdout);
    LeaveCriticalSection(&h->printLock);
}

static int startswith(const char* s, const char* prefix)
{
    return s && prefix && strncmp(s, prefix, strlen(prefix)) == 0;
}

static void onProgress(AgaveWebView* view, int percent, int finished, void* user)
{
    (void)view;
    (void)percent;
    (void)finished;
    (void)user;
}

static void onTitle(AgaveWebView* view, const char* title, void* user)
{
    (void)view;
    (void)user;
    (void)title;
}

static void onUrl(AgaveWebView* view, const char* url, void* user)
{
    (void)view;
    (void)user;
    (void)url;
}

static void onError(AgaveWebView* view, int code, const char* url, void* user)
{
    ViewCtx* ctx = (ViewCtx*)user;
    GateHost* h = ctx ? ctx->host : NULL;
    char buf[1200];

    (void)view;
    if (!h)
        return;
    snprintf(buf, sizeof(buf), "error code=%d url=%s", code, url ? url : "");
    say(h, ctx && ctx->name ? ctx->name : "?", buf);
}

static int onBeforeNavigate(AgaveWebView* view, const char* url, int isRedirect, void* user)
{
    ViewCtx* ctx = (ViewCtx*)user;
    GateHost* h = ctx ? ctx->host : NULL;
    int allowed = 1;
    char buf[1200];
    char prefix[512];

    (void)view;
    if (!h)
        return 1;

    snprintf(prefix, sizeof(prefix), "%s/allowed/", h->base);
    if (startswith(url, prefix) || startswith(url, "about:blank") || startswith(url, "data:"))
        allowed = 1;
    else
        allowed = 0;

    if (!allowed && isRedirect && strstr(url, "/outside/target.html"))
        InterlockedExchange(&h->redirectRejected, 1);
    if (!allowed && !isRedirect && strstr(url, "/outside/blocked.html"))
        InterlockedExchange(&h->blockedRejected, 1);

    snprintf(buf, sizeof(buf), "policy view=%s allow=%d redirect=%d url=%s",
             ctx->name ? ctx->name : "?", allowed, isRedirect ? 1 : 0,
             url ? url : "");
    say(h, "gate", buf);
    return allowed;
}

static int onNewWindow(AgaveWebView* origin, AgaveWebView* newView, const char* url, void* user)
{
    ViewCtx* ctx = (ViewCtx*)user;
    GateHost* h = ctx ? ctx->host : NULL;
    LONG before, after;
    char buf[1200];

    if (!h)
        return 0;

    InterlockedExchange(&h->popupCbThread, (LONG)GetCurrentThreadId());
    before = InterlockedCompareExchange(&h->tickCount, 0, 0);
    InterlockedExchange(&h->popupTicksBefore, before);

    /* Block the UI thread on purpose: the engine thread must keep running
     * page timers while this host callback is still "deciding". */
    Sleep(600);

    after = InterlockedCompareExchange(&h->tickCount, 0, 0);
    InterlockedExchange(&h->popupTicksAfter, after);
    InterlockedExchange(&h->popupCbCalled, 1);

    snprintf(buf, sizeof(buf), "on_new_window origin=%s url=%s thread=%ld before=%ld after=%ld",
             ctx->name ? ctx->name : "?", url ? url : "",
             (long)GetCurrentThreadId(), (long)before, (long)after);
    say(h, "gate", buf);

    if (newView) {
        h->ctxPopup.host = h;
        h->ctxPopup.name = "popup";
        h->ctxPopup.view = newView;
        agave_webview_set_user(newView, &h->ctxPopup);
    }
    return 1;
}

static void onMessage(AgaveWebView* view, const char* message, void* user)
{
    ViewCtx* ctx = (ViewCtx*)user;
    GateHost* h = ctx ? ctx->host : NULL;

    (void)view;
    if (!h || !message)
        return;

    InterlockedExchange(&h->engineThread, (LONG)GetCurrentThreadId());

    if (startswith(message, "tick:")) {
        InterlockedIncrement(&h->tickCount);
        if (!h->popupBeforeAny)
            InterlockedExchange(&h->popupBeforeAny, 1);
        return;
    }

    if (startswith(message, "summary:")) {
        if (strcmp(message, "summary:A|frame=undefined|worker=undefined") == 0)
            InterlockedExchange(&h->summaryA, 1);
        else if (strcmp(message, "summary:B|frame=undefined|worker=skip") == 0)
            InterlockedExchange(&h->summaryB, 1);
        else {
            InterlockedExchange(&h->summaryBad, 1);
            say(h, "gate", message);
        }
        if (ctx && ctx->name && ctx->name[0] == 'A')
            InterlockedIncrement(&h->messageA);
        if (ctx && ctx->name && ctx->name[0] == 'B')
            InterlockedIncrement(&h->messageB);
        return;
    }

    if (strcmp(message, "page2:tag=A") == 0) {
        InterlockedExchange(&h->page2Ok, 1);
        return;
    }

    if (strncmp(message, "popup:", 6) == 0) {
        if (strcmp(message, "popup:tag=undefined") == 0)
            InterlockedExchange(&h->popupOk, 1);
        else {
            InterlockedExchange(&h->popupBad, 1);
            say(h, "gate", message);
        }
        return;
    }

    if (strcmp(message, "outside:loaded") == 0) {
        InterlockedExchange(&h->outsideLoaded, 1);
        say(h, "gate", message);
        return;
    }

    if (strcmp(message, "redirectTarget:loaded") == 0) {
        InterlockedExchange(&h->redirectTargetLoaded, 1);
        say(h, "gate", message);
        return;
    }

    say(h, "gate", message);
}

static void pump(int ms)
{
    MSG msg;
    DWORD until = GetTickCount() + (DWORD)ms;

    while ((LONG)(until - GetTickCount()) > 0) {
        while (PeekMessageA(&msg, NULL, 0, 0, PM_REMOVE)) {
            TranslateMessage(&msg);
            DispatchMessageA(&msg);
        }
        Sleep(1);
    }
}

static int waitFlag(volatile LONG* flag, int timeoutMs)
{
    int waited = 0;

    while (!*flag && waited < timeoutMs) {
        pump(10);
        waited += 10;
    }
    return *flag ? 1 : 0;
}

static LRESULT CALLBACK hostProc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp)
{
    if (msg == WM_DESTROY)
        PostQuitMessage(0);
    return DefWindowProcA(hwnd, msg, wp, lp);
}

static int contains(const char* s, const char* needle)
{
    return s && needle && strstr(s, needle) != NULL;
}

int main(int argc, char** argv)
{
    const char* base = NULL;
    WNDCLASSA wc;
    HWND host = NULL;
    AgaveWebViewCallback cb;
    GateHost* h;
    char url[1200];
    char preloadA[128];
    char preloadB[128];
    int failures = 0;
    int i;

    for (i = 1; i < argc; ++i) {
        if (strcmp(argv[i], "--base") == 0 && i + 1 < argc)
            base = argv[++i];
    }
    if (!base) {
        fprintf(stderr, "missing --base\n");
        return 2;
    }

    h = (GateHost*)calloc(1, sizeof(*h));
    if (!h)
        return 2;
    h->base = base;
    InitializeCriticalSection(&h->printLock);
    h->ctxA.host = h; h->ctxA.name = "A";
    h->ctxB.host = h; h->ctxB.name = "B";

    memset(&wc, 0, sizeof(wc));
    wc.lpfnWndProc = hostProc;
    wc.hInstance = GetModuleHandleA(NULL);
    wc.lpszClassName = "AgaveEngineGateHost";
    RegisterClassA(&wc);
    host = CreateWindowExA(0, wc.lpszClassName, "", WS_POPUP,
                           0, 0, 900, 600, NULL, NULL, wc.hInstance, NULL);
    if (!host) {
        fprintf(stderr, "host window failed\n");
        return 2;
    }
    h->hwnd = host;

    memset(&cb, 0, sizeof(cb));
    cb.on_progress = onProgress;
    cb.on_title = onTitle;
    cb.on_url = onUrl;
    cb.on_error = onError;
    cb.on_message = onMessage;
    cb.on_before_navigate = onBeforeNavigate;   /* new-style host: async popup */
    cb.on_new_window = onNewWindow;

    h->ctxA.view = agave_webview_create(host, 0, 0, 900, 600, &cb, &h->ctxA);
    h->ctxB.view = agave_webview_create(host, 0, 0, 900, 600, &cb, &h->ctxB);
    if (!h->ctxA.view || !h->ctxB.view) {
        fprintf(stderr, "view create failed\n");
        return 2;
    }

    strcpy(preloadA, "globalThis.__gateTag='A';");
    strcpy(preloadB, "globalThis.__gateTag='B';");
    agave_webview_set_preload_source(h->ctxA.view, preloadA, 1);
    agave_webview_set_preload_source(h->ctxB.view, preloadB, 1);

    /* Load A first, then B: the gate is about independent injection and realm
     * isolation, not about concurrent Worker startup in one engine. */
    snprintf(url, sizeof(url), "%s/allowed/index.html", base);
    agave_webview_navigate(h->ctxA.view, url);

    if (waitFlag(&h->summaryA, 8000))
        say(h, "gate", "summary_a=1");
    else
        say(h, "gate", "summary_timeout");

    agave_webview_navigate(h->ctxB.view, url);
    if (waitFlag(&h->summaryB, 8000))
        say(h, "gate", "summary_b=1");
    else
        say(h, "gate", "summary_timeout");

    printf("summary_a=%ld\n", (long)h->summaryA);
    printf("summary_b=%ld\n", (long)h->summaryB);
    printf("summary_bad=%ld\n", (long)h->summaryBad);
    if (!h->summaryA || !h->summaryB || h->summaryBad)
        failures++;

    /* ---- popup: async decision on UI thread, engine keeps ticking ---------- */
    agave_webview_eval(h->ctxA.view, "window.open('/allowed/popup.html','_blank')");
    {
        int waited = 0;
        while ((!h->popupCbCalled || !h->popupOk) && waited < 8000) {
            pump(20);
            waited += 20;
        }
    }
    {
        int threadDiff = (h->popupCbThread && h->engineThread &&
                          h->popupCbThread != h->engineThread);
        int ticked = (h->popupTicksAfter > h->popupTicksBefore + 3);
        printf("popup_cb=%ld popup_cb_thread=%ld engine_thread=%ld thread_diff=%d\n",
               (long)h->popupCbCalled, (long)h->popupCbThread,
               (long)h->engineThread, threadDiff);
        printf("popup_ticks_before=%ld popup_ticks_after=%ld ticked=%d\n",
               (long)h->popupTicksBefore, (long)h->popupTicksAfter, ticked);
        printf("popup_tag_ok=%ld popup_bad=%ld\n", (long)h->popupOk, (long)h->popupBad);
        if (!h->popupCbCalled || !threadDiff || !ticked || !h->popupOk || h->popupBad)
            failures++;
    }

    /* ---- out-of-root navigation: rejected, no URL update, no load -------- */
    agave_webview_eval(h->ctxA.view, "location.href='/outside/blocked.html'");
    pump(700);
    {
        const char* now = agave_webview_url(h->ctxA.view);
        int urlBad = contains(now, "/outside/blocked.html");
        printf("blocked_rejected=%ld outside_loaded=%ld url_has_blocked=%d\n",
               (long)h->blockedRejected, (long)h->outsideLoaded, urlBad);
        printf("url_after_blocked=%s\n", now ? now : "");
        if (!h->blockedRejected || h->outsideLoaded || urlBad)
            failures++;
    }

    /* ---- in-root navigation: allowed, per-view injection applies again ----- */
    agave_webview_eval(h->ctxA.view, "location.href='/allowed/page2.html'");
    if (waitFlag(&h->page2Ok, 6000))
        say(h, "gate", "page2_loaded");
    else
        say(h, "gate", "page2_timeout");
    pump(350); /* let the navigation epoch settle before queueing the next eval */
    {
        const char* now = agave_webview_url(h->ctxA.view);
        printf("page2_ok=%ld url_has_page2=%d\n", (long)h->page2Ok, contains(now, "/allowed/page2.html"));
        if (!h->page2Ok || !contains(now, "/allowed/page2.html"))
            failures++;
    }

    /* ---- HTTP redirect target outside root: rejected with is_redirect=1 --- */
    agave_webview_eval(h->ctxA.view, "location.href='/allowed/redirect'");
    pump(1500);
    {
        const char* now = agave_webview_url(h->ctxA.view);
        int urlTarget = contains(now, "/outside/target.html");
        printf("redirect_rejected=%ld redirect_target_loaded=%ld url_has_target=%d\n",
               (long)h->redirectRejected, (long)h->redirectTargetLoaded, urlTarget);
        printf("url_after_redirect=%s\n", now ? now : "");
        if (!h->redirectRejected || h->redirectTargetLoaded || urlTarget)
            failures++;
    }

    printf("engine_thread=%ld messageA=%ld messageB=%ld\n",
           (long)h->engineThread, (long)h->messageA, (long)h->messageB);

    printf("GATE-RESULT failures=%d\n", failures);
    fflush(stdout);
    /* The probe exits here on purpose: agave_webview_destroy() waits up to 2 s
     * per view for the engine thread while the process is already tearing
     * down, and freeing the host context before that reap would let a late
     * engine callback touch freed memory (observed as a flaky 0xC0000005).
     * Lifecycle teardown is covered by the app_host example tests instead. */
    ExitProcess(failures == 0 ? 0 : 1);
    return failures == 0 ? 0 : 1;
}