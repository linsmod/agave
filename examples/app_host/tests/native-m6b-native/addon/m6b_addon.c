/* Minimal N-API test addon for M6b host.native. No headers from Node are
 * required: only the small N-API surface declared here is used. */
#include <stddef.h>

#ifndef NAPI_CDECL
#ifdef _WIN32
#define NAPI_CDECL __cdecl
#else
#define NAPI_CDECL
#endif
#endif

typedef struct napi_env__ *napi_env;
typedef struct napi_value__ *napi_value;
typedef struct napi_callback_info__ *napi_callback_info;
typedef int napi_status;
typedef napi_value(NAPI_CDECL *napi_callback)(napi_env env, napi_callback_info info);

#ifdef _WIN32
#define NAPI_EXPORT __declspec(dllexport)
#else
#define NAPI_EXPORT __attribute__((visibility("default")))
#endif

extern napi_status napi_create_string_utf8(napi_env env, const char *str, size_t length,
                                           napi_value *result);
extern napi_status napi_create_function(napi_env env, const char *utf8name, size_t length,
                                        napi_callback cb, void *data, napi_value *result);
extern napi_status napi_set_named_property(napi_env env, napi_value object,
                                           const char *utf8name, napi_value value);

static napi_value m6b_ping(napi_env env, napi_callback_info info)
{
    napi_value out = NULL;
    (void)info;
    if (napi_create_string_utf8(env, "pong", 4, &out) != 0)
        return NULL;
    return out;
}

NAPI_EXPORT napi_value napi_register_module_v1(napi_env env, napi_value exports)
{
    napi_value value = NULL;
    if (napi_create_string_utf8(env, "native-ok", 9, &value) == 0)
        (void)napi_set_named_property(env, exports, "value", value);

    napi_value fn = NULL;
    if (napi_create_function(env, "ping", 4, m6b_ping, NULL, &fn) == 0)
        (void)napi_set_named_property(env, exports, "ping", fn);
    return exports;
}