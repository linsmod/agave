/*
 * AntRuntime.h - process-wide Ant engine lifetime for agave.
 *
 * The Ant engine lives in antjsb.dll (see 3rdparty/ant). This wrapper is the
 * only C++ place that talks to it, so the rest of the engine stays engine-agnostic.
 */

#ifndef ANT_RUNTIME_H
#define ANT_RUNTIME_H

#include <stddef.h>
#include <string>

namespace AntRuntime {

/* window.open() goes through this hook: the embedding layer decides whether a
 * new view is created (return non-zero) or the popup is blocked (return 0). */
typedef int (*OpenWindowHook)(const char* url, const char* name);
void setOpenWindowHook(OpenWindowHook hook);

/* window.agavePostMessage(str) hands a string to the embedding host. The
 * context identifies the view whose page sent it (an opaque handle from
 * createContext()), so a host never has to guess "last active view". */
typedef void (*PostMessageHook)(void* context, const char* message);
void setPostMessageHook(PostMessageHook hook);

/* alert()/confirm()/prompt(): type 0/1/2, see macross_set_dialog_hook. */
typedef int (*DialogHook)(int type, const char* message, const char* defaultValue,
                          char* result, int resultSize);
void setDialogHook(DialogHook hook);

/* Host bootstrap script: evaluated once per realm after prelude/polyfills and
 * before the page's own scripts. Pass NULL or "" to disable. */
void setPreloadScript(const char* path);

/* Same as setPreloadScript(), but the bootstrap script is supplied inline.
 * Preferred by hosts that already hold the merged preload source in memory:
 * it avoids writing a temporary JS file into %TEMP% or the install directory. */
void setPreloadScriptSource(const char* source);

/* Per-view bootstrap injection (engine thread): overrides the process-wide
 * preload for `context` (opaque handle from createContext()). `source` is the
 * inline script; NULL clears the per-view override (back to the legacy global
 * preload). An empty string disables injection for that view. `topLevelOnly`
 * non-zero means only the view's top-level document realm gets the script:
 * iframe realms and Workers never see it. */
void setContextPreloadSource(void* context, const char* source, int topLevelOnly);

/* Creates the JS engine. Safe to call more than once; returns false on failure. */
bool start();

/* Per-view JS context (own Ant VM). Returns an opaque handle, or NULL when the
 * engine cannot be created. Callers must destroy it with destroyContext(). */
void* createContext();

/* Destroys a context and its engine (no-op for NULL). */
void destroyContext(void* context);

/* Makes `context` the active one; NULL is ignored. */
void activateContext(void* context);

/* Maps a WebCore::Page* to its context so KJSProxy can find the right engine. */
void registerPageContext(void* page, void* context);
void* contextForPage(void* page);

/* Destroys the engine. */
void stop();

/* Diagnostic identity of what the JS currently runs in. The pointer values are
 * the same addresses the [evt] timeline prints, so a page (window.__agbInfo()),
 * the host logs and the render backend's context event can be correlated. */
struct ContextInfo {
    int                viewId;      /* host view/tab id, 0 when unknown */
    unsigned long      pid;         /* process hosting this engine */
    unsigned long      realmGeneration;
    unsigned long      documentGeneration;
    unsigned long long engine;      /* AntbEngine* */
    unsigned long long realm;       /* AntbRealm* */
    unsigned long long document;    /* WebCore::Document* */
    int                slot;
    int                mainFrame;
    int                hidden;
};

/* Fills `out` for `context` (an opaque handle from createContext()); returns
 * false for NULL. Uses that context's active document, so it is correct while
 * the engine thread is switched to another view (same threading rules as the
 * rest of this API: engine thread). */
bool contextInfo(void* context, ContextInfo* out);

/* Host view/tab id this context belongs to (0 when unknown). The control sets
 * it right after creating the view; the process backend passes it on the
 * renderer command line, so JS sees the same number the host logs. */
void setContextHostId(void* context, int viewId);

/* True once start() succeeded. */
bool isRunning();

/* Evaluates UTF-8 source in the engine's global scope.
 * Returns 1 on success and *out receives a malloc'd UTF-8 representation of the
 * result (caller frees with free()). On failure returns 0 and *err receives a
 * malloc'd message (may be NULL). Passing NULL for out/err is allowed. */
int evaluate(const char* src, size_t len, char** out, char** err);

/* Evaluates UTF-8 `src` as an ES module whose URL is `filename` (so relative
 * imports resolve against it). Same out/err contract as evaluate(). */
int evaluateModule(const char* src, size_t len, const char* filename, char** out, char** err);

/* Module scripts are deferred until the document has been parsed. The script
 * element queues them; the frame loader flushes the queue once parsing ends.
 * `document` is the owning document: if the post-parse flush already ran for
 * it, the module evaluates immediately instead of queueing. */
void queueModule(const char* url, const char* source, void* document = 0);
void prefetchModuleGraph(const char* url, const char* source, int isModule);

/* `document` is the WebCore::Document that finished parsing (the queue is
 * flushed per document, and every entry is bound to its own document before it
 * runs). */
void flushDeferredModules(void* document);

/* Classic <script defer src>: must not block the parser (it used to run before
 * <body> existed) and must run after parsing, before DOMContentLoaded. The
 * element queues the body when it arrives; the post-parse flush runs it in
 * document order. If the flush already happened for `document`, it runs
 * immediately. `scriptElement` (an HTMLScriptElement*, may be NULL) becomes
 * document.currentScript while the body runs. */
void queueDeferredScript(void* document, const char* url, const char* source, void* scriptElement = 0);

/* Module scripts (external entry, inline, or fetched while parsing) are
 * deferred by spec: they run after the document is parsed, in document order
 * together with classic defer scripts. Running them in the parse flow made
 * v.qq.com mount its Vue app before #channel-app existed. */
void queueDeferredModule(void* document, const char* url, const char* source);

/* <script type="importmap">: registers this document's import map (UTF-8 JSON
 * as written in the tag). The bridge parses it once, resolves every target
 * against the document base URL, and answers bare module specifiers through it
 * (HTML import maps). Only the first map of a document is kept - a later one is
 * ignored, per the standard. `document` is a WebCore::Document*. */
void registerImportMap(const char* json, void* document);

/* External <script type="module" src>: loads the body through the module
 * fetcher (the same cache and cancel owner as its imports) and hands it to
 * the notifier below when it arrives - the tokenizer keeps parsing blocked
 * until then and runs the module in the parse flow, so DOMContentLoaded
 * stays behind module execution, per spec. */
/* `owner` is the parser (tokenizer) that requested the entry module; the
 * runtime hands it back on arrival so the body resumes *that* parser instead of
 * whichever tokenizer happens to be waiting (a process-wide single waiter
 * clobbered a second tab parsing a module entry at the same time). */
typedef void (*ModuleEntryNotifyHook)(const char* url, const char* source, int failed, void* owner);
void setModuleEntryNotifyHook(ModuleEntryNotifyHook hook);
void fetchAndQueueModuleScript(const char* url, void* owner);

/* Binds the page's document to the JS `document` object (task 2 acceptance):
 * `document.title` reads/writes WebCore::Document::title(). `document` is a
 * pointer to a WebCore::Document. Safe to call on every script evaluation. */
void bindDocument(void* document);
/* The document the engine is bound to right now (NULL before the first bind). */
void* boundDocument();

/* Custom element lifecycle (issues #18 phase A). WebCore calls these when an
 * element enters/leaves a document and when an attribute changed; each returns
 * immediately unless the document's registry has a definition for the tag. */
void elementDidInsert(void* element);
void elementDidRemove(void* element);
void elementAttributeChanged(void* element, const char* name);

/* Delivers completed async requests (XHR) to the page. Call from the frame loop. */
void pumpAsyncRequests(void);

/* Sets the name used in stack traces for subsequent evaluations. */
void setFilename(const char* name);

/* Dispatches a WebCore event (node, Event*) to the JS listeners registered via
 * addEventListener(). Called from EventTargetNode::dispatchEvent(). */
void dispatchEvent(void* node, void* event);

/* Compiles an inline `onclick="..."`-style content attribute into a function
 * and registers it as the element's handler (the same table nodeSetter uses for
 * `el.onclick = fn`). `eventName` is the attribute name ("onclick"), `code` the
 * attribute text; empty code removes the handler. Called from
 * Document::createHTMLEventListener, which otherwise has no ant backend. */
void setInlineEventHandler(void* node, const char* eventName, const char* code, size_t codeLen);

/* Set-Cookie from ANY resource response (document, script, image, XHR). The
 * ant cookie jar is separate from WebCore's, and only the XHR path used to feed
 * it; cookies set by a script response (Baidu's BAIDUID from hector.baidu.com)
 * were therefore invisible to document.cookie. `url` is the response URL,
 * `setCookie` the newline-joined header (see fillResponse). */
void addCookiesFromResponse(const char* url, const char* setCookie);

/* Page lifecycle events (commit, realm start/stop, bindDocument, pagehide/
 * unload/DOMContentLoaded/load) are emitted through agbLog() on the
 * AGB_LOG_EVT channel (AgbLog.h) so one run explains its own timeline;
 * AGB_EVT_LOG=0 silences them. Verbose plumbing (evaluate depth, listener
 * bookkeeping) stays behind AGB_EVT_DEBUG. */

/* Fires a synthetic event on the window/document listeners (used for
 * DOMContentLoaded and load, which jQuery's ready queue waits for). */
/* Dispatches a window event (DOMContentLoaded, load, ...) at the current
 * document's listeners. */
void dispatchWindowEvent(const char* type);

/* Same, for a known document: binds it first, so the event reaches that
 * document's own listeners and realm (the main frame's load can arrive while
 * the engine thread was left in a child frame's document). */
void dispatchWindowEventFor(void* document, const char* type);

/* Frame documents only: runs the frame's deferred modules and dispatches the
 * event on the frame's own window (per-frame realms), then restores the parent
 * binding. No-op for the main frame or when realms are disabled. */
void dispatchFrameDocumentEvent(void* document, const char* type);

/* A frame's viewport changed: fires `resize` at the page's own listeners.
 * WebCore dispatches its window listeners (HTML attribute handlers) itself;
 * addEventListener('resize') and window.onresize live in this runtime's
 * listener table and are only reached from here. */
void dispatchResizeEvent(void* document);

/* Fires a document-level event (selectionchange) at the listeners the page
 * registered on the document. Document is not an EventTargetNode in this tree,
 * so doc.addEventListener handlers live in this runtime's table. Called from
 * Frame::respondToChangedSelection. */
void dispatchDocumentEvent(void* document, const char* type);

/* The document is about to be replaced: fires the outgoing page's teardown
 * events (pagehide, visibilitychange to hidden, unload) at its own listeners
 * and stops its realm. Call it while the old document is still the current
 * one. */
void documentWillUnload(void);

/* A child frame's document is being replaced (its Frame stays): fires that
 * frame's pagehide/unload in its own realm, then drops the realm. No-op unless
 * per-frame realms are on and the document had one. `document` may be NULL. */
void frameDocumentWillUnload(void* document);

/* The host says this view is visible or not (tab switch, minimize). Updates
 * document.hidden / document.visibilityState and fires visibilitychange at the
 * current document. */
void setViewVisible(int visible);

/* Runs the pending requestAnimationFrame callbacks for the active view, if
 * this frame is due. No-op when the host marked the view hidden; callers run
 * it at frame start before layout/paint. */
void runAnimationFrames();

/* Runs the page's beforeunload guards (window.onbeforeunload /
 * addEventListener). Returns true when leaving must be confirmed and fills
 * `text` with the message to show. Called from Frame::shouldClose(). */
bool beforeUnloadGuard(std::string& text);

/* Starts a fresh realm for the next document. Call it before the new document
 * is parsed: every document gets its own JS world (globals, module registry,
 * timers). */
void beginNewRealm(void);

/* A frame was detached: drop its realm (the JS world of that frame goes away
 * with its document). No-op unless the frame had its own realm
 * (AGB_PER_FRAME_REALM). `document` may be NULL. */
void forgetFrameRealm(void* document);

/* Aborts whatever page script is running on this engine thread. Safe from
 * another thread (ant's interrupt registry is lock protected, R146): the
 * renderer process backend's watchdog thread uses it, and so does the in-process
 * watchdog when a navigation has to get through a stuck script. */
void interruptScripts(void);

} /* namespace AntRuntime */

#endif /* ANT_RUNTIME_H */
