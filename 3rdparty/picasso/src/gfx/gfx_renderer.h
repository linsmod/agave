/* Picasso - a vector graphics library
 *
 * Copyright (C) 2008 Zhang Ji Peng
 * Contact: onecoolx@gmail.com
 */

#ifndef _GFX_RENDERER_H_
#define _GFX_RENDERER_H_

#include "common.h"
#include "graphic_helper.h"
#include "gfx_scanline.h"

namespace gfx {

// graphics renderer with clip.
template <typename PixelFormat>
class gfx_renderer : public gfx_rendering_buffer::gfx_buffer_observer
{
public:
    typedef PixelFormat pixfmt_type;
    typedef typename pixfmt_type::color_type color_type;

    gfx_renderer()
        : m_pixfmt(0)
        , m_clip_rect(1, 1, 0, 0)
        , m_is_path_clip(false)
        , m_clip_row_y(0)
        , m_clip_row_num(0)
        , m_clip_row_valid(false)
    {
    }

    explicit gfx_renderer(pixfmt_type& fmt)
        : m_pixfmt(&fmt)
        , m_clip_rect(0, 0, fmt.width() - 1, fmt.height() - 1)
        , m_is_path_clip(false)
        , m_clip_row_y(0)
        , m_clip_row_num(0)
        , m_clip_row_valid(false)
    {
    }

    virtual ~gfx_renderer()
    {
        m_clip_path.reset();
    }

    virtual void buffer_notify(void)
    {
        // reset clip_rect
        reset_clipping(true);
    }

    void attach(pixfmt_type& fmt)
    {
        m_pixfmt = &fmt;
        m_clip_rect = rect(0, 0, fmt.width() - 1, fmt.height() - 1);
        m_clip_path.reset();
        m_is_path_clip = false;
        m_clip_row_valid = false;
        m_clip_row_num = 0;
    }

    const rect& clip_rect(void) const { return m_clip_rect; }

    int xmin(void) const { return m_clip_rect.x1; }
    int ymin(void) const { return m_clip_rect.y1; }
    int xmax(void) const { return m_clip_rect.x2; }
    int ymax(void) const { return m_clip_rect.y2; }

    unsigned int width(void) const { return m_pixfmt->width(); }
    unsigned int height(void) const { return m_pixfmt->height(); }

    bool clip_rect(int x1, int y1, int x2, int y2)
    {
        rect cb(x1, y1, x2, y2);
        cb.normalize();

        if (cb.clip(rect(0, 0, width() - 1, height() - 1))) {
            m_clip_rect = cb;
            return true;
        }

        m_clip_rect.x1 = 1;
        m_clip_rect.y1 = 1;
        m_clip_rect.x2 = 0;
        m_clip_rect.y2 = 0;
        return false;
    }

    void add_clipping(vertex_source& p, filling_rule f)
    {
        m_is_path_clip = true;
        m_clip_path.reset();
        m_clip_path.filling(f);
        m_clip_path.add_path(p);

        rect_s cb;
        picasso::bounding_rect(p, 0, &cb.x1, &cb.y1, &cb.x2, &cb.y2);
        rect cbi(SCALAR_TO_INT(cb.x1), SCALAR_TO_INT(cb.y1),
                 SCALAR_TO_INT(cb.x2), SCALAR_TO_INT(cb.y2));
        m_clip_rect.clip(cbi);
        m_clip_row_valid = false;
        m_clip_row_num = 0;
    }

    /* Cheap reject for an item whose bounding box does not touch the current
     * clip at all. Without a path clip the bounding clip rect decides; with a
     * path clip inspect only the rows the item covers using the same cached
     * per-row spans as the span fill paths. */
    bool clip_intersects_rect(int x1, int y1, int x2, int y2)
    {
        if (x2 < m_clip_rect.x1 || x1 > m_clip_rect.x2 ||
            y2 < m_clip_rect.y1 || y1 > m_clip_rect.y2)
            return false;
        if (!m_is_path_clip)
            return true;
        int ya = y1 > m_clip_rect.y1 ? y1 : m_clip_rect.y1;
        int yb = y2 < m_clip_rect.y2 ? y2 : m_clip_rect.y2;
        for (int y = ya; y <= yb; ++y) {
            if (!prepare_clip_row(y))
                continue;
            const gfx_scanline_bin::span* sp = m_clip_row.begin();
            for (unsigned int i = 0; i < m_clip_row_num; i++, sp++) {
                if (sp->x <= x2 && sp->x + sp->len - 1 >= x1)
                    return true;
            }
        }
        return false;
    }
    void reset_clipping(bool visibility)
    {
        m_clip_rect = rect(0, 0, width() - 1, height() - 1);
        m_clip_path.reset();
        m_is_path_clip = false;
        m_clip_row_valid = false;
        m_clip_row_num = 0;
    }

