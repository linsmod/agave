/* Picasso - a vector graphics library
 *
 * Copyright (C) 2014 Zhang Ji Peng
 * Contact: onecoolx@gmail.com
 */

#ifndef _GFX_SCANLINE_RENDERER_H_
#define _GFX_SCANLINE_RENDERER_H_

#include "common.h"
#include "gfx_repaint_mask.h"

namespace gfx {

// renderer scanline binary with solid color
template <typename BaseRenderer>
class gfx_renderer_scanline_bin_solid
{
public:
    typedef BaseRenderer ren_type;
    typedef typename ren_type::color_type color_type;

    gfx_renderer_scanline_bin_solid()
        : m_ren(0)
    {
    }

    explicit gfx_renderer_scanline_bin_solid(ren_type& ren)
        : m_ren(&ren)
    {
    }

    void attach(ren_type& ren)
    {
        m_ren = &ren;
    }

    void color(const color_type& c) { m_color = c; }
    const color_type& color() const { return m_color; }

    void prepare(void) { }

    template <typename Scanline>
    void render(const Scanline& sl)
    {
        unsigned int num_spans = sl.num_spans();
        typename Scanline::const_iterator span = sl.begin();
        for (;;) {
            m_ren->blend_hline(span->x, sl.y(),
                               span->x - 1 + ((span->len < 0) ? -span->len : span->len), m_color, cover_full);

            if (--num_spans == 0) {
                break;
            }

            ++span;
        }
    }

private:
    ren_type* m_ren;
    color_type m_color;
};

// renderer scanline antialias with solid color
template <typename BaseRenderer>
class gfx_renderer_scanline_aa_solid
{
public:
    typedef BaseRenderer ren_type;
    typedef typename ren_type::color_type color_type;

    gfx_renderer_scanline_aa_solid()
        : m_ren(0)
    {
    }

    explicit gfx_renderer_scanline_aa_solid(ren_type& ren)
        : m_ren(&ren)
    {
    }

    void attach(ren_type& ren)
    {
        m_ren = &ren;
    }

    void color(const color_type& c) { m_color = c; }
    const color_type& color(void) const { return m_color; }

    void prepare(void) { }

    template <typename Scanline>
    void render(const Scanline& sl)
    {
        int y = sl.y();
        unsigned int num_spans = sl.num_spans();
        typename Scanline::const_iterator span = sl.begin();

        if (repaint_mask_tile_active()) {
            const int tw = g_repaint_tile_width;
            const int xmask = g_repaint_tile_xmask;
            const unsigned char* row = g_repaint_tile_bits
                + (y & g_repaint_tile_ymask) * tw;
            RepaintMaskSuspend suspend;
            for (;;) {
                int sx = span->x;
                int slen = span->len;
                int len = slen < 0 ? -slen : slen;
                int cur = sx;
                int end = sx + len;
                int col = sx & xmask;
                while (cur < end) {
                    while (cur < end && !row[col]) {
                        ++cur;
                        col = (col + 1) & xmask;
                    }
                    int start = cur;
                    while (cur < end && row[col]) {
                        ++cur;
                        col = (col + 1) & xmask;
                    }
                    int run = cur - start;
                    if (run > 0) {
                        if (slen > 0) {
                            m_ren->blend_solid_hspan(start, y, (unsigned int)run,
                                                     m_color, span->covers + (start - sx));
                        } else {
                            m_ren->blend_hline(start, y, start + run - 1, m_color, *(span->covers));
                        }
                    }
                }

                if (--num_spans == 0) {
                    break;
                }

                ++span;
            }
            return;
        }

        for (;;) {
            int x = span->x;

            if (span->len > 0) {
                m_ren->blend_solid_hspan(x, y, (unsigned int)span->len, m_color, span->covers);
            } else {
                m_ren->blend_hline(x, y, (unsigned int)(x - span->len - 1), m_color, *(span->covers));
            }

            if (--num_spans == 0) {
                break;
            }

            ++span;
        }
    }

private:
    ren_type* m_ren;
    color_type m_color;
};

// render scanlines
template <typename Rasterizer, typename Scanline, typename Renderer>
void gfx_render_scanlines(Rasterizer& ras, Scanline& sl, Renderer& ren)
{
    if (ras.rewind_scanlines()) {
        sl.reset(ras.min_x(), ras.max_x());
        ren.prepare();
        while (ras.sweep_scanline(sl)) {
            ren.render(sl);
        }
    }
}

// render scanlines antialias
template <typename Rasterizer, typename Scanline, typename Renderer,
          typename SpanAllocator, typename SpanGenerator>
void gfx_render_scanlines_aa(Rasterizer& ras, Scanline& sl, Renderer& ren,
                             SpanAllocator& alloc, SpanGenerator& span_gen)
{
    if (ras.rewind_scanlines()) {
        sl.reset(ras.min_x(), ras.max_x());
        span_gen.prepare();
        while (ras.sweep_scanline(sl)) {
            int y = sl.y();

            unsigned int num_spans = sl.num_spans();
            typename Scanline::const_iterator span = sl.begin();
            for (;;) {
                int x = span->x;
                int len = span->len;
                const typename Scanline::cover_type* covers = span->covers;

                if (len < 0) {
                    len = -len;
                }

                typename Renderer::color_type* colors = alloc.allocate(len);

                if (repaint_mask_tile_active()) {
                    /* Tile fast path: split the span into visible runs and draw
                     * them with the mask suspended so only the visible runs do
                     * gradient/pattern generation and blending work. */
                    const int tw = g_repaint_tile_width;
                    const int xmask = g_repaint_tile_xmask;
                    const unsigned char* row = g_repaint_tile_bits
                        + (y & g_repaint_tile_ymask) * tw;
                    RepaintMaskSuspend suspend;
                    int cur = x;
                    int end = x + len;
                    int col = x & xmask;
                    while (cur < end) {
                        while (cur < end && !row[col]) {
                            ++cur;
                            col = (col + 1) & xmask;
                        }
                        int start = cur;
                        while (cur < end && row[col]) {
                            ++cur;
                            col = (col + 1) & xmask;
                        }
                        int run = cur - start;
                        if (run > 0) {
                            span_gen.generate(colors, start, y, (unsigned int)run);
                            ren.blend_color_hspan(start, y, run, colors,
                                                  (span->len < 0) ? 0 : covers + (start - x),
                                                  *covers);
                        }
                    }
                } else {
                    span_gen.generate(colors, x, y, len);
                    ren.blend_color_hspan(x, y, len, colors, (span->len < 0) ? 0 : covers, *covers);
                }

                if (--num_spans == 0) {
                    break;
                }

                ++span;
            }
        }
    }
}

}
#endif /*_GFX_SCANLINE_RENDERER_H_*/
