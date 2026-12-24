/* Auto-generated from 3rdparty/ant/lib/antjsb.dll.a (napi_* exports).
 *
 * Some N-API addons (napi-rs) delay-load node.exe; when agave_app loads
 * them, Windows resolves the delayed N-API imports from the main module's
 * export table. Each function below is exported under the plain napi_*
 * name and tail-jumps to antjsb.dll's implementation (looked up at start).
 * Pointers are resolved dynamically so the import archive's napi_* thunks
 * are not pulled in (they would collide with these exports).
 */
#include <windows.h>

static void* agave_fwd_ptr_napi_acquire_threadsafe_function;
static void* agave_fwd_ptr_napi_add_env_cleanup_hook;
static void* agave_fwd_ptr_napi_add_finalizer;
static void* agave_fwd_ptr_napi_adjust_external_memory;
static void* agave_fwd_ptr_napi_async_destroy;
static void* agave_fwd_ptr_napi_async_init;
static void* agave_fwd_ptr_napi_call_function;
static void* agave_fwd_ptr_napi_call_threadsafe_function;
static void* agave_fwd_ptr_napi_cancel_async_work;
static void* agave_fwd_ptr_napi_close_callback_scope;
static void* agave_fwd_ptr_napi_close_escapable_handle_scope;
static void* agave_fwd_ptr_napi_close_handle_scope;
static void* agave_fwd_ptr_napi_coerce_to_bool;
static void* agave_fwd_ptr_napi_coerce_to_number;
static void* agave_fwd_ptr_napi_coerce_to_object;
static void* agave_fwd_ptr_napi_coerce_to_string;
static void* agave_fwd_ptr_napi_create_array;
static void* agave_fwd_ptr_napi_create_array_with_length;
static void* agave_fwd_ptr_napi_create_arraybuffer;
static void* agave_fwd_ptr_napi_create_async_work;
static void* agave_fwd_ptr_napi_create_bigint_int64;
static void* agave_fwd_ptr_napi_create_bigint_uint64;
static void* agave_fwd_ptr_napi_create_bigint_words;
static void* agave_fwd_ptr_napi_create_buffer;
static void* agave_fwd_ptr_napi_create_buffer_copy;
static void* agave_fwd_ptr_napi_create_date;
static void* agave_fwd_ptr_napi_create_double;
static void* agave_fwd_ptr_napi_create_error;
static void* agave_fwd_ptr_napi_create_external;
static void* agave_fwd_ptr_napi_create_external_arraybuffer;
static void* agave_fwd_ptr_napi_create_external_buffer;
static void* agave_fwd_ptr_napi_create_function;
static void* agave_fwd_ptr_napi_create_int32;
static void* agave_fwd_ptr_napi_create_int64;
static void* agave_fwd_ptr_napi_create_object;
static void* agave_fwd_ptr_napi_create_promise;
static void* agave_fwd_ptr_napi_create_range_error;
static void* agave_fwd_ptr_napi_create_reference;
static void* agave_fwd_ptr_napi_create_string_latin1;
static void* agave_fwd_ptr_napi_create_string_utf8;
static void* agave_fwd_ptr_napi_create_symbol;
static void* agave_fwd_ptr_napi_create_threadsafe_function;
static void* agave_fwd_ptr_napi_create_type_error;
static void* agave_fwd_ptr_napi_create_typedarray;
static void* agave_fwd_ptr_napi_create_uint32;
static void* agave_fwd_ptr_napi_define_class;
static void* agave_fwd_ptr_napi_define_properties;
static void* agave_fwd_ptr_napi_delete_async_work;
static void* agave_fwd_ptr_napi_delete_element;
static void* agave_fwd_ptr_napi_delete_property;
static void* agave_fwd_ptr_napi_delete_reference;
static void* agave_fwd_ptr_napi_escape_handle;
static void* agave_fwd_ptr_napi_fatal_error;
static void* agave_fwd_ptr_napi_fatal_exception;
static void* agave_fwd_ptr_napi_get_all_property_names;
static void* agave_fwd_ptr_napi_get_and_clear_last_exception;
static void* agave_fwd_ptr_napi_get_array_length;
static void* agave_fwd_ptr_napi_get_arraybuffer_info;
static void* agave_fwd_ptr_napi_get_boolean;
static void* agave_fwd_ptr_napi_get_buffer_info;
static void* agave_fwd_ptr_napi_get_cb_info;
static void* agave_fwd_ptr_napi_get_date_value;
static void* agave_fwd_ptr_napi_get_element;
static void* agave_fwd_ptr_napi_get_global;
static void* agave_fwd_ptr_napi_get_instance_data;
static void* agave_fwd_ptr_napi_get_last_error_info;
static void* agave_fwd_ptr_napi_get_named_property;
static void* agave_fwd_ptr_napi_get_new_target;
static void* agave_fwd_ptr_napi_get_node_version;
static void* agave_fwd_ptr_napi_get_null;
static void* agave_fwd_ptr_napi_get_property;
static void* agave_fwd_ptr_napi_get_property_names;
static void* agave_fwd_ptr_napi_get_prototype;
static void* agave_fwd_ptr_napi_get_reference_value;
static void* agave_fwd_ptr_napi_get_threadsafe_function_context;
static void* agave_fwd_ptr_napi_get_typedarray_info;
static void* agave_fwd_ptr_napi_get_undefined;
static void* agave_fwd_ptr_napi_get_uv_event_loop;
static void* agave_fwd_ptr_napi_get_value_bigint_int64;
static void* agave_fwd_ptr_napi_get_value_bigint_uint64;
static void* agave_fwd_ptr_napi_get_value_bigint_words;
static void* agave_fwd_ptr_napi_get_value_bool;
static void* agave_fwd_ptr_napi_get_value_double;
static void* agave_fwd_ptr_napi_get_value_external;
static void* agave_fwd_ptr_napi_get_value_int32;
static void* agave_fwd_ptr_napi_get_value_int64;
static void* agave_fwd_ptr_napi_get_value_string_latin1;
static void* agave_fwd_ptr_napi_get_value_string_utf16;
static void* agave_fwd_ptr_napi_get_value_string_utf8;
static void* agave_fwd_ptr_napi_get_value_uint32;
static void* agave_fwd_ptr_napi_get_version;
static void* agave_fwd_ptr_napi_has_element;
static void* agave_fwd_ptr_napi_has_named_property;
static void* agave_fwd_ptr_napi_has_own_property;
static void* agave_fwd_ptr_napi_has_property;
static void* agave_fwd_ptr_napi_instanceof;
static void* agave_fwd_ptr_napi_is_array;
static void* agave_fwd_ptr_napi_is_arraybuffer;
static void* agave_fwd_ptr_napi_is_buffer;
static void* agave_fwd_ptr_napi_is_dataview;
static void* agave_fwd_ptr_napi_is_date;
static void* agave_fwd_ptr_napi_is_error;
static void* agave_fwd_ptr_napi_is_exception_pending;
static void* agave_fwd_ptr_napi_is_promise;
static void* agave_fwd_ptr_napi_is_typedarray;
static void* agave_fwd_ptr_napi_make_callback;
static void* agave_fwd_ptr_napi_module_register;
static void* agave_fwd_ptr_napi_new_instance;
static void* agave_fwd_ptr_napi_open_callback_scope;
static void* agave_fwd_ptr_napi_open_escapable_handle_scope;
static void* agave_fwd_ptr_napi_open_handle_scope;
static void* agave_fwd_ptr_napi_queue_async_work;
static void* agave_fwd_ptr_napi_ref_threadsafe_function;
static void* agave_fwd_ptr_napi_reference_ref;
static void* agave_fwd_ptr_napi_reference_unref;
static void* agave_fwd_ptr_napi_reject_deferred;
static void* agave_fwd_ptr_napi_release_threadsafe_function;
static void* agave_fwd_ptr_napi_remove_env_cleanup_hook;
static void* agave_fwd_ptr_napi_remove_wrap;
static void* agave_fwd_ptr_napi_resolve_deferred;
static void* agave_fwd_ptr_napi_run_script;
static void* agave_fwd_ptr_napi_set_element;
static void* agave_fwd_ptr_napi_set_instance_data;
static void* agave_fwd_ptr_napi_set_named_property;
static void* agave_fwd_ptr_napi_set_property;
static void* agave_fwd_ptr_napi_strict_equals;
static void* agave_fwd_ptr_napi_throw;
static void* agave_fwd_ptr_napi_throw_error;
static void* agave_fwd_ptr_napi_throw_range_error;
static void* agave_fwd_ptr_napi_throw_type_error;
static void* agave_fwd_ptr_napi_typeof;
static void* agave_fwd_ptr_napi_unref_threadsafe_function;
static void* agave_fwd_ptr_napi_unwrap;
static void* agave_fwd_ptr_napi_wrap;

