cmake_minimum_required(VERSION 3.16)

project(Agave LANGUAGES C CXX ASM HOMEPAGE_URL https://github.com/onecoolx/agave)

# The MSVC build relied on "#pragma comment(lib, ...)" inside the sources; with
# GCC/Clang on Windows the system libraries have to be listed explicitly.
if (WIN32 AND NOT MSVC)
    link_libraries(ws2_32 iphlpapi crypt32 advapi32 user32 gdi32 shell32 ole32 oleaut32 uuid)
    # zig's compiler-rt (linked last by the driver) expects the MinGW libmingwex
    # helpers (fp constants, copysignl, ...). Linking it fully collides with a few
    # symbols the vendored code also defines (gettimeofday), so tell lld to take
    # the first definition instead of erroring.
    link_libraries("C:/msys64/mingw64/lib/libmingwex.a")

endif()

set (CMAKE_CXX_STANDARD 98)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)

set(BUILD_SHARED_LIBS ON) # build shared library, OFF for static

set(PROJ_ROOT ${CMAKE_CURRENT_LIST_DIR})
set(PROJ_OUT ${CMAKE_CURRENT_BINARY_DIR})

set(VERSION_MAJOR 1)
set(VERSION_MINOR 0)
set(VERSION_MICRO 0)
set(VERSION_INFO ${VERSION_MAJOR}.${VERSION_MINOR}.${VERSION_MICRO})

if(POLICY CMP0135)
  cmake_policy(SET CMP0135 NEW)
endif()

if(POLICY CMP0114)
  cmake_policy(SET CMP0114 NEW)
endif()

if (NOT CMAKE_BUILD_TYPE)
	set(CMAKE_BUILD_TYPE Debug CACHE STRING "Build Type" FORCE)
endif()

option(OPT_USE_INTERNAL_LIBS "Build internal libs" ON)

include (${CMAKE_CURRENT_LIST_DIR}/build/configs.cmake)
include (${CMAKE_CURRENT_LIST_DIR}/build/defines.cmake)
include (${CMAKE_CURRENT_LIST_DIR}/3rdparty/3rdparty.cmake)
if (OPT_USE_INTERNAL_LIBS)
include (${CMAKE_CURRENT_LIST_DIR}/dist/allinone.cmake)
endif()

OPTION_MACRO_DEFINE(OPT_PNG_SUPPORT PNG_SUPPORT "Build support PNG image format." ON)
OPTION_MACRO_DEFINE(OPT_JPEG_SUPPORT JPEG_SUPPORT "Build support JPEG image format." ON)
OPTION_MACRO_DEFINE(OPT_WEBP_SUPPORT WEBP_SUPPORT "Build support WebP image format (vendored libwebp)." ON)
OPTION_MACRO_DEFINE(OPT_GIF_SUPPORT GIF_SUPPORT "Build support GIF image format." ON)
OPTION_MACRO_DEFINE(OPT_FILESYSTEM ENABLE_FILESYSTEM "Build support file system." ON)
OPTION_MACRO_DEFINE(OPT_FTPDIR ENABLE_FTPDIR "Build support list ftp dir." ON)
OPTION_MACRO_DEFINE(OPT_COOKIES ENABLE_COOKIES "Build cookie support." ON)
OPTION_MACRO_DEFINE(OPT_FILECOOKIE ENABLE_FILECOOKIE "Build file support with cookies." ON)
OPTION_MACRO_DEFINE(OPT_HTTPCACHE ENABLE_HTTPCACHE "Build http disk cache support." ON)
OPTION_MACRO_DEFINE(OPT_SSL ENABLE_SSL "Build with SSL support." ON)
OPTION_MACRO_DEFINE(OPT_AJAX ENABLE_AJAX "Build support ajax." ON)
OPTION_MACRO_DEFINE(OPT_SSLFILE ENABLE_SSLFILE "Build with file support with SSL." ON)
OPTION_MACRO_DEFINE(OPT_XML ENABLE_XML "Build XML support." ON)
OPTION_MACRO_DEFINE(OPT_SVG ENABLE_SVG "Build SVG support (ksvg2)." ON)
OPTION_MACRO_DEFINE(OPT_XSLT ENABLE_XSLT "Build XSLT support." ON)
OPTION_MACRO_DEFINE(OPT_XPATH ENABLE_XPATH "Build XPATH support." ON)
OPTION_MACRO_DEFINE(OPT_FOCUSRING FOCUSRING_DRAWING "Build support focus ring of owner drawing style." OFF)
OPTION_MACRO_DEFINE(OPT_BIG5_SUPPORT ENABLE_BIG5_SUPPORT "Build support charset BIG5." ON)
OPTION_MACRO_DEFINE(OPT_GBK_SUPPORT ENABLE_GBK_SUPPORT "Build support charset GBK." ON)
OPTION_MACRO_DEFINE(OPT_GB2312_SUPPORT ENABLE_GB2312_SUPPORT "Build support charset GB2312." ON)
OPTION_MACRO_DEFINE(OPT_EUCJP_SUPPORT ENABLE_EUCJP_SUPPORT "Build support charset EUCJP." ON)
OPTION_MACRO_DEFINE(OPT_EUCKR_SUPPORT ENABLE_EUCKR_SUPPORT "Build support charset EUCKR." ON)
OPTION_MACRO_DEFINE(OPT_SHIFTJIS_SUPPORT ENABLE_SHIFTJIS_SUPPORT "Build support charset SHIFTJIS." ON)