    void clear(const color_type& c)
    {
        if (m_is_path_clip) {
            if (clip_spans_enabled()) {
                int row_begin = m_clip_rect.y1 > 0 ? m_clip_rect.y1 : 0;
                int row_end = m_clip_rect.y2 < (int)height() - 1 ? m_clip_rect.y2 : (int)height() - 1;
                for (int y = row_begin; y <= row_end; y++) {
                    if (!prepare_clip_row(y))
                        continue;
                    const gfx_scanline_bin::span* sp = m_clip_row.begin();
                    for (unsigned int i = 0; i < m_clip_row_num; i++, sp++) {
                        int a, b;
                        if (clip_span_range(sp->x, sp->x + sp->len - 1,
                                            sp->x, sp->x + sp->len - 1, a, b))
                            m_pixfmt->copy_hline(a, y, b - a + 1, c);
                    }
                }
            } else { // copy for per pixel.
                for (unsigned i = 0; i < height(); i++)
                    for (unsigned j = 0; j < width(); j++)
                        if (pixel_in_path(j, i)) {
                            m_pixfmt->copy_pixel(j, i, c);
                        }
            }
        } else {
            int x = m_clip_rect.x1;
            int y = m_clip_rect.y1;
            int w = m_clip_rect.x2 - m_clip_rect.x1 + 1;
            int h = m_clip_rect.y2 - m_clip_rect.y1 + 1;

            if (w) {
                for (int i = 0; i < h; i++) {
                    m_pixfmt->copy_hline(x, y + i, w, c);
                }
            }
        }
    }

    void copy_absolute_from(const gfx_rendering_buffer& from,
                            const rect* rect_src_ptr = 0, int dx = 0, int dy = 0)
    {
        rect rsrc(0, 0, from.width(), from.height());
        if (rect_src_ptr) {
            rsrc.x1 = rect_src_ptr->x1;
            rsrc.y1 = rect_src_ptr->y1;
            rsrc.x2 = rect_src_ptr->x2 + 1;
            rsrc.y2 = rect_src_ptr->y2 + 1;
        }

        rect rdst(dx, dy, rsrc.x2 - rsrc.x1 + dx, rsrc.y2 - rsrc.y1 + dy);
        rect rc = clip_rect_area(rdst, rsrc, from.width(), from.height());

        if (m_is_path_clip) {
            if (rc.x2 > 0 && rc.y2 > 0) {
                int incy = 1;
                int incx = 1;

                if (rdst.y1 > rsrc.y1) {
                    rsrc.y1 += rc.y2 - 1;
                    rdst.y1 += rc.y2 - 1;
                    incy = -1;
                }

                if (rdst.x1 > rsrc.x1) {
                    rsrc.x1 += rc.x2 - 1;
                    rdst.x1 += rc.x2 - 1;
                    incx = -1;
                }

                while (rc.x2 > 0) {
                    int y2 = rc.y2;
                    int dy1 = rdst.y1;
                    int sy1 = rsrc.y1;
                    while (y2 > 0) {
                        if (pixel_in_path(rdst.x1, dy1)) {
                            m_pixfmt->copy_point_from(from, rdst.x1, dy1, rsrc.x1, sy1);
                        }
                        dy1 += incy;
                        sy1 += incy;
                        --y2;
                    }
                    rdst.x1 += incx;
                    rsrc.x1 += incx;
                    --rc.x2;
                }
            }
        } else {
            if (rc.x2 > 0) {
                int incy = 1;

                if (rdst.y1 > rsrc.y1) {
                    rsrc.y1 += rc.y2 - 1;
                    rdst.y1 += rc.y2 - 1;
                    incy = -1;
                }

                while (rc.y2 > 0) {
                    m_pixfmt->copy_from(from, rdst.x1, rdst.y1, rsrc.x1, rsrc.y1, rc.x2);

                    rdst.y1 += incy;
                    rsrc.y1 += incy;
                    --rc.y2;
                }
            }
        }
    }