__declspec(dllexport) __attribute__((naked)) void napi_acquire_threadsafe_function(void) {
  __asm__ __volatile__("jmp *agave_fwd_ptr_napi_acquire_threadsafe_function(%rip)");
}
__declspec(dllexport) __attribute__((naked)) void napi_add_env_cleanup_hook(void) {
  __asm__ __volatile__("jmp *agave_fwd_ptr_napi_add_env_cleanup_hook(%rip)");
}
__declspec(dllexport) __attribute__((naked)) void napi_add_finalizer(void) {
  __asm__ __volatile__("jmp *agave_fwd_ptr_napi_add_finalizer(%rip)");
}
__declspec(dllexport) __attribute__((naked)) void napi_adjust_external_memory(void) {
  __asm__ __volatile__("jmp *agave_fwd_ptr_napi_adjust_external_memory(%rip)");
}
__declspec(dllexport) __attribute__((naked)) void napi_async_destroy(void) {
  __asm__ __volatile__("jmp *agave_fwd_ptr_napi_async_destroy(%rip)");
}
__declspec(dllexport) __attribute__((naked)) void napi_async_init(void) {
  __asm__ __volatile__("jmp *agave_fwd_ptr_napi_async_init(%rip)");
}
__declspec(dllexport) __attribute__((naked)) void napi_call_function(void) {
  __asm__ __volatile__("jmp *agave_fwd_ptr_napi_call_function(%rip)");
}
__declspec(dllexport) __attribute__((naked)) void napi_call_threadsafe_function(void) {
  __asm__ __volatile__("jmp *agave_fwd_ptr_napi_call_threadsafe_function(%rip)");
}
__declspec(dllexport) __attribute__((naked)) void napi_cancel_async_work(void) {
  __asm__ __volatile__("jmp *agave_fwd_ptr_napi_cancel_async_work(%rip)");
}
__declspec(dllexport) __attribute__((naked)) void napi_close_callback_scope(void) {
  __asm__ __volatile__("jmp *agave_fwd_ptr_napi_close_callback_scope(%rip)");
}
__declspec(dllexport) __attribute__((naked)) void napi_close_escapable_handle_scope(void) {
  __asm__ __volatile__("jmp *agave_fwd_ptr_napi_close_escapable_handle_scope(%rip)");
}
__declspec(dllexport) __attribute__((naked)) void napi_close_handle_scope(void) {
  __asm__ __volatile__("jmp *agave_fwd_ptr_napi_close_handle_scope(%rip)");
}
__declspec(dllexport) __attribute__((naked)) void napi_coerce_to_bool(void) {
  __asm__ __volatile__("jmp *agave_fwd_ptr_napi_coerce_to_bool(%rip)");
}
__declspec(dllexport) __attribute__((naked)) void napi_coerce_to_number(void) {
  __asm__ __volatile__("jmp *agave_fwd_ptr_napi_coerce_to_number(%rip)");
}
__declspec(dllexport) __attribute__((naked)) void napi_coerce_to_object(void) {
  __asm__ __volatile__("jmp *agave_fwd_ptr_napi_coerce_to_object(%rip)");
}
__declspec(dllexport) __attribute__((naked)) void napi_coerce_to_string(void) {
  __asm__ __volatile__("jmp *agave_fwd_ptr_napi_coerce_to_string(%rip)");
}
__declspec(dllexport) __attribute__((naked)) void napi_create_array(void) {
  __asm__ __volatile__("jmp *agave_fwd_ptr_napi_create_array(%rip)");
}
__declspec(dllexport) __attribute__((naked)) void napi_create_array_with_length(void) {
  __asm__ __volatile__("jmp *agave_fwd_ptr_napi_create_array_with_length(%rip)");
}
__declspec(dllexport) __attribute__((naked)) void napi_create_arraybuffer(void) {
  __asm__ __volatile__("jmp *agave_fwd_ptr_napi_create_arraybuffer(%rip)");
}
__declspec(dllexport) __attribute__((naked)) void napi_create_async_work(void) {
  __asm__ __volatile__("jmp *agave_fwd_ptr_napi_create_async_work(%rip)");
}
__declspec(dllexport) __attribute__((naked)) void napi_create_bigint_int64(void) {
  __asm__ __volatile__("jmp *agave_fwd_ptr_napi_create_bigint_int64(%rip)");
}
__declspec(dllexport) __attribute__((naked)) void napi_create_bigint_uint64(void) {
  __asm__ __volatile__("jmp *agave_fwd_ptr_napi_create_bigint_uint64(%rip)");
}
__declspec(dllexport) __attribute__((naked)) void napi_create_bigint_words(void) {
  __asm__ __volatile__("jmp *agave_fwd_ptr_napi_create_bigint_words(%rip)");
}
__declspec(dllexport) __attribute__((naked)) void napi_create_buffer(void) {
  __asm__ __volatile__("jmp *agave_fwd_ptr_napi_create_buffer(%rip)");
}
__declspec(dllexport) __attribute__((naked)) void napi_create_buffer_copy(void) {
  __asm__ __volatile__("jmp *agave_fwd_ptr_napi_create_buffer_copy(%rip)");
}
__declspec(dllexport) __attribute__((naked)) void napi_create_date(void) {
  __asm__ __volatile__("jmp *agave_fwd_ptr_napi_create_date(%rip)");
}
__declspec(dllexport) __attribute__((naked)) void napi_create_double(void) {
  __asm__ __volatile__("jmp *agave_fwd_ptr_napi_create_double(%rip)");
}
__declspec(dllexport) __attribute__((naked)) void napi_create_error(void) {
  __asm__ __volatile__("jmp *agave_fwd_ptr_napi_create_error(%rip)");
}
__declspec(dllexport) __attribute__((naked)) void napi_create_external(void) {
  __asm__ __volatile__("jmp *agave_fwd_ptr_napi_create_external(%rip)");
}
__declspec(dllexport) __attribute__((naked)) void napi_create_external_arraybuffer(void) {
  __asm__ __volatile__("jmp *agave_fwd_ptr_napi_create_external_arraybuffer(%rip)");
}
__declspec(dllexport) __attribute__((naked)) void napi_create_external_buffer(void) {
  __asm__ __volatile__("jmp *agave_fwd_ptr_napi_create_external_buffer(%rip)");
}
__declspec(dllexport) __attribute__((naked)) void napi_create_function(void) {
  __asm__ __volatile__("jmp *agave_fwd_ptr_napi_create_function(%rip)");
}
__declspec(dllexport) __attribute__((naked)) void napi_create_int32(void) {
  __asm__ __volatile__("jmp *agave_fwd_ptr_napi_create_int32(%rip)");
}
__declspec(dllexport) __attribute__((naked)) void napi_create_int64(void) {
  __asm__ __volatile__("jmp *agave_fwd_ptr_napi_create_int64(%rip)");
}
__declspec(dllexport) __attribute__((naked)) void napi_create_object(void) {
  __asm__ __volatile__("jmp *agave_fwd_ptr_napi_create_object(%rip)");
}
__declspec(dllexport) __attribute__((naked)) void napi_create_promise(void) {
  __asm__ __volatile__("jmp *agave_fwd_ptr_napi_create_promise(%rip)");
}
__declspec(dllexport) __attribute__((naked)) void napi_create_range_error(void) {
  __asm__ __volatile__("jmp *agave_fwd_ptr_napi_create_range_error(%rip)");
}
__declspec(dllexport) __attribute__((naked)) void napi_create_reference(void) {
  __asm__ __volatile__("jmp *agave_fwd_ptr_napi_create_reference(%rip)");
}
__declspec(dllexport) __attribute__((naked)) void napi_create_string_latin1(void) {
  __asm__ __volatile__("jmp *agave_fwd_ptr_napi_create_string_latin1(%rip)");
}
__declspec(dllexport) __attribute__((naked)) void napi_create_string_utf8(void) {
  __asm__ __volatile__("jmp *agave_fwd_ptr_napi_create_string_utf8(%rip)");
}
__declspec(dllexport) __attribute__((naked)) void napi_create_symbol(void) {
  __asm__ __volatile__("jmp *agave_fwd_ptr_napi_create_symbol(%rip)");
}
__declspec(dllexport) __attribute__((naked)) void napi_create_threadsafe_function(void) {
  __asm__ __volatile__("jmp *agave_fwd_ptr_napi_create_threadsafe_function(%rip)");
}
__declspec(dllexport) __attribute__((naked)) void napi_create_type_error(void) {
  __asm__ __volatile__("jmp *agave_fwd_ptr_napi_create_type_error(%rip)");
}
__declspec(dllexport) __attribute__((naked)) void napi_create_typedarray(void) {
  __asm__ __volatile__("jmp *agave_fwd_ptr_napi_create_typedarray(%rip)");
}
__declspec(dllexport) __attribute__((naked)) void napi_create_uint32(void) {
  __asm__ __volatile__("jmp *agave_fwd_ptr_napi_create_uint32(%rip)");
}
__declspec(dllexport) __attribute__((naked)) void napi_define_class(void) {
  __asm__ __volatile__("jmp *agave_fwd_ptr_napi_define_class(%rip)");
}
__declspec(dllexport) __attribute__((naked)) void napi_define_properties(void) {
  __asm__ __volatile__("jmp *agave_fwd_ptr_napi_define_properties(%rip)");
}
__declspec(dllexport) __attribute__((naked)) void napi_delete_async_work(void) {
  __asm__ __volatile__("jmp *agave_fwd_ptr_napi_delete_async_work(%rip)");
}
__declspec(dllexport) __attribute__((naked)) void napi_delete_element(void) {
  __asm__ __volatile__("jmp *agave_fwd_ptr_napi_delete_element(%rip)");
}
__declspec(dllexport) __attribute__((naked)) void napi_delete_property(void) {
  __asm__ __volatile__("jmp *agave_fwd_ptr_napi_delete_property(%rip)");
}
__declspec(dllexport) __attribute__((naked)) void napi_delete_reference(void) {
  __asm__ __volatile__("jmp *agave_fwd_ptr_napi_delete_reference(%rip)");
}
__declspec(dllexport) __attribute__((naked)) void napi_escape_handle(void) {
  __asm__ __volatile__("jmp *agave_fwd_ptr_napi_escape_handle(%rip)");
}
__declspec(dllexport) __attribute__((naked)) void napi_fatal_error(void) {
  __asm__ __volatile__("jmp *agave_fwd_ptr_napi_fatal_error(%rip)");
}
__declspec(dllexport) __attribute__((naked)) void napi_fatal_exception(void) {
  __asm__ __volatile__("jmp *agave_fwd_ptr_napi_fatal_exception(%rip)");
}
__declspec(dllexport) __attribute__((naked)) void napi_get_all_property_names(void) {
  __asm__ __volatile__("jmp *agave_fwd_ptr_napi_get_all_property_names(%rip)");
}
__declspec(dllexport) __attribute__((naked)) void napi_get_and_clear_last_exception(void) {
  __asm__ __volatile__("jmp *agave_fwd_ptr_napi_get_and_clear_last_exception(%rip)");
}
__declspec(dllexport) __attribute__((naked)) void napi_get_array_length(void) {
  __asm__ __volatile__("jmp *agave_fwd_ptr_napi_get_array_length(%rip)");
}
__declspec(dllexport) __attribute__((naked)) void napi_get_arraybuffer_info(void) {
  __asm__ __volatile__("jmp *agave_fwd_ptr_napi_get_arraybuffer_info(%rip)");
}
__declspec(dllexport) __attribute__((naked)) void napi_get_boolean(void) {
  __asm__ __volatile__("jmp *agave_fwd_ptr_napi_get_boolean(%rip)");
}
__declspec(dllexport) __attribute__((naked)) void napi_get_buffer_info(void) {
  __asm__ __volatile__("jmp *agave_fwd_ptr_napi_get_buffer_info(%rip)");
}
__declspec(dllexport) __attribute__((naked)) void napi_get_cb_info(void) {
  __asm__ __volatile__("jmp *agave_fwd_ptr_napi_get_cb_info(%rip)");
}
__declspec(dllexport) __attribute__((naked)) void napi_get_date_value(void) {
  __asm__ __volatile__("jmp *agave_fwd_ptr_napi_get_date_value(%rip)");
}
__declspec(dllexport) __attribute__((naked)) void napi_get_element(void) {
  __asm__ __volatile__("jmp *agave_fwd_ptr_napi_get_element(%rip)");
}
__declspec(dllexport) __attribute__((naked)) void napi_get_global(void) {
  __asm__ __volatile__("jmp *agave_fwd_ptr_napi_get_global(%rip)");
}
__declspec(dllexport) __attribute__((naked)) void napi_get_instance_data(void) {
  __asm__ __volatile__("jmp *agave_fwd_ptr_napi_get_instance_data(%rip)");
}
__declspec(dllexport) __attribute__((naked)) void napi_get_last_error_info(void) {
  __asm__ __volatile__("jmp *agave_fwd_ptr_napi_get_last_error_info(%rip)");
}
__declspec(dllexport) __attribute__((naked)) void napi_get_named_property(void) {
  __asm__ __volatile__("jmp *agave_fwd_ptr_napi_get_named_property(%rip)");
}
__declspec(dllexport) __attribute__((naked)) void napi_get_new_target(void) {
  __asm__ __volatile__("jmp *agave_fwd_ptr_napi_get_new_target(%rip)");
}
__declspec(dllexport) __attribute__((naked)) void napi_get_node_version(void) {
  __asm__ __volatile__("jmp *agave_fwd_ptr_napi_get_node_version(%rip)");
}
__declspec(dllexport) __attribute__((naked)) void napi_get_null(void) {
  __asm__ __volatile__("jmp *agave_fwd_ptr_napi_get_null(%rip)");
}
__declspec(dllexport) __attribute__((naked)) void napi_get_property(void) {
  __asm__ __volatile__("jmp *agave_fwd_ptr_napi_get_property(%rip)");
}
__declspec(dllexport) __attribute__((naked)) void napi_get_property_names(void) {
  __asm__ __volatile__("jmp *agave_fwd_ptr_napi_get_property_names(%rip)");
}
__declspec(dllexport) __attribute__((naked)) void napi_get_prototype(void) {
  __asm__ __volatile__("jmp *agave_fwd_ptr_napi_get_prototype(%rip)");
}
__declspec(dllexport) __attribute__((naked)) void napi_get_reference_value(void) {
  __asm__ __volatile__("jmp *agave_fwd_ptr_napi_get_reference_value(%rip)");
}
__declspec(dllexport) __attribute__((naked)) void napi_get_threadsafe_function_context(void) {
  __asm__ __volatile__("jmp *agave_fwd_ptr_napi_get_threadsafe_function_context(%rip)");
}
__declspec(dllexport) __attribute__((naked)) void napi_get_typedarray_info(void) {
  __asm__ __volatile__("jmp *agave_fwd_ptr_napi_get_typedarray_info(%rip)");
}
__declspec(dllexport) __attribute__((naked)) void napi_get_undefined(void) {
  __asm__ __volatile__("jmp *agave_fwd_ptr_napi_get_undefined(%rip)");
}
__declspec(dllexport) __attribute__((naked)) void napi_get_uv_event_loop(void) {
  __asm__ __volatile__("jmp *agave_fwd_ptr_napi_get_uv_event_loop(%rip)");
}
__declspec(dllexport) __attribute__((naked)) void napi_get_value_bigint_int64(void) {
  __asm__ __volatile__("jmp *agave_fwd_ptr_napi_get_value_bigint_int64(%rip)");
}
__declspec(dllexport) __attribute__((naked)) void napi_get_value_bigint_uint64(void) {
  __asm__ __volatile__("jmp *agave_fwd_ptr_napi_get_value_bigint_uint64(%rip)");
}
__declspec(dllexport) __attribute__((naked)) void napi_get_value_bigint_words(void) {
  __asm__ __volatile__("jmp *agave_fwd_ptr_napi_get_value_bigint_words(%rip)");
}
__declspec(dllexport) __attribute__((naked)) void napi_get_value_bool(void) {
  __asm__ __volatile__("jmp *agave_fwd_ptr_napi_get_value_bool(%rip)");
}
__declspec(dllexport) __attribute__((naked)) void napi_get_value_double(void) {
  __asm__ __volatile__("jmp *agave_fwd_ptr_napi_get_value_double(%rip)");
}
__declspec(dllexport) __attribute__((naked)) void napi_get_value_external(void) {
  __asm__ __volatile__("jmp *agave_fwd_ptr_napi_get_value_external(%rip)");
}
__declspec(dllexport) __attribute__((naked)) void napi_get_value_int32(void) {
  __asm__ __volatile__("jmp *agave_fwd_ptr_napi_get_value_int32(%rip)");
}
__declspec(dllexport) __attribute__((naked)) void napi_get_value_int64(void) {
  __asm__ __volatile__("jmp *agave_fwd_ptr_napi_get_value_int64(%rip)");
}
__declspec(dllexport) __attribute__((naked)) void napi_get_value_string_latin1(void) {
  __asm__ __volatile__("jmp *agave_fwd_ptr_napi_get_value_string_latin1(%rip)");
}
__declspec(dllexport) __attribute__((naked)) void napi_get_value_string_utf16(void) {
  __asm__ __volatile__("jmp *agave_fwd_ptr_napi_get_value_string_utf16(%rip)");
}
__declspec(dllexport) __attribute__((naked)) void napi_get_value_string_utf8(void) {
  __asm__ __volatile__("jmp *agave_fwd_ptr_napi_get_value_string_utf8(%rip)");
}
__declspec(dllexport) __attribute__((naked)) void napi_get_value_uint32(void) {
  __asm__ __volatile__("jmp *agave_fwd_ptr_napi_get_value_uint32(%rip)");
}
__declspec(dllexport) __attribute__((naked)) void napi_get_version(void) {
  __asm__ __volatile__("jmp *agave_fwd_ptr_napi_get_version(%rip)");
}
__declspec(dllexport) __attribute__((naked)) void napi_has_element(void) {
  __asm__ __volatile__("jmp *agave_fwd_ptr_napi_has_element(%rip)");
}
__declspec(dllexport) __attribute__((naked)) void napi_has_named_property(void) {
  __asm__ __volatile__("jmp *agave_fwd_ptr_napi_has_named_property(%rip)");
}
__declspec(dllexport) __attribute__((naked)) void napi_has_own_property(void) {
  __asm__ __volatile__("jmp *agave_fwd_ptr_napi_has_own_property(%rip)");
}
__declspec(dllexport) __attribute__((naked)) void napi_has_property(void) {
  __asm__ __volatile__("jmp *agave_fwd_ptr_napi_has_property(%rip)");
}
__declspec(dllexport) __attribute__((naked)) void napi_instanceof(void) {
  __asm__ __volatile__("jmp *agave_fwd_ptr_napi_instanceof(%rip)");
}
__declspec(dllexport) __attribute__((naked)) void napi_is_array(void) {
  __asm__ __volatile__("jmp *agave_fwd_ptr_napi_is_array(%rip)");
}
__declspec(dllexport) __attribute__((naked)) void napi_is_arraybuffer(void) {
  __asm__ __volatile__("jmp *agave_fwd_ptr_napi_is_arraybuffer(%rip)");
}
__declspec(dllexport) __attribute__((naked)) void napi_is_buffer(void) {
  __asm__ __volatile__("jmp *agave_fwd_ptr_napi_is_buffer(%rip)");
}
__declspec(dllexport) __attribute__((naked)) void napi_is_dataview(void) {
  __asm__ __volatile__("jmp *agave_fwd_ptr_napi_is_dataview(%rip)");
}
__declspec(dllexport) __attribute__((naked)) void napi_is_date(void) {
  __asm__ __volatile__("jmp *agave_fwd_ptr_napi_is_date(%rip)");
}
__declspec(dllexport) __attribute__((naked)) void napi_is_error(void) {
  __asm__ __volatile__("jmp *agave_fwd_ptr_napi_is_error(%rip)");
}
__declspec(dllexport) __attribute__((naked)) void napi_is_exception_pending(void) {
  __asm__ __volatile__("jmp *agave_fwd_ptr_napi_is_exception_pending(%rip)");
}
__declspec(dllexport) __attribute__((naked)) void napi_is_promise(void) {
  __asm__ __volatile__("jmp *agave_fwd_ptr_napi_is_promise(%rip)");
}
__declspec(dllexport) __attribute__((naked)) void napi_is_typedarray(void) {
  __asm__ __volatile__("jmp *agave_fwd_ptr_napi_is_typedarray(%rip)");
}
__declspec(dllexport) __attribute__((naked)) void napi_make_callback(void) {
  __asm__ __volatile__("jmp *agave_fwd_ptr_napi_make_callback(%rip)");
}
__declspec(dllexport) __attribute__((naked)) void napi_module_register(void) {
  __asm__ __volatile__("jmp *agave_fwd_ptr_napi_module_register(%rip)");
}
__declspec(dllexport) __attribute__((naked)) void napi_new_instance(void) {
  __asm__ __volatile__("jmp *agave_fwd_ptr_napi_new_instance(%rip)");
}
__declspec(dllexport) __attribute__((naked)) void napi_open_callback_scope(void) {
  __asm__ __volatile__("jmp *agave_fwd_ptr_napi_open_callback_scope(%rip)");
}
__declspec(dllexport) __attribute__((naked)) void napi_open_escapable_handle_scope(void) {
  __asm__ __volatile__("jmp *agave_fwd_ptr_napi_open_escapable_handle_scope(%rip)");
}
__declspec(dllexport) __attribute__((naked)) void napi_open_handle_scope(void) {
  __asm__ __volatile__("jmp *agave_fwd_ptr_napi_open_handle_scope(%rip)");
}
__declspec(dllexport) __attribute__((naked)) void napi_queue_async_work(void) {
  __asm__ __volatile__("jmp *agave_fwd_ptr_napi_queue_async_work(%rip)");
}
__declspec(dllexport) __attribute__((naked)) void napi_ref_threadsafe_function(void) {
  __asm__ __volatile__("jmp *agave_fwd_ptr_napi_ref_threadsafe_function(%rip)");
}
__declspec(dllexport) __attribute__((naked)) void napi_reference_ref(void) {
  __asm__ __volatile__("jmp *agave_fwd_ptr_napi_reference_ref(%rip)");
}
__declspec(dllexport) __attribute__((naked)) void napi_reference_unref(void) {
  __asm__ __volatile__("jmp *agave_fwd_ptr_napi_reference_unref(%rip)");
}
__declspec(dllexport) __attribute__((naked)) void napi_reject_deferred(void) {
  __asm__ __volatile__("jmp *agave_fwd_ptr_napi_reject_deferred(%rip)");
}
__declspec(dllexport) __attribute__((naked)) void napi_release_threadsafe_function(void) {
  __asm__ __volatile__("jmp *agave_fwd_ptr_napi_release_threadsafe_function(%rip)");
}
__declspec(dllexport) __attribute__((naked)) void napi_remove_env_cleanup_hook(void) {
  __asm__ __volatile__("jmp *agave_fwd_ptr_napi_remove_env_cleanup_hook(%rip)");
}
__declspec(dllexport) __attribute__((naked)) void napi_remove_wrap(void) {
  __asm__ __volatile__("jmp *agave_fwd_ptr_napi_remove_wrap(%rip)");
}
__declspec(dllexport) __attribute__((naked)) void napi_resolve_deferred(void) {
  __asm__ __volatile__("jmp *agave_fwd_ptr_napi_resolve_deferred(%rip)");
}
__declspec(dllexport) __attribute__((naked)) void napi_run_script(void) {
  __asm__ __volatile__("jmp *agave_fwd_ptr_napi_run_script(%rip)");
}
__declspec(dllexport) __attribute__((naked)) void napi_set_element(void) {
  __asm__ __volatile__("jmp *agave_fwd_ptr_napi_set_element(%rip)");
}
__declspec(dllexport) __attribute__((naked)) void napi_set_instance_data(void) {
  __asm__ __volatile__("jmp *agave_fwd_ptr_napi_set_instance_data(%rip)");
}
__declspec(dllexport) __attribute__((naked)) void napi_set_named_property(void) {
  __asm__ __volatile__("jmp *agave_fwd_ptr_napi_set_named_property(%rip)");
}
__declspec(dllexport) __attribute__((naked)) void napi_set_property(void) {
  __asm__ __volatile__("jmp *agave_fwd_ptr_napi_set_property(%rip)");
}
__declspec(dllexport) __attribute__((naked)) void napi_strict_equals(void) {
  __asm__ __volatile__("jmp *agave_fwd_ptr_napi_strict_equals(%rip)");
}
__declspec(dllexport) __attribute__((naked)) void napi_throw(void) {
  __asm__ __volatile__("jmp *agave_fwd_ptr_napi_throw(%rip)");
}
__declspec(dllexport) __attribute__((naked)) void napi_throw_error(void) {
  __asm__ __volatile__("jmp *agave_fwd_ptr_napi_throw_error(%rip)");
}
__declspec(dllexport) __attribute__((naked)) void napi_throw_range_error(void) {
  __asm__ __volatile__("jmp *agave_fwd_ptr_napi_throw_range_error(%rip)");
}
__declspec(dllexport) __attribute__((naked)) void napi_throw_type_error(void) {
  __asm__ __volatile__("jmp *agave_fwd_ptr_napi_throw_type_error(%rip)");
}
__declspec(dllexport) __attribute__((naked)) void napi_typeof(void) {
  __asm__ __volatile__("jmp *agave_fwd_ptr_napi_typeof(%rip)");
}
__declspec(dllexport) __attribute__((naked)) void napi_unref_threadsafe_function(void) {
  __asm__ __volatile__("jmp *agave_fwd_ptr_napi_unref_threadsafe_function(%rip)");
}
__declspec(dllexport) __attribute__((naked)) void napi_unwrap(void) {
  __asm__ __volatile__("jmp *agave_fwd_ptr_napi_unwrap(%rip)");
}
__declspec(dllexport) __attribute__((naked)) void napi_wrap(void) {
  __asm__ __volatile__("jmp *agave_fwd_ptr_napi_wrap(%rip)");
}