OPTION_MACRO_DEFINE(OPT_USE_KJS ENABLE_KJS "Build with KJS JavaScript engine." ON)
OPTION_MACRO_DEFINE(OPT_USE_QJS ENABLE_QJS "Build with QuickJS JavaScript engine." OFF)
OPTION_MACRO_DEFINE(OPT_JS_ANT ENABLE_ANTJS "Build with Ant JavaScript engine (antjsb.dll)." OFF)
set(OPT_NET_BACKEND "curl" CACHE STRING "Network backend: curl (bundled) or native (system stack)")

# quickjs is pulled in only when the QuickJS backend is selected (see 3rdparty.cmake)
if (OPT_USE_QJS)
include (${CMAKE_CURRENT_LIST_DIR}/3rdparty/quickjs.cmake)
endif()

include (${CMAKE_CURRENT_LIST_DIR}/src/src.cmake)
# agave_test is a demo host; it is only built together with the examples.
if (OPT_EXAMPLES)
include (${CMAKE_CURRENT_LIST_DIR}/test/test.cmake)
endif()

option(OPT_UNITTEST "Build unit tests" OFF)
if (OPT_UNITTEST)
enable_testing()
include (${CMAKE_CURRENT_LIST_DIR}/unit_tests/unit_tests.cmake)
endif()

option(OPT_EXAMPLES "Build examples" OFF)

# The touchweb example is the phone-style browser UI (examples/touchweb). It is
# built on its own so a desktop-only build does not have to compile ~50 extra
# sources plus sqlite and vgcl.
option(OPT_TOUCHWEB "Build the touchweb mobile browser example" OFF)
if (OPT_EXAMPLES OR OPT_TOUCHWEB)
include (${CMAKE_CURRENT_LIST_DIR}/examples/examples.cmake)
endif()

