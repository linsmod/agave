/* Picasso - a vector graphics library
 *
 * Progressive repaint mask extension for frame-driven fills.
 * The selector function returns f(x, y, t) per pixel; a pixel is repainted
 * iff f(x, y, t) > threshold. There is no fixed cycle: the selector may pick
 * any subset of pixels, including the same pixels on consecutive frames or
 * all/none of them.
 *
 * Masked-out pixels are skipped before gradient generation and destination
 * blending so progressive repaint saves actual raster work.
 */
#ifndef _GFX_REPAINT_MASK_H_
#define _GFX_REPAINT_MASK_H_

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

typedef float (*RepaintMaskFunc)(int x, int y, double t, void* user);

extern PICASSO_THREAD_LOCAL RepaintMaskFunc g_repaint_mask_func;
extern PICASSO_THREAD_LOCAL void* g_repaint_mask_user;
extern PICASSO_THREAD_LOCAL double g_repaint_mask_time;
extern PICASSO_THREAD_LOCAL float g_repaint_mask_threshold;
/* Periodic tile fast path: tile[(y & tile_ymask) * tile_width + (x & tile_xmask)] */
extern PICASSO_THREAD_LOCAL const unsigned char* g_repaint_tile_bits;
extern PICASSO_THREAD_LOCAL int g_repaint_tile_width;
extern PICASSO_THREAD_LOCAL int g_repaint_tile_xmask;
extern PICASSO_THREAD_LOCAL int g_repaint_tile_ymask;

inline bool repaint_mask_active()
{
    return g_repaint_mask_func != 0;
}

inline bool repaint_mask_tile_active()
{
    return g_repaint_mask_func != 0 && g_repaint_tile_bits != 0;
}

// Snapshot of the thread-local repaint mask state, taken once per scanline
// span so per-pixel evaluation does not touch thread-local storage each time.
struct RepaintMaskSnapshot {
    RepaintMaskFunc func;
    void* user;
    double time;
    float threshold;
    const unsigned char* tile;
    int tile_width;
    int tile_xmask;
    int tile_ymask;
};

inline RepaintMaskSnapshot repaint_mask_snapshot()
{
    RepaintMaskSnapshot m;
    m.func = g_repaint_mask_func;
    m.user = g_repaint_mask_user;
    m.time = g_repaint_mask_time;
    m.threshold = g_repaint_mask_threshold;
    m.tile = g_repaint_tile_bits;
    m.tile_width = g_repaint_tile_width;
    m.tile_xmask = g_repaint_tile_xmask;
    m.tile_ymask = g_repaint_tile_ymask;
    return m;
}

// Temporarily disable the repaint mask for offscreen intermediate rendering
// (shadow layers, masks) whose coordinates are not destination coordinates.
struct RepaintMaskSuspend {
    RepaintMaskSnapshot saved;
    RepaintMaskSuspend()
        : saved(repaint_mask_snapshot())
    {
        g_repaint_mask_func = 0;
        g_repaint_mask_user = 0;
        g_repaint_mask_time = 0.0;
        g_repaint_mask_threshold = 0.0f;
        g_repaint_tile_bits = 0;
        g_repaint_tile_width = 0;
        g_repaint_tile_xmask = 0;
        g_repaint_tile_ymask = 0;
    }
    ~RepaintMaskSuspend()
    {
        g_repaint_mask_func = saved.func;
        g_repaint_mask_user = saved.user;
        g_repaint_mask_time = saved.time;
        g_repaint_mask_threshold = saved.threshold;
        g_repaint_tile_bits = saved.tile;
        g_repaint_tile_width = saved.tile_width;
        g_repaint_tile_xmask = saved.tile_xmask;
        g_repaint_tile_ymask = saved.tile_ymask;
    }
private:
    RepaintMaskSuspend(const RepaintMaskSuspend&);
    RepaintMaskSuspend& operator=(const RepaintMaskSuspend&);
};

inline bool repaint_mask_skip(const RepaintMaskSnapshot& m, int x, int y)
{
    if (!m.func) {
        return false;
    }
    if (m.tile) {
        return m.tile[(y & m.tile_ymask) * m.tile_width + (x & m.tile_xmask)] == 0;
    }
    float v = m.func(x, y, m.time, m.user);
    return !(v > m.threshold);
}

inline bool repaint_mask_skip(int x, int y)
{
    if (!g_repaint_mask_func) {
        return false;
    }
    if (g_repaint_tile_bits) {
        return g_repaint_tile_bits[(y & g_repaint_tile_ymask) * g_repaint_tile_width
                                   + (x & g_repaint_tile_xmask)] == 0;
    }
    float v = g_repaint_mask_func(x, y, g_repaint_mask_time, g_repaint_mask_user);
    return !(v > g_repaint_mask_threshold);
}

} // namespace gfx

#endif /* _GFX_FIELD_MASK_H_ */