    template <typename SrcPixelFormatRenderer>
    void blend_from(const SrcPixelFormatRenderer& from,
                    const rect* rect_src_ptr = 0, int dx = 0, int dy = 0,
                    cover_type cover = cover_full)
    {
        rect rsrc(0, 0, from.width(), from.height());
        if (rect_src_ptr) {
            rsrc.x1 = rect_src_ptr->x1;
            rsrc.y1 = rect_src_ptr->y1;
            rsrc.x2 = rect_src_ptr->x2 + 1;
            rsrc.y2 = rect_src_ptr->y2 + 1;
        }

        rect rdst(rsrc.x1 + dx, rsrc.y1 + dy, rsrc.x2 + dx, rsrc.y2 + dy);
        rect rc = clip_rect_area(rdst, rsrc, from.width(), from.height());

        if (m_is_path_clip) {
            if (rc.x2 > 0 && rc.y2 > 0) {
                int incy = 1;
                int incx = 1;

                if (rdst.y1 > rsrc.y1) {
                    rsrc.y1 += rc.y2 - 1;
                    rdst.y1 += rc.y2 - 1;
                    incy = -1;
                }

                if (rdst.x1 > rsrc.x1) {
                    rsrc.x1 += rc.x2 - 1;
                    rdst.x1 += rc.x2 - 1;
                    incx = -1;
                }

                while (rc.x2 > 0) {
                    int y2 = rc.y2;
                    int dy1 = rdst.y1;
                    int sy1 = rsrc.y1;
                    while (y2 > 0) {
                        if (pixel_in_path(rdst.x1, dy1)) {
                            m_pixfmt->blend_point_from(from, rdst.x1, dy1, rsrc.x1, sy1, cover);
                        }
                        dy1 += incy;
                        sy1 += incy;
                        --y2;
                    }
                    rdst.x1 += incx;
                    rsrc.x1 += incx;
                    --rc.x2;
                }
            }
        } else {
            if (rc.x2 > 0) {
                int incy = 1;

                if (rdst.y1 > rsrc.y1) {
                    rsrc.y1 += rc.y2 - 1;
                    rdst.y1 += rc.y2 - 1;
                    incy = -1;
                }

                while (rc.y2 > 0) {
                    typename SrcPixelFormatRenderer::row_data rw = from.row(rsrc.y1);
                    if (rw.ptr) {
                        int x1src = rsrc.x1;
                        int x1dst = rdst.x1;
                        int len = rc.x2;

                        if (rw.x1 > x1src) {
                            x1dst += rw.x1 - x1src;
                            len -= rw.x1 - x1src;
                            x1src = rw.x1;
                        }

                        if (len > 0) {
                            if (x1src + len - 1 > rw.x2) {
                                len -= x1src + len - rw.x2 - 1;
                            }

                            if (len > 0) {
                                m_pixfmt->blend_from(from, x1dst, rdst.y1, x1src, rsrc.y1, len, cover);
                            }
                        }
                    }

                    rdst.y1 += incy;
                    rsrc.y1 += incy;
                    --rc.y2;
                }
            }
        }
    }

    /* Blend `from` at (dx, dy) like blend_from(), but leave the destination
     * pixels inside the inclusive rectangle [ex1..ex2] x [ey1..ey2] untouched.
     * Used to skip compositing a blurred shadow underneath the element's own
     * opaque background, which is painted over those pixels right after.
     * Path clipping falls back to the regular full blend. */
    template <typename SrcPixelFormatRenderer>
    void blend_from_skip_rect(const SrcPixelFormatRenderer& from, int dx, int dy,
                              int ex1, int ey1, int ex2, int ey2)
    {
        if (m_is_path_clip) {
            blend_from(from, 0, dx, dy);
            return;
        }

        int sw = (int)from.width();
        int sh = (int)from.height();
        int x0 = dx > m_clip_rect.x1 ? dx : m_clip_rect.x1;
        int x1 = dx + sw - 1 < m_clip_rect.x2 ? dx + sw - 1 : m_clip_rect.x2;
        int y0 = dy > m_clip_rect.y1 ? dy : m_clip_rect.y1;
        int y1 = dy + sh - 1 < m_clip_rect.y2 ? dy + sh - 1 : m_clip_rect.y2;
        if (x0 > x1 || y0 > y1)
            return;

        for (int y = y0; y <= y1; y++) {
            int sy = y - dy;
            typename SrcPixelFormatRenderer::row_data rw = from.row(sy);
            if (!rw.ptr)
                continue;

            int lx0 = x0;
            int lx1 = x1;
            int sx0 = lx0 - dx;
            int sx1 = lx1 - dx;
            if (rw.x1 > sx0) sx0 = rw.x1;
            if (rw.x2 < sx1) sx1 = rw.x2;
            if (sx0 > sx1)
                continue;
            lx0 = sx0 + dx;
            lx1 = sx1 + dx;

            if (y >= ey1 && y <= ey2 && ex1 <= lx1 && ex2 >= lx0) {
                int le = ex1 - 1;
                if (le > lx1) le = lx1;
                if (le >= lx0)
                    m_pixfmt->blend_from(from, lx0, y, lx0 - dx, sy, le - lx0 + 1, cover_full);
                int rs = ex2 + 1;
                if (rs < lx0) rs = lx0;
                if (rs <= lx1)
                    m_pixfmt->blend_from(from, rs, y, rs - dx, sy, lx1 - rs + 1, cover_full);
            } else {
                m_pixfmt->blend_from(from, lx0, y, lx0 - dx, sy, lx1 - lx0 + 1, cover_full);
            }
        }
    }