option(OPT_SHELL "Build the Win32 browser shell" OFF)
if (OPT_SHELL AND WIN32)
    # The Win32 control is part of libagave now: one DLL exports both the
    # MaCross engine API and the agave_webview_* control API.
    target_sources(${LIB_NAME} PRIVATE
        ${PROJ_ROOT}/src/webview_control/AgaveWebView.c
        ${PROJ_ROOT}/src/webview_control/AgaveWebViewOrigin.cpp
        ${PROJ_ROOT}/src/webview_control/AgwViewBackend.c
        ${PROJ_ROOT}/src/webview_control/AgwViewBackendProcess.c)
    set_source_files_properties(
        ${PROJ_ROOT}/src/webview_control/AgaveWebView.c
        ${PROJ_ROOT}/src/webview_control/AgaveWebViewOrigin.cpp
        PROPERTIES COMPILE_DEFINITIONS AGW_BUILD_DLL)
    target_link_libraries(${LIB_NAME} PRIVATE user32 gdi32)
    add_library(agave_webview ALIAS ${LIB_NAME})

    # The shell's UI is componentized: ui_theme (tokens/painter/icons),
    # ui_widgets (button/tab strip), ui_chrome (toolbar/find/status composition),
    # ui_menu (self-drawn menus) + ui_menu_host (layered popup), and shell_ops
    # (the OS seam). main.c keeps tabs/session/singleton/probe.
    add_executable(agave_shell WIN32
        ${PROJ_ROOT}/examples/browser_shell/main.c
        ${PROJ_ROOT}/examples/browser_shell/shell_ops.c
        ${PROJ_ROOT}/examples/browser_shell/ui_theme.c
        ${PROJ_ROOT}/examples/browser_shell/ui_widgets.c
        ${PROJ_ROOT}/examples/browser_shell/ui_chrome.c
        ${PROJ_ROOT}/examples/browser_shell/ui_menu.c
        ${PROJ_ROOT}/examples/browser_shell/ui_menu_host.c
        ${PROJ_ROOT}/examples/browser_shell/ui_tabsearch.c)
    target_include_directories(agave_shell PRIVATE ${PROJ_ROOT}/include ${PROJ_OUT}
                                                ${PROJ_ROOT}/examples/browser_shell)
    target_compile_definitions(agave_shell PRIVATE AGW_USE_DLL)
    # dist carries the vendored libpng/zlib: the probe writes --shot .png files
    # itself (libagave links dist privately, which does not reach an exe).
    # gdiplus is the antialiased painter (rounded pills, vector icons, text).
    target_link_libraries(agave_shell PRIVATE ${LIB_NAME} dist user32 gdi32 shell32 comdlg32 gdiplus)

    # Taskbar-pinnable launcher: starts agave_shell.exe next to it with
    # --backend process and forwards the arguments. Windows cannot pin a .bat,
    # and this bypasses SmartScreen's ShellExecute check for the unsigned shell.
    add_executable(agave_launcher WIN32 ${PROJ_ROOT}/examples/launcher/main.c)
    set_target_properties(agave_launcher PROPERTIES OUTPUT_NAME agave)
    target_link_libraries(agave_launcher PRIVATE user32)

    # Backend DLL for hosts that define their own view ABI (MiniShell's
    # AgaveViewOps). It exports agave_view_ops() and forwards every entry to the
    # agave_webview_* control API, which is how a host discovers what an external
    # engine can actually serve. Not used by agave_shell itself.
    add_library(agaveengine SHARED ${PROJ_ROOT}/examples/shell_backend/agave_engine.c)
    set_target_properties(agaveengine PROPERTIES OUTPUT_NAME agaveengine PREFIX "")
    target_compile_definitions(agaveengine PRIVATE AGW_USE_DLL)
    target_include_directories(agaveengine PRIVATE ${PROJ_ROOT}/include ${PROJ_OUT})
    target_link_libraries(agaveengine PRIVATE ${LIB_NAME} user32)

    # Diagnostic host for the same question the adapter raises: does eval() reach
    # the page through the control API? Prints every callback and exits non-zero
    # when the script never reported back.
    add_executable(agave_eval_probe ${PROJ_ROOT}/examples/shell_backend/agave_eval_probe.c)
    target_compile_definitions(agave_eval_probe PRIVATE AGW_USE_DLL)
    target_include_directories(agave_eval_probe PRIVATE ${PROJ_ROOT}/include ${PROJ_OUT})
    target_link_libraries(agave_eval_probe PRIVATE ${LIB_NAME} user32 gdi32)

    # Network comparison probes: the same GET through WinHTTP (the native
    # backend) and the bundled curl, so a machine-specific network difference
    # (proxy, TLS, HTTP/2, firewall) is visible without rebuilding the shell.
    add_executable(net_probe_winhttp WIN32 ${PROJ_ROOT}/examples/net_probe/winhttp_probe.c)
    target_link_libraries(net_probe_winhttp PRIVATE winhttp user32 shell32)
    add_executable(net_probe_curl WIN32 ${PROJ_ROOT}/examples/net_probe/curl_probe.c)
    target_include_directories(net_probe_curl PRIVATE ${PROJ_ROOT}/dist/include)
    target_compile_definitions(net_probe_curl PRIVATE CURL_STATICLIB)
    target_link_libraries(net_probe_curl PRIVATE dist user32 shell32 ws2_32 crypt32)

    # Engine side of the B2 process backend: one console process per view, no
    # window; the pixels land in the control's shared section (AgwViewIpc.h).
    add_executable(agave_render_host ${PROJ_ROOT}/examples/render_host/main.c)
    target_include_directories(agave_render_host PRIVATE ${PROJ_ROOT}/include ${PROJ_OUT})
    target_compile_definitions(agave_render_host PRIVATE AGW_USE_DLL)
    target_link_libraries(agave_render_host PRIVATE ${LIB_NAME} user32 gdi32 winmm)

    # S3 acceptance harness: two views in one host. One page spins in
    # while(true), the other must still answer - local serialises them, the
    # process backend does not.
    add_executable(agave_multiview_probe ${PROJ_ROOT}/examples/multiview_probe/main.c)
    target_include_directories(agave_multiview_probe PRIVATE ${PROJ_ROOT}/include ${PROJ_OUT})
    target_compile_definitions(agave_multiview_probe PRIVATE AGW_USE_DLL)
    target_link_libraries(agave_multiview_probe PRIVATE ${LIB_NAME} user32 gdi32)

