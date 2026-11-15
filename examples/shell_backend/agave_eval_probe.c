/* agave_eval_probe - does eval() reach the page through the control API?
 *
 * A tiny host for the "page never ran my script" question: it creates one
 * control, navigates to a local file, waits for the load, then evals a marker
 * that reports back through agavePostMessage. Every callback is printed with a
 * timestamp so the order is visible.
 *
 *   agave_eval_probe <url> [script]
 */

#include <windows.h>
#include <stdio.h>
#include <string.h>

#include "agave_webview.h"

static AgaveWebView* g_view;
static volatile int g_finished;
static volatile int g_message;
static char g_messageText[512];

static void onTitle(AgaveWebView* v, const char* title, void* user)
{
    (void)v; (void)user;
    printf("[%5lu] title: %s\n", GetTickCount() % 100000, title ? title : "");
}

static void onUrl(AgaveWebView* v, const char* url, void* user)
{
    (void)v; (void)user;
    printf("[%5lu] url: %s\n", GetTickCount() % 100000, url ? url : "");
}

static void onProgress(AgaveWebView* v, int percent, int finished, void* user)
{
    (void)v; (void)user;
    printf("[%5lu] progress: %d%%%s\n", GetTickCount() % 100000, percent,
           finished ? " (finished)" : "");
    if (finished)
        g_finished = 1;
}

static void onMessage(AgaveWebView* v, const char* message, void* user)
{
    (void)v; (void)user;
    printf("[%5lu] message: %s\n", GetTickCount() % 100000, message ? message : "");

    /* The page's own prelude reports __agb_dcl__ on DOMContentLoaded; our
     * marker is the one that proves eval() ran. */
    if (message && strstr(message, "PING")) {
        strncpy(g_messageText, message, sizeof(g_messageText) - 1);
        g_messageText[sizeof(g_messageText) - 1] = 0;
        g_message = 1;
    }
}

static void onDropped(AgaveWebView* v, const char* kind, const char* reason,
                      void* user)
{
    (void)v; (void)user;
    printf("[%5lu] dropped %s: %s\n", GetTickCount() % 100000, kind, reason);
}

static LRESULT CALLBACK hostProc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp)
{
    if (msg == WM_DESTROY) {
        PostQuitMessage(0);
        return 0;
    }
    return DefWindowProcA(hwnd, msg, wp, lp);
}

int main(int argc, char** argv)
{
    WNDCLASSA wc;
    HWND host;
    HDC dc;
    HDC mem;
    HBITMAP bmp;
    HGDIOBJ old;
    BITMAPINFO info;
    AgaveWebViewCallback cb;
    int i;
    int wrote = 0;
    const char* script;
    DWORD deadline;

    if (argc < 2) {
        printf("usage: agave_eval_probe <url> [script]\n");
        return 2;
    }

    script = argc > 2 ? argv[2]
                      : "agavePostMessage('PING from eval');"
                        "document.title='EVAL-RAN';";

    memset(&wc, 0, sizeof(wc));
    wc.lpfnWndProc = hostProc;
    wc.hInstance = GetModuleHandleA(NULL);
    wc.lpszClassName = "AgaveEvalProbeHost";
    RegisterClassA(&wc);

    host = CreateWindowExA(0, "AgaveEvalProbeHost", "agave eval probe",
                           WS_OVERLAPPEDWINDOW, 40, 40, 900, 700, NULL, NULL,
                           GetModuleHandleA(NULL), NULL);

    memset(&cb, 0, sizeof(cb));
    cb.on_title = onTitle;
    cb.on_url = onUrl;
    cb.on_progress = onProgress;
    cb.on_message = onMessage;
    cb.on_command_dropped = onDropped;

    g_view = agave_webview_create(host, 0, 0, 880, 660, &cb, NULL);

    if (!g_view) {
        printf("create failed\n");
        return 3;
    }

    printf("[%5lu] created, navigating\n", GetTickCount() % 100000);

    /* The shell does these before the first navigation; if one of them breaks the
     * page's JS realm the difference shows up here rather than in the shell. */
    if (argc > 3 && strstr(argv[3], "shell")) {
        agave_webview_set_rect(g_view, 0, 0, 880, 660);
        agave_webview_set_device_scale(g_view, 125);
        agave_webview_set_zoom(g_view, 100);
        agave_webview_set_visible(g_view, 1);
        agave_webview_set_focus(g_view);
        printf("[%5lu] shell-style setup applied\n", GetTickCount() % 100000);
    }

    agave_webview_navigate(g_view, argv[1]);

    deadline = GetTickCount() + 8000;

    while ((int)(GetTickCount() - deadline) < 0 && !g_message) {
        MSG msg;

        while (PeekMessageA(&msg, NULL, 0, 0, PM_REMOVE)) {
            TranslateMessage(&msg);
            DispatchMessageA(&msg);
        }

        if (g_finished && !wrote) {
            wrote = 1;
            printf("[%5lu] load finished, eval: %.60s\n", GetTickCount() % 100000,
                   script);
            printf("[%5lu] eval -> %d\n", GetTickCount() % 100000,
                   agave_webview_eval(g_view, script));
            deadline = GetTickCount() + 4000;
        }

        Sleep(5);
    }

    /* The pixels tell whether the page is really there. */
    info.bmiHeader.biSize = sizeof(BITMAPINFOHEADER);
    info.bmiHeader.biWidth = 880;
    info.bmiHeader.biHeight = -660;
    info.bmiHeader.biPlanes = 1;
    info.bmiHeader.biBitCount = 32;
    info.bmiHeader.biCompression = BI_RGB;

    dc = GetDC(NULL);
    mem = CreateCompatibleDC(dc);
    bmp = CreateDIBSection(mem, &info, DIB_RGB_COLORS, NULL, NULL, 0);

    if (mem && bmp) {
        old = SelectObject(mem, bmp);
        printf("paint_to -> %d\n", agave_webview_paint_to(g_view, mem, 880, 660));
        SelectObject(mem, old);
        DeleteObject(bmp);
    }
    if (mem)
        DeleteDC(mem);
    ReleaseDC(NULL, dc);

    printf("result: message=%d text='%s'\n", g_message, g_messageText);

    agave_webview_destroy(g_view);
    DestroyWindow(host);

    for (i = 0; i < 3; ++i)
        Sleep(20);

    return g_message ? 0 : 1;
}