    void blend_hline(int x1, int y, int x2, const color_type& c, cover_type cover)
    {
        normalize(x1, x2);
        if (m_is_path_clip) {
            if (!clip_spans_enabled()) {
                for (int i = 0; i < (x2 - x1) + 1; i++)
                    if (pixel_in_path(x1 + i, y)) {
                        m_pixfmt->blend_pixel(x1 + i, y, c, cover);
                    }
                return;
            }
            if (!prepare_clip_row(y))
                return;
            const gfx_scanline_bin::span* sp = m_clip_row.begin();
            for (unsigned int i = 0; i < m_clip_row_num; i++, sp++) {
                int a, b;
                if (clip_span_range(sp->x, sp->x + sp->len - 1, x1, x2, a, b))
                    m_pixfmt->blend_hline(a, y, b - a + 1, c, cover);
            }
        } else {
            if (y > ymax() || y < ymin()) {
                return;
            }

            if (x1 > xmax() || x2 < xmin()) {
                return;
            }

            if (x1 < xmin()) {
                x1 = xmin();
            }

            if (x2 > xmax()) {
                x2 = xmax();
            }

            m_pixfmt->blend_hline(x1, y, x2 - x1 + 1, c, cover);
        }
    }

    void blend_solid_hspan(int x, int y, int len, const color_type& c, const cover_type* covers)
    {
        if (m_is_path_clip) {
            if (!clip_spans_enabled()) {
                for (int i = 0; i < len; i++)
                    if (pixel_in_path(x + i, y)) {
                        m_pixfmt->blend_pixel(x + i, y, c, covers[i]);
                    }
                return;
            }
            if (!prepare_clip_row(y))
                return;
            const gfx_scanline_bin::span* sp = m_clip_row.begin();
            for (unsigned int i = 0; i < m_clip_row_num; i++, sp++) {
                int a, b;
                if (clip_span_range(sp->x, sp->x + sp->len - 1, x, x + len - 1, a, b))
                    m_pixfmt->blend_solid_hspan(a, y, b - a + 1, c, covers + (a - x));
            }
        } else {
            if (y > ymax() || y < ymin()) {
                return;
            }

            if (x < xmin()) {
                len -= (xmin() - x);
                if (len <= 0) {
                    return;
                }

                covers += (xmin() - x);
                x = xmin();
            }

            if (x + len > xmax()) {
                len = xmax() - x + 1;
                if (len <= 0) {
                    return;
                }
            }

            m_pixfmt->blend_solid_hspan(x, y, len, c, covers);
        }
    }

    void blend_color_hspan(int x, int y, int len, const color_type* colors,
                           const cover_type* covers, cover_type cover = cover_full)
    {
        if (m_is_path_clip) {
            if (!clip_spans_enabled()) {
                for (int i = 0; i < len; i++)
                    if (pixel_in_path(x + i, y)) {
                        m_pixfmt->blend_pixel(x + i, y, colors[i], covers[i]);
                    }
                return;
            }
            if (!prepare_clip_row(y))
                return;
            const gfx_scanline_bin::span* sp = m_clip_row.begin();
            for (unsigned int i = 0; i < m_clip_row_num; i++, sp++) {
                int a, b;
                if (clip_span_range(sp->x, sp->x + sp->len - 1, x, x + len - 1, a, b)) {
                    int off = a - x;
                    m_pixfmt->blend_color_hspan(a, y, b - a + 1,
                                                colors + off,
                                                covers ? covers + off : 0, cover);
                }
            }
        } else {
            if (y > ymax() || y < ymin()) {
                return;
            }

            if (x < xmin()) {
                int d = xmin() - x;
                len -= d;
                if (len <= 0) {
                    return;
                }

                if (covers) {
                    covers += d;
                }

                colors += d;
                x = xmin();
            }

            if (x + len > xmax()) {
                len = xmax() - x + 1;
                if (len <= 0) {
                    return;
                }
            }

            m_pixfmt->blend_color_hspan(x, y, len, colors, covers, cover);
        }
    }

private:
    static bool clip_spans_enabled()
    {
        static int env = -1;
        if (env < 0) {
            const char* e = getenv("AGB_CLIP_SPANS");
            env = (e && e[0] == '0') ? 0 : 1;
        }
        return env != 0;
    }