# M0.5 engine hard-gate probe for the app_host native API plan: per-view
# injection, top-level-only realms, navigation policy/redirect rejection,
# async popup decision and postMessage source identity.
add_executable(agave_engine_gate_probe ${PROJ_ROOT}/examples/app_host/tests/engine_gate_probe.c)
target_include_directories(agave_engine_gate_probe PRIVATE ${PROJ_ROOT}/include ${PROJ_OUT})
target_compile_definitions(agave_engine_gate_probe PRIVATE AGW_USE_DLL)
target_link_libraries(agave_engine_gate_probe PRIVATE ${LIB_NAME} user32 gdi32)

    add_executable(agave_embed WIN32 ${PROJ_ROOT}/examples/embed_demo/main.c)
    target_include_directories(agave_embed PRIVATE ${PROJ_ROOT}/include ${PROJ_OUT})
    target_compile_definitions(agave_embed PRIVATE AGW_USE_DLL)
    target_link_libraries(agave_embed PRIVATE ${LIB_NAME} user32 gdi32)

    # Headless test host: renders into a memory buffer, prints title/progress/
    # timings and saves a BMP. This is what the perf and probe scripts run, and
    # it is the only way a page can report results back (via document.title).
    add_executable(agave_view_host ${PROJ_ROOT}/examples/view_host/main.cpp)
    target_include_directories(agave_view_host PRIVATE ${PROJ_ROOT}/include ${PROJ_OUT})
    target_link_libraries(agave_view_host PRIVATE ${LIB_NAME} user32 gdi32)

    # Generic application runtime host (Electron-style app shell): native
    # window + one WebView + a DOM-less Ant App Realm for the app's main entry.
    # Runtime JS (bootstrap/electron shim/view bridge) ships in app_runtime/.
    add_executable(agave_app WIN32
        ${PROJ_ROOT}/examples/app_host/main.cpp
        ${PROJ_ROOT}/examples/app_host/app_json.cpp
        ${PROJ_ROOT}/examples/app_host/app_manifest.cpp
        ${PROJ_ROOT}/examples/app_host/napi_forwarders.c
        ${PROJ_ROOT}/examples/app_host/agave_app.rc)
    target_include_directories(agave_app PRIVATE ${PROJ_ROOT}/include ${PROJ_OUT}
                                              ${PROJ_ROOT}/3rdparty/ant/include)
    target_compile_definitions(agave_app PRIVATE AGW_USE_DLL AGB_USE_DLL UNICODE _UNICODE)
    set_target_properties(agave_app PROPERTIES CXX_STANDARD 17 CXX_STANDARD_REQUIRED ON)
    target_link_libraries(agave_app PRIVATE ${LIB_NAME}
                          ${PROJ_ROOT}/3rdparty/ant/lib/antjsb.dll.a
                          dist user32 gdi32 shell32 ole32 gdiplus shlwapi bcrypt)
    # CMake's WIN32 target emits -mwindows, which zig's clang driver currently
    # leaves as a GUI-less Console subsystem. Pass the PE subsystem explicitly
    # so the host is a windowed app by default; --console enables a debug console.
    if (WIN32 AND NOT MSVC)
        target_link_options(agave_app PRIVATE "-Wl,--subsystem,windows")
    endif()
    # N-API addons built with napi-rs delay-load node.exe. When this host
    # (instead of node) loads them, Windows resolves the delayed imports from
    # the main module's export table; napi_forwarders.c re-exports antjsb's
    # napi_* entries from agave_app.exe.
    set(AGB_APP_RUNTIME_OUT ${PROJ_OUT}/app_runtime)
    set(AGB_APP_RUNTIME_FILES
        ${PROJ_ROOT}/examples/app_host/runtime/bootstrap.js
        ${PROJ_ROOT}/examples/app_host/runtime/electron.js
        ${PROJ_ROOT}/examples/app_host/runtime/view_bridge.js
        ${PROJ_ROOT}/examples/app_host/runtime/host/host.js)
    add_custom_command(
        OUTPUT ${AGB_APP_RUNTIME_OUT}/bootstrap.js
               ${AGB_APP_RUNTIME_OUT}/electron.js
               ${AGB_APP_RUNTIME_OUT}/view_bridge.js
               ${AGB_APP_RUNTIME_OUT}/host/host.js
        COMMAND ${CMAKE_COMMAND} -E make_directory ${AGB_APP_RUNTIME_OUT}
        COMMAND ${CMAKE_COMMAND} -E make_directory ${AGB_APP_RUNTIME_OUT}/host
        COMMAND ${CMAKE_COMMAND} -E copy_if_different
                ${PROJ_ROOT}/examples/app_host/runtime/bootstrap.js
                ${PROJ_ROOT}/examples/app_host/runtime/electron.js
                ${PROJ_ROOT}/examples/app_host/runtime/view_bridge.js
                ${AGB_APP_RUNTIME_OUT}/
        COMMAND ${CMAKE_COMMAND} -E copy_if_different
                ${PROJ_ROOT}/examples/app_host/runtime/host/host.js
                ${AGB_APP_RUNTIME_OUT}/host/host.js
        DEPENDS ${AGB_APP_RUNTIME_FILES}
        COMMENT "Copying agave_app runtime scripts"
        VERBATIM)
    add_custom_target(app_runtime ALL
        DEPENDS ${AGB_APP_RUNTIME_OUT}/bootstrap.js
                ${AGB_APP_RUNTIME_OUT}/electron.js
                ${AGB_APP_RUNTIME_OUT}/view_bridge.js
                ${AGB_APP_RUNTIME_OUT}/host/host.js)
    add_dependencies(agave_app app_runtime)