void agave_init_napi_forwarders(void) {
  HMODULE mod = GetModuleHandleA("antjsb.dll");
  if (!mod) mod = LoadLibraryA("antjsb.dll");
  if (!mod) return;
  agave_fwd_ptr_napi_acquire_threadsafe_function = (void*)GetProcAddress(mod, "napi_acquire_threadsafe_function");
  agave_fwd_ptr_napi_add_env_cleanup_hook = (void*)GetProcAddress(mod, "napi_add_env_cleanup_hook");
  agave_fwd_ptr_napi_add_finalizer = (void*)GetProcAddress(mod, "napi_add_finalizer");
  agave_fwd_ptr_napi_adjust_external_memory = (void*)GetProcAddress(mod, "napi_adjust_external_memory");
  agave_fwd_ptr_napi_async_destroy = (void*)GetProcAddress(mod, "napi_async_destroy");
  agave_fwd_ptr_napi_async_init = (void*)GetProcAddress(mod, "napi_async_init");
  agave_fwd_ptr_napi_call_function = (void*)GetProcAddress(mod, "napi_call_function");
  agave_fwd_ptr_napi_call_threadsafe_function = (void*)GetProcAddress(mod, "napi_call_threadsafe_function");
  agave_fwd_ptr_napi_cancel_async_work = (void*)GetProcAddress(mod, "napi_cancel_async_work");
  agave_fwd_ptr_napi_close_callback_scope = (void*)GetProcAddress(mod, "napi_close_callback_scope");
  agave_fwd_ptr_napi_close_escapable_handle_scope = (void*)GetProcAddress(mod, "napi_close_escapable_handle_scope");
  agave_fwd_ptr_napi_close_handle_scope = (void*)GetProcAddress(mod, "napi_close_handle_scope");
  agave_fwd_ptr_napi_coerce_to_bool = (void*)GetProcAddress(mod, "napi_coerce_to_bool");
  agave_fwd_ptr_napi_coerce_to_number = (void*)GetProcAddress(mod, "napi_coerce_to_number");
  agave_fwd_ptr_napi_coerce_to_object = (void*)GetProcAddress(mod, "napi_coerce_to_object");
  agave_fwd_ptr_napi_coerce_to_string = (void*)GetProcAddress(mod, "napi_coerce_to_string");
  agave_fwd_ptr_napi_create_array = (void*)GetProcAddress(mod, "napi_create_array");
  agave_fwd_ptr_napi_create_array_with_length = (void*)GetProcAddress(mod, "napi_create_array_with_length");
  agave_fwd_ptr_napi_create_arraybuffer = (void*)GetProcAddress(mod, "napi_create_arraybuffer");
  agave_fwd_ptr_napi_create_async_work = (void*)GetProcAddress(mod, "napi_create_async_work");
  agave_fwd_ptr_napi_create_bigint_int64 = (void*)GetProcAddress(mod, "napi_create_bigint_int64");
  agave_fwd_ptr_napi_create_bigint_uint64 = (void*)GetProcAddress(mod, "napi_create_bigint_uint64");
  agave_fwd_ptr_napi_create_bigint_words = (void*)GetProcAddress(mod, "napi_create_bigint_words");
  agave_fwd_ptr_napi_create_buffer = (void*)GetProcAddress(mod, "napi_create_buffer");
  agave_fwd_ptr_napi_create_buffer_copy = (void*)GetProcAddress(mod, "napi_create_buffer_copy");
  agave_fwd_ptr_napi_create_date = (void*)GetProcAddress(mod, "napi_create_date");
  agave_fwd_ptr_napi_create_double = (void*)GetProcAddress(mod, "napi_create_double");
  agave_fwd_ptr_napi_create_error = (void*)GetProcAddress(mod, "napi_create_error");
  agave_fwd_ptr_napi_create_external = (void*)GetProcAddress(mod, "napi_create_external");
  agave_fwd_ptr_napi_create_external_arraybuffer = (void*)GetProcAddress(mod, "napi_create_external_arraybuffer");
  agave_fwd_ptr_napi_create_external_buffer = (void*)GetProcAddress(mod, "napi_create_external_buffer");
  agave_fwd_ptr_napi_create_function = (void*)GetProcAddress(mod, "napi_create_function");
  agave_fwd_ptr_napi_create_int32 = (void*)GetProcAddress(mod, "napi_create_int32");
  agave_fwd_ptr_napi_create_int64 = (void*)GetProcAddress(mod, "napi_create_int64");
  agave_fwd_ptr_napi_create_object = (void*)GetProcAddress(mod, "napi_create_object");
  agave_fwd_ptr_napi_create_promise = (void*)GetProcAddress(mod, "napi_create_promise");
  agave_fwd_ptr_napi_create_range_error = (void*)GetProcAddress(mod, "napi_create_range_error");
  agave_fwd_ptr_napi_create_reference = (void*)GetProcAddress(mod, "napi_create_reference");
  agave_fwd_ptr_napi_create_string_latin1 = (void*)GetProcAddress(mod, "napi_create_string_latin1");
  agave_fwd_ptr_napi_create_string_utf8 = (void*)GetProcAddress(mod, "napi_create_string_utf8");
  agave_fwd_ptr_napi_create_symbol = (void*)GetProcAddress(mod, "napi_create_symbol");
  agave_fwd_ptr_napi_create_threadsafe_function = (void*)GetProcAddress(mod, "napi_create_threadsafe_function");
  agave_fwd_ptr_napi_create_type_error = (void*)GetProcAddress(mod, "napi_create_type_error");
  agave_fwd_ptr_napi_create_typedarray = (void*)GetProcAddress(mod, "napi_create_typedarray");
  agave_fwd_ptr_napi_create_uint32 = (void*)GetProcAddress(mod, "napi_create_uint32");
  agave_fwd_ptr_napi_define_class = (void*)GetProcAddress(mod, "napi_define_class");
  agave_fwd_ptr_napi_define_properties = (void*)GetProcAddress(mod, "napi_define_properties");
  agave_fwd_ptr_napi_delete_async_work = (void*)GetProcAddress(mod, "napi_delete_async_work");
  agave_fwd_ptr_napi_delete_element = (void*)GetProcAddress(mod, "napi_delete_element");
  agave_fwd_ptr_napi_delete_property = (void*)GetProcAddress(mod, "napi_delete_property");
  agave_fwd_ptr_napi_delete_reference = (void*)GetProcAddress(mod, "napi_delete_reference");
  agave_fwd_ptr_napi_escape_handle = (void*)GetProcAddress(mod, "napi_escape_handle");
  agave_fwd_ptr_napi_fatal_error = (void*)GetProcAddress(mod, "napi_fatal_error");
  agave_fwd_ptr_napi_fatal_exception = (void*)GetProcAddress(mod, "napi_fatal_exception");
  agave_fwd_ptr_napi_get_all_property_names = (void*)GetProcAddress(mod, "napi_get_all_property_names");
  agave_fwd_ptr_napi_get_and_clear_last_exception = (void*)GetProcAddress(mod, "napi_get_and_clear_last_exception");
  agave_fwd_ptr_napi_get_array_length = (void*)GetProcAddress(mod, "napi_get_array_length");
  agave_fwd_ptr_napi_get_arraybuffer_info = (void*)GetProcAddress(mod, "napi_get_arraybuffer_info");
  agave_fwd_ptr_napi_get_boolean = (void*)GetProcAddress(mod, "napi_get_boolean");
  agave_fwd_ptr_napi_get_buffer_info = (void*)GetProcAddress(mod, "napi_get_buffer_info");
  agave_fwd_ptr_napi_get_cb_info = (void*)GetProcAddress(mod, "napi_get_cb_info");
  agave_fwd_ptr_napi_get_date_value = (void*)GetProcAddress(mod, "napi_get_date_value");
  agave_fwd_ptr_napi_get_element = (void*)GetProcAddress(mod, "napi_get_element");
  agave_fwd_ptr_napi_get_global = (void*)GetProcAddress(mod, "napi_get_global");
  agave_fwd_ptr_napi_get_instance_data = (void*)GetProcAddress(mod, "napi_get_instance_data");
  agave_fwd_ptr_napi_get_last_error_info = (void*)GetProcAddress(mod, "napi_get_last_error_info");
  agave_fwd_ptr_napi_get_named_property = (void*)GetProcAddress(mod, "napi_get_named_property");
  agave_fwd_ptr_napi_get_new_target = (void*)GetProcAddress(mod, "napi_get_new_target");
  agave_fwd_ptr_napi_get_node_version = (void*)GetProcAddress(mod, "napi_get_node_version");
  agave_fwd_ptr_napi_get_null = (void*)GetProcAddress(mod, "napi_get_null");
  agave_fwd_ptr_napi_get_property = (void*)GetProcAddress(mod, "napi_get_property");
  agave_fwd_ptr_napi_get_property_names = (void*)GetProcAddress(mod, "napi_get_property_names");
  agave_fwd_ptr_napi_get_prototype = (void*)GetProcAddress(mod, "napi_get_prototype");
  agave_fwd_ptr_napi_get_reference_value = (void*)GetProcAddress(mod, "napi_get_reference_value");
  agave_fwd_ptr_napi_get_threadsafe_function_context = (void*)GetProcAddress(mod, "napi_get_threadsafe_function_context");
  agave_fwd_ptr_napi_get_typedarray_info = (void*)GetProcAddress(mod, "napi_get_typedarray_info");
  agave_fwd_ptr_napi_get_undefined = (void*)GetProcAddress(mod, "napi_get_undefined");
  agave_fwd_ptr_napi_get_uv_event_loop = (void*)GetProcAddress(mod, "napi_get_uv_event_loop");
  agave_fwd_ptr_napi_get_value_bigint_int64 = (void*)GetProcAddress(mod, "napi_get_value_bigint_int64");
  agave_fwd_ptr_napi_get_value_bigint_uint64 = (void*)GetProcAddress(mod, "napi_get_value_bigint_uint64");
  agave_fwd_ptr_napi_get_value_bigint_words = (void*)GetProcAddress(mod, "napi_get_value_bigint_words");
  agave_fwd_ptr_napi_get_value_bool = (void*)GetProcAddress(mod, "napi_get_value_bool");
  agave_fwd_ptr_napi_get_value_double = (void*)GetProcAddress(mod, "napi_get_value_double");
  agave_fwd_ptr_napi_get_value_external = (void*)GetProcAddress(mod, "napi_get_value_external");
  agave_fwd_ptr_napi_get_value_int32 = (void*)GetProcAddress(mod, "napi_get_value_int32");
  agave_fwd_ptr_napi_get_value_int64 = (void*)GetProcAddress(mod, "napi_get_value_int64");
  agave_fwd_ptr_napi_get_value_string_latin1 = (void*)GetProcAddress(mod, "napi_get_value_string_latin1");
  agave_fwd_ptr_napi_get_value_string_utf16 = (void*)GetProcAddress(mod, "napi_get_value_string_utf16");
  agave_fwd_ptr_napi_get_value_string_utf8 = (void*)GetProcAddress(mod, "napi_get_value_string_utf8");
  agave_fwd_ptr_napi_get_value_uint32 = (void*)GetProcAddress(mod, "napi_get_value_uint32");
  agave_fwd_ptr_napi_get_version = (void*)GetProcAddress(mod, "napi_get_version");
  agave_fwd_ptr_napi_has_element = (void*)GetProcAddress(mod, "napi_has_element");
  agave_fwd_ptr_napi_has_named_property = (void*)GetProcAddress(mod, "napi_has_named_property");
  agave_fwd_ptr_napi_has_own_property = (void*)GetProcAddress(mod, "napi_has_own_property");
  agave_fwd_ptr_napi_has_property = (void*)GetProcAddress(mod, "napi_has_property");
  agave_fwd_ptr_napi_instanceof = (void*)GetProcAddress(mod, "napi_instanceof");
  agave_fwd_ptr_napi_is_array = (void*)GetProcAddress(mod, "napi_is_array");
  agave_fwd_ptr_napi_is_arraybuffer = (void*)GetProcAddress(mod, "napi_is_arraybuffer");
  agave_fwd_ptr_napi_is_buffer = (void*)GetProcAddress(mod, "napi_is_buffer");
  agave_fwd_ptr_napi_is_dataview = (void*)GetProcAddress(mod, "napi_is_dataview");
  agave_fwd_ptr_napi_is_date = (void*)GetProcAddress(mod, "napi_is_date");
  agave_fwd_ptr_napi_is_error = (void*)GetProcAddress(mod, "napi_is_error");
  agave_fwd_ptr_napi_is_exception_pending = (void*)GetProcAddress(mod, "napi_is_exception_pending");
  agave_fwd_ptr_napi_is_promise = (void*)GetProcAddress(mod, "napi_is_promise");
  agave_fwd_ptr_napi_is_typedarray = (void*)GetProcAddress(mod, "napi_is_typedarray");
  agave_fwd_ptr_napi_make_callback = (void*)GetProcAddress(mod, "napi_make_callback");
  agave_fwd_ptr_napi_module_register = (void*)GetProcAddress(mod, "napi_module_register");
  agave_fwd_ptr_napi_new_instance = (void*)GetProcAddress(mod, "napi_new_instance");
  agave_fwd_ptr_napi_open_callback_scope = (void*)GetProcAddress(mod, "napi_open_callback_scope");
  agave_fwd_ptr_napi_open_escapable_handle_scope = (void*)GetProcAddress(mod, "napi_open_escapable_handle_scope");
  agave_fwd_ptr_napi_open_handle_scope = (void*)GetProcAddress(mod, "napi_open_handle_scope");
  agave_fwd_ptr_napi_queue_async_work = (void*)GetProcAddress(mod, "napi_queue_async_work");
  agave_fwd_ptr_napi_ref_threadsafe_function = (void*)GetProcAddress(mod, "napi_ref_threadsafe_function");
  agave_fwd_ptr_napi_reference_ref = (void*)GetProcAddress(mod, "napi_reference_ref");
  agave_fwd_ptr_napi_reference_unref = (void*)GetProcAddress(mod, "napi_reference_unref");
  agave_fwd_ptr_napi_reject_deferred = (void*)GetProcAddress(mod, "napi_reject_deferred");
  agave_fwd_ptr_napi_release_threadsafe_function = (void*)GetProcAddress(mod, "napi_release_threadsafe_function");
  agave_fwd_ptr_napi_remove_env_cleanup_hook = (void*)GetProcAddress(mod, "napi_remove_env_cleanup_hook");
  agave_fwd_ptr_napi_remove_wrap = (void*)GetProcAddress(mod, "napi_remove_wrap");
  agave_fwd_ptr_napi_resolve_deferred = (void*)GetProcAddress(mod, "napi_resolve_deferred");
  agave_fwd_ptr_napi_run_script = (void*)GetProcAddress(mod, "napi_run_script");
  agave_fwd_ptr_napi_set_element = (void*)GetProcAddress(mod, "napi_set_element");
  agave_fwd_ptr_napi_set_instance_data = (void*)GetProcAddress(mod, "napi_set_instance_data");
  agave_fwd_ptr_napi_set_named_property = (void*)GetProcAddress(mod, "napi_set_named_property");
  agave_fwd_ptr_napi_set_property = (void*)GetProcAddress(mod, "napi_set_property");
  agave_fwd_ptr_napi_strict_equals = (void*)GetProcAddress(mod, "napi_strict_equals");
  agave_fwd_ptr_napi_throw = (void*)GetProcAddress(mod, "napi_throw");
  agave_fwd_ptr_napi_throw_error = (void*)GetProcAddress(mod, "napi_throw_error");
  agave_fwd_ptr_napi_throw_range_error = (void*)GetProcAddress(mod, "napi_throw_range_error");
  agave_fwd_ptr_napi_throw_type_error = (void*)GetProcAddress(mod, "napi_throw_type_error");
  agave_fwd_ptr_napi_typeof = (void*)GetProcAddress(mod, "napi_typeof");
  agave_fwd_ptr_napi_unref_threadsafe_function = (void*)GetProcAddress(mod, "napi_unref_threadsafe_function");
  agave_fwd_ptr_napi_unwrap = (void*)GetProcAddress(mod, "napi_unwrap");
  agave_fwd_ptr_napi_wrap = (void*)GetProcAddress(mod, "napi_wrap");
}