    /* Resolve a path-clipped scanline to its inside x spans once per row.
     * The previous implementation called m_clip_path.hit_test() for every
     * pixel; hit_test() sweeps the row cells from the start for each x, so a
     * full rounded-rect background fill did O(width^2) cell scans per row.
     * sweep_scanline() emits the same non-zero coverage spans in one pass. */
    bool prepare_clip_row(int y)
    {
        if (y < m_clip_rect.y1 || y > m_clip_rect.y2)
            return false;
        if (m_clip_row_valid && m_clip_row_y == y)
            return m_clip_row_num > 0;
        m_clip_row_valid = true;
        m_clip_row_y = y;
        m_clip_row_num = 0;
        if (m_clip_rect.x1 > m_clip_rect.x2)
            return false;
        if (!m_clip_path.navigate_scanline(y))
            return false;
        m_clip_row.reset(m_clip_rect.x1, m_clip_rect.x2);
        if (m_clip_path.sweep_scanline(m_clip_row) && m_clip_row.y() == y)
            m_clip_row_num = m_clip_row.num_spans();
        return m_clip_row_num > 0;
    }

    bool clip_span_range(int sx, int ex, int x1, int x2, int& a, int& b) const
    {
        a = sx > x1 ? sx : x1;
        if (a < m_clip_rect.x1)
            a = m_clip_rect.x1;
        b = ex < x2 ? ex : x2;
        if (b > m_clip_rect.x2)
            b = m_clip_rect.x2;
        return a <= b;
    }

    void normalize(int& min, int& max)
    {
        if (min > max) {
            int tmp = max;
            max = min;
            min = tmp;
        }
    }

    bool inbox(int x, int y) const
    {
        return x >= m_clip_rect.x1 && y >= m_clip_rect.y1
               && x <= m_clip_rect.x2 && y <= m_clip_rect.y2;
    }

    bool pixel_in_path(int x, int y)
    {
        if (!inbox(x, y)) {
            return false;
        }

        if (!m_clip_path.hit_test(x, y)) {
            return false;
        }

        return true;
    }

    rect clip_rect_area(rect& dst, rect& src, int wsrc, int hsrc) const
    {
        rect rc(0, 0, 0, 0);
        rect cb = clip_rect();
        ++cb.x2;
        ++cb.y2;

        if (src.x1 < 0) {
            dst.x1 -= src.x1;
            src.x1 = 0;
        }

        if (src.y1 < 0) {
            dst.y1 -= src.y1;
            src.y1 = 0;
        }

        if (src.x2 > wsrc) { src.x2 = wsrc; }
        if (src.y2 > hsrc) { src.y2 = hsrc; }

        if (dst.x1 < cb.x1) {
            src.x1 += cb.x1 - dst.x1;
            dst.x1 = cb.x1;
        }

        if (dst.y1 < cb.y1) {
            src.y1 += cb.y1 - dst.y1;
            dst.y1 = cb.y1;
        }

        if (dst.x2 > cb.x2) { dst.x2 = cb.x2; }
        if (dst.y2 > cb.y2) { dst.y2 = cb.y2; }

        rc.x2 = dst.x2 - dst.x1;
        rc.y2 = dst.y2 - dst.y1;

        if (rc.x2 > src.x2 - src.x1) { rc.x2 = src.x2 - src.x1; }
        if (rc.y2 > src.y2 - src.y1) { rc.y2 = src.y2 - src.y1; }

        return rc;
    }

private:
    gfx_renderer(const gfx_renderer&);
    gfx_renderer& operator=(const gfx_renderer&);

    pixfmt_type* m_pixfmt;
    rect m_clip_rect;
    bool m_is_path_clip;
    gfx_rasterizer_scanline_aa<> m_clip_path;
    gfx_scanline_bin m_clip_row;
    int m_clip_row_y;
    unsigned int m_clip_row_num;
    bool m_clip_row_valid;
};

}
#endif /*_GFX_RENDERER_H_*/