endif()


include(CheckIncludeFile)
check_include_file(stdint.h HAVE_STDINT_H)
check_include_file(stddef HAVE_STDDEF_H)
check_include_file(stdlib.h HAVE_STDLIB_H)
check_include_file(errno.h HAVE_ERRNO_H)
check_include_file(float.h HAVE_FLOAT_H)
check_include_file(fcntl.h HAVE_FCNTL_H)
check_include_file(string.h HAVE_STRING_H)
check_include_file(inttypes.h HAVE_INTTYPES_H)
check_include_file(limits.h HAVE_LIMITS_H)
check_include_file(memory.h HAVE_MEMORY_H)
check_include_file(unistd.h HAVE_UNISTD_H)
check_include_file(sys/time.h HAVE_SYS_TIME_H)
check_include_file(sys/types.h HAVE_SYS_TYPES_H)
check_include_file(sys/stat.h HAVE_SYS_STAT_H)

include(CheckFunctionExists)
check_function_exists(strcasecmp HAVE_STRCASECMP)
check_function_exists(strncasecmp HAVE_STRNCASECMP)
check_function_exists(ftime HAVE_FTIME)
check_function_exists(gettimeofday HAVE_GETTIMEOFDAY)
check_function_exists(mmap HAVE_MMAP)
check_function_exists(munmap HAVE_MUNMAP)

