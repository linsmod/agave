/* Picasso - a vector graphics library
 *
 * Scalar field mask extension for progressive/frame-driven fills.
 * The field function f(x, y, t) decides per pixel whether it is drawn:
 * pixels are drawn iff f(x, y, t) > threshold. There is no phase/K cycle;
 * the field may select any subset of pixels, including repeatedly selecting
 * the same pixels on consecutive frames or selecting all/none of them.
 *
 * Masked-out pixels are skipped before gradient generation and destination
 * blending so field-driven progressive updates save actual raster work.
 */
#ifndef _GFX_FIELD_MASK_H_
#define _GFX_FIELD_MASK_H_

#include "common.h"
#include <cmath>

#if defined(_MSC_VER)
#define PICASSO_THREAD_LOCAL __declspec(thread)
#elif defined(__GNUC__)
#define PICASSO_THREAD_LOCAL __thread
#else
#define PICASSO_THREAD_LOCAL
#endif

namespace gfx {

typedef float (*FieldMaskFunc)(int x, int y, double t, void* user);

extern PICASSO_THREAD_LOCAL FieldMaskFunc g_field_mask_func;
extern PICASSO_THREAD_LOCAL void* g_field_mask_user;
extern PICASSO_THREAD_LOCAL double g_field_mask_time;
extern PICASSO_THREAD_LOCAL float g_field_mask_threshold;

inline bool field_mask_active()
{
    return g_field_mask_func != 0;
}

// Snapshot of the thread-local field state, taken once per scanline span so
// per-pixel evaluation does not touch thread-local storage each time.
struct FieldMaskSnapshot {
    FieldMaskFunc func;
    void* user;
    double time;
    float threshold;
};

inline FieldMaskSnapshot field_mask_snapshot()
{
    FieldMaskSnapshot m;
    m.func = g_field_mask_func;
    m.user = g_field_mask_user;
    m.time = g_field_mask_time;
    m.threshold = g_field_mask_threshold;
    return m;
}

// Temporarily disable the field mask for offscreen intermediate rendering
// (shadow layers, masks) whose coordinates are not destination coordinates.
struct FieldMaskSuspend {
    FieldMaskSnapshot saved;
    FieldMaskSuspend()
        : saved(field_mask_snapshot())
    {
        g_field_mask_func = 0;
        g_field_mask_user = 0;
        g_field_mask_time = 0.0;
        g_field_mask_threshold = 0.0f;
    }
    ~FieldMaskSuspend()
    {
        g_field_mask_func = saved.func;
        g_field_mask_user = saved.user;
        g_field_mask_time = saved.time;
        g_field_mask_threshold = saved.threshold;
    }
private:
    FieldMaskSuspend(const FieldMaskSuspend&);
    FieldMaskSuspend& operator=(const FieldMaskSuspend&);
};

inline bool field_mask_skip(const FieldMaskSnapshot& m, int x, int y)
{
    if (!m.func) {
        return false;
    }
    float v = m.func(x, y, m.time, m.user);
    return !(v > m.threshold);
}

inline bool field_mask_skip(int x, int y)
{
    if (!g_field_mask_func) {
        return false;
    }
    float v = g_field_mask_func(x, y, g_field_mask_time, g_field_mask_user);
    return !(v > g_field_mask_threshold);
}

} // namespace gfx

#endif /* _GFX_FIELD_MASK_H_ */