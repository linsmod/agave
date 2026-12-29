/* Picasso - a vector graphics library
 *
 * Copyright (C) 2008 Zhang Ji Peng
 * Contact: onecoolx@gmail.com
 */

#include "common.h"
#include "math_type.h"
#include "color_type.h"
#include <cmath>
#include <cstdio>
#include <algorithm>
#include "picasso.h"

#include "gfx_device.h"
#include "gfx_painter.h"
#include "gfx_raster_adapter.h"
#include "gfx_gradient_adapter.h"
#include "gfx_font_adapter.h"
#include "gfx_mask_layer.h"
#include "gfx_pixfmt_rgba.h"
#include "gfx_pixfmt_rgb.h"
#include "gfx_pixfmt_rgb16.h"
#include "gfx_repaint_mask.h"

namespace gfx {

PICASSO_THREAD_LOCAL RepaintMaskFunc g_repaint_mask_func = 0;
PICASSO_THREAD_LOCAL void* g_repaint_mask_user = 0;
PICASSO_THREAD_LOCAL double g_repaint_mask_time = 0.0;
PICASSO_THREAD_LOCAL float g_repaint_mask_threshold = 0.0f;
PICASSO_THREAD_LOCAL const unsigned char* g_repaint_tile_bits = 0;
PICASSO_THREAD_LOCAL int g_repaint_tile_width = 0;
PICASSO_THREAD_LOCAL int g_repaint_tile_xmask = 0;
PICASSO_THREAD_LOCAL int g_repaint_tile_ymask = 0;

static PICASSO_THREAD_LOCAL bool g_repaint_flat_warned = false;

// C++98 build: <cmath> std::isfinite is not guaranteed to be exposed.
static bool repaint_value_valid(float v)
{
    return (v == v) && v > -1e30f && v < 1e30f;
}

static void clear_repaint_mask_state(void)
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

// A flat (spatially constant) selector degenerates to an all-or-nothing fill.
// Sample a spread of coordinates (including adjacent pixels to catch very
// high-frequency selectors) and reject it with a warning instead of silently
// turning every frame into a full fill.
static bool repaint_mask_is_degenerate(RepaintMaskFunc func, double t, void* user, int w, int h)
{
    if (w <= 0) w = 1024;
    if (h <= 0) h = 768;
    int xs[10] = {
        0, 1, w / 7 + 3, w / 5, w / 3,
        w / 2, (2 * w) / 3, (4 * w) / 5, w - 2, w - 1
    };
    int ys[8] = {
        0, 1, h / 5, h / 3, h / 2, (2 * h) / 3, h - 2, h - 1
    };
    float first = func(xs[0] < 0 ? 0 : xs[0], ys[0] < 0 ? 0 : ys[0], t, user);
    if (!repaint_value_valid(first)) {
        return true;
    }
    float lo = first, hi = first;
    for (int yi = 0; yi < 8; ++yi) {
        int y = ys[yi];
        if (y < 0) y = 0;
        for (int xi = 0; xi < 10; ++xi) {
            int x = xs[xi];
            if (x < 0) x = 0;
            if (xi == 0 && yi == 0) continue;
            float v = func(x, y, t, user);
            if (!repaint_value_valid(v)) {
                return true;
            }
            lo = std::min(lo, v);
            hi = std::max(hi, v);
        }
    }
    return (hi - lo) <= 1e-6f;
}

extern "C" void PICAPI ps_set_repaint_mask(const ps_repaint_mask* mask)
{
    if (!mask || !mask->func) {
        clear_repaint_mask_state();
        return;
    }

    RepaintMaskFunc func = (RepaintMaskFunc)mask->func;
    if (repaint_mask_is_degenerate(func, mask->t, mask->user, mask->width, mask->height)) {
        clear_repaint_mask_state();
        if (!g_repaint_flat_warned) {
            fprintf(stderr,
                "[picasso] WARN: repaint selector is spatially flat or invalid; "
                "progressive repaint mask disabled (would degenerate to a full fill)\n");
            g_repaint_flat_warned = true;
        }
        return;
    }
    g_repaint_flat_warned = false;
    g_repaint_mask_func = func;
    g_repaint_mask_user = mask->user;
    g_repaint_mask_time = mask->t;
    g_repaint_mask_threshold = mask->threshold;
    /* Optional periodic tile table; only accepted when both dimensions are
     * powers of two so the raster fast path can use bit masks. */
    if (mask->tile && mask->tile_width > 0 && mask->tile_height > 0
        && (mask->tile_width & (mask->tile_width - 1)) == 0
        && (mask->tile_height & (mask->tile_height - 1)) == 0) {
        g_repaint_tile_bits = mask->tile;
        g_repaint_tile_width = mask->tile_width;
        g_repaint_tile_xmask = mask->tile_width - 1;
        g_repaint_tile_ymask = mask->tile_height - 1;
    } else {
        g_repaint_tile_bits = 0;
        g_repaint_tile_width = 0;
        g_repaint_tile_xmask = 0;
        g_repaint_tile_ymask = 0;
    }
}

gfx_device* gfx_device::create(void)
{
    return new gfx_device;
}

gfx_device::gfx_device()
{
}

gfx_device::~gfx_device()
{
}

abstract_painter* gfx_device::create_painter(pix_fmt fmt)
{
    switch (fmt) {
#if ENABLE(FORMAT_RGBA)
        case pix_fmt_rgba:
            return new gfx_painter<pixfmt_rgba32>;
#endif
#if ENABLE(FORMAT_ARGB)
        case pix_fmt_argb:
            return new gfx_painter<pixfmt_argb32>;
#endif
#if ENABLE(FORMAT_ABGR)
        case pix_fmt_abgr:
            return new gfx_painter<pixfmt_abgr32>;
#endif
#if ENABLE(FORMAT_BGRA)
        case pix_fmt_bgra:
            return new gfx_painter<pixfmt_bgra32>;
#endif
#if ENABLE(FORMAT_RGB)
        case pix_fmt_rgb:
            return new gfx_painter<pixfmt_rgb24>;
#endif
#if ENABLE(FORMAT_BGR)
        case pix_fmt_bgr:
            return new gfx_painter<pixfmt_bgr24>;
#endif
#if ENABLE(FORMAT_RGB565)
        case pix_fmt_rgb565:
            return new gfx_painter<pixfmt_rgb565>;
#endif
#if ENABLE(FORMAT_RGB555)
        case pix_fmt_rgb555:
            return new gfx_painter<pixfmt_rgb555>;
#endif
        default:
            return 0;
    }
}

void gfx_device::destroy_painter(abstract_painter* p)
{
    delete p;
}

abstract_raster_adapter* gfx_device::create_raster_adapter(void)
{
    return new gfx_raster_adapter;
}

void gfx_device::destroy_raster_adapter(abstract_raster_adapter* d)
{
    delete d;
}

abstract_rendering_buffer* gfx_device::create_rendering_buffer(byte* buf,
                                                               unsigned int width, unsigned int height, int stride)
{
    return new gfx_rendering_buffer(buf, width, height, stride);
}

void gfx_device::destroy_rendering_buffer(abstract_rendering_buffer* b)
{
    delete b;
}

abstract_mask_layer* gfx_device::create_mask_layer(byte* buf,
                                                   unsigned int width, unsigned int height, int stride)
{
    return new gfx_mask_layer(buf, width, height, stride);
}

void gfx_device::destroy_mask_layer(abstract_mask_layer* m)
{
    delete m;
}

abstract_gradient_adapter* gfx_device::create_gradient_adapter(void)
{
    return new gfx_gradient_adapter();
}

void gfx_device::destroy_gradient_adapter(abstract_gradient_adapter* g)
{
    delete g;
}

abstract_font_adapter* gfx_device::create_font_adapter(const char* name, int charset, scalar height, scalar weight,
                                                       bool italic, bool hint, bool flip, bool antialias, const trans_affine* mtx)
{
    return new gfx_font_adapter(name, charset, height, weight, italic, hint, flip, antialias, mtx);
}

void gfx_device::destroy_font_adapter(abstract_font_adapter* f)
{
    delete f;
}

}