configure_file(
    "${PROJ_ROOT}/build/mconfig.h.in"
    "${PROJ_OUT}/mconfig.h"
)

# <wtf/Platform.h> is force-included for GCC/Clang builds and pulls in mconfig.h,
# so every target needs the generated header directory on its include path.
include_directories(${PROJ_OUT})

# polyfills.js is read at runtime from the directory of the running executable
# (loadPolyfills() in src/javascript/ant_backend/AntRuntime.cpp) instead of being
# compiled in, so it can be edited without relinking. Keep a fresh copy next to
# the binaries, otherwise every run prints
#   [agave] polyfills.js not found (set AGB_POLYFILLS to load one)
set(AGB_POLYFILLS ${PROJ_ROOT}/src/javascript/ant_backend/polyfills.js)
if (EXISTS ${AGB_POLYFILLS})
    add_custom_command(
        OUTPUT ${PROJ_OUT}/polyfills.js
        COMMAND ${CMAKE_COMMAND} -E copy_if_different ${AGB_POLYFILLS} ${PROJ_OUT}/polyfills.js
        DEPENDS ${AGB_POLYFILLS}
        COMMENT "Copying polyfills.js next to the binaries"
        VERBATIM)
    add_custom_target(polyfills ALL DEPENDS ${PROJ_OUT}/polyfills.js)
    foreach (agb_target agave_shell agave_embed agave_view_host agave_app touchweb)
        if (TARGET ${agb_target})
            add_dependencies(${agb_target} polyfills)
        endif()
    endforeach()
else()
    message(WARNING "polyfills.js not found at ${AGB_POLYFILLS}; pages will run without the DOM polyfills")
endif()

# prelude.js: the window bootstrap shims (window/document helpers, network and
# storage shims, event plumbing). Same deal as polyfills.js - loaded at runtime
# by loadPrelude(), so it can be edited without relinking. Missing file leaves
# pages without their globals, so it is copied next to every binary.
set(AGB_PRELUDE ${PROJ_ROOT}/src/javascript/ant_backend/prelude.js)
if (EXISTS ${AGB_PRELUDE})
    add_custom_command(
        OUTPUT ${PROJ_OUT}/prelude.js
        COMMAND ${CMAKE_COMMAND} -E copy_if_different ${AGB_PRELUDE} ${PROJ_OUT}/prelude.js
        DEPENDS ${AGB_PRELUDE}
        COMMENT "Copying prelude.js next to the binaries"
        VERBATIM)
    add_custom_target(prelude ALL DEPENDS ${PROJ_OUT}/prelude.js)
    foreach (agb_target agave_shell agave_embed agave_view_host agave_app touchweb)
        if (TARGET ${agb_target})
            add_dependencies(${agb_target} prelude)
        endif()
    endforeach()
else()
    message(WARNING "prelude.js not found at ${AGB_PRELUDE}; pages will run without the window shims")
endif()

# Fonts: the default family and the CJK fallback are Noto Sans SC, shipped in
# fonts/. The engine registers whatever *.ttf sits in <exedir>/fonts privately
# with GDI at startup (FontCachePS::registerBundledFonts), so the browser does
# not depend on the face being installed system-wide. Copy the directory next
# to the binaries; the .ttf files are ~10 MB each, copy_if_different per file
# keeps incremental builds cheap.
file(GLOB AGB_FONT_FILES ${PROJ_ROOT}/fonts/*.ttf)
if (AGB_FONT_FILES)
    set(AGB_FONT_OUTPUTS)
    foreach (agb_font ${AGB_FONT_FILES})
        get_filename_component(agb_font_name ${agb_font} NAME)
        add_custom_command(
            OUTPUT ${PROJ_OUT}/fonts/${agb_font_name}
            COMMAND ${CMAKE_COMMAND} -E make_directory ${PROJ_OUT}/fonts
            COMMAND ${CMAKE_COMMAND} -E copy_if_different ${agb_font} ${PROJ_OUT}/fonts/${agb_font_name}
            DEPENDS ${agb_font}
            COMMENT "Copying ${agb_font_name} next to the binaries"
            VERBATIM)
        list(APPEND AGB_FONT_OUTPUTS ${PROJ_OUT}/fonts/${agb_font_name})
    endforeach()
    add_custom_target(fonts ALL DEPENDS ${AGB_FONT_OUTPUTS})
    foreach (agb_target agave_shell agave_embed agave_view_host agave_app touchweb)
        if (TARGET ${agb_target})
            add_dependencies(${agb_target} fonts)
        endif()
    endforeach()
else()
    message(WARNING "no fonts/*.ttf found; the default Noto Sans SC family will be substituted by Microsoft YaHei")
endif()

# internal.js / downloads.html: the internal page runtime (agave://downloads).
# internal.js is evaluated only for an agave:// document (AntRuntime::
# bindDocument), downloads.html is served by WebView::loadUrl for
# agave://downloads. Both are runtime assets next to the binaries, like
# prelude.js, so they can be edited without relinking.
set(AGB_INTERNAL_JS ${PROJ_ROOT}/src/javascript/ant_backend/internal.js)
set(AGB_INTERNAL_HTML ${PROJ_ROOT}/src/webview/internal/downloads.html)
if (EXISTS ${AGB_INTERNAL_JS} AND EXISTS ${AGB_INTERNAL_HTML})
    add_custom_command(
        OUTPUT ${PROJ_OUT}/internal.js
        COMMAND ${CMAKE_COMMAND} -E copy_if_different ${AGB_INTERNAL_JS} ${PROJ_OUT}/internal.js
        DEPENDS ${AGB_INTERNAL_JS}
        COMMENT "Copying internal.js next to the binaries"
        VERBATIM)
    add_custom_command(
        OUTPUT ${PROJ_OUT}/downloads.html
        COMMAND ${CMAKE_COMMAND} -E copy_if_different ${AGB_INTERNAL_HTML} ${PROJ_OUT}/downloads.html
        DEPENDS ${AGB_INTERNAL_HTML}
        COMMENT "Copying downloads.html next to the binaries"
        VERBATIM)
    add_custom_target(internalpages ALL DEPENDS ${PROJ_OUT}/internal.js ${PROJ_OUT}/downloads.html)
    foreach (agb_target agave_shell agave_embed agave_view_host agave_app touchweb)
        if (TARGET ${agb_target})
            add_dependencies(${agb_target} internalpages)
        endif()
    endforeach()
else()
    message(WARNING "internal.js / downloads.html not found; agave://downloads will be blank")
endif()

# Injected diagnostics: inspector.js (the hover element inspector) and the
# vendored vConsole bundle are read and evaluated by the shell on demand
# (context menu / "=" menu). Ship them next to the binaries like prelude.js so
# the menu works from the build directory without any install step.
set(AGB_INJECT_ASSETS "")
foreach (agb_asset
         ${PROJ_ROOT}/src/javascript/ant_backend/inspector.js
         ${PROJ_ROOT}/src/javascript/ant_backend/vendor/vconsole.min.js)
    if (EXISTS ${agb_asset})
        get_filename_component(agb_asset_name ${agb_asset} NAME)
        add_custom_command(
            OUTPUT ${PROJ_OUT}/${agb_asset_name}
            COMMAND ${CMAKE_COMMAND} -E copy_if_different ${agb_asset} ${PROJ_OUT}/${agb_asset_name}
            DEPENDS ${agb_asset}
            COMMENT "Copying ${agb_asset_name} next to the binaries"
            VERBATIM)
        list(APPEND AGB_INJECT_ASSETS ${PROJ_OUT}/${agb_asset_name})
    endif()
endforeach()
if (AGB_INJECT_ASSETS)
    add_custom_target(injectassets ALL DEPENDS ${AGB_INJECT_ASSETS})
    foreach (agb_target agave_shell agave_embed agave_view_host agave_app touchweb)
        if (TARGET ${agb_target})
            add_dependencies(${agb_target} injectassets)
        endif()
    endforeach()
endif()
