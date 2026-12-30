/* Picasso - a vector graphics library
 *
 * Copyright (C) 2013 Zhang Ji Peng
 * Contact: onecoolx@gmail.com
 */

#include <stdio.h>
#include <stdlib.h>
#include "common.h"
#include "device.h"
#include "graphic_path.h"
#include "geometry.h"
#include "convert.h"

#include "picasso_global.h"
#include "picasso_private.h"
#include "picasso_painter.h"
#include "picasso_font.h"

#define MAX_SIGNATURE_BUFFER_LEN (MAX_FONT_NAME_LENGTH + 128)

namespace picasso {

font_engine::font_engine(unsigned int max_fonts)
    : m_fonts(pod_allocator<font_adapter*>::allocate(max_fonts))
    , m_current(0)
    , m_max_fonts(max_fonts)
    , m_num_fonts(0)
    , m_signature(0)
    , m_stamp_change(false)
    , m_antialias(false)
{
    memset(m_fonts, 0, sizeof(font_adapter*) * max_fonts);
    m_signature = (char*)mem_calloc(1, MAX_SIGNATURE_BUFFER_LEN);
}

font_engine::~font_engine()
{
    if (m_signature) {
        mem_free(m_signature);
    }

    for (unsigned int i = 0; i < m_num_fonts; ++i) {
        delete m_fonts[i];
    }

    pod_allocator<font_adapter*>::deallocate(m_fonts, m_max_fonts);
}

void font_engine::set_antialias(bool b)
{
    if (m_antialias != b) {
        m_antialias = b;
        m_stamp_change = true;
    }
}

void font_engine::set_transform(const trans_affine& mtx)
{
    if (m_affine != mtx) {
        m_affine = mtx;
        m_stamp_change = true;
    }
}

int font_engine::find_font(const char* font_signature)
{
    for (unsigned int i = 0; i < m_num_fonts; i++) {
        if (strcmp(m_fonts[i]->signature(), font_signature) == 0) {
            return (int)i;
        }
    }
    return -1;
}

bool font_engine::create_font(const font_desc& desc)
{
    if (!font_adapter::create_signature(desc, m_affine, m_antialias, m_signature)) {
        return false;
    }

    if (m_current) {
        m_current->deactive();
    }

    int idx = find_font(m_signature);
    if (idx >= 0) {
        m_current = m_fonts[idx];
    } else {
        if (m_num_fonts >= m_max_fonts) {
            delete m_fonts[0];
            mem_copy(m_fonts, m_fonts + 1, (m_max_fonts - 1) * sizeof(font_adapter*));
            m_num_fonts = m_max_fonts - 1;
        }

        m_fonts[m_num_fonts] = new font_adapter(desc, m_signature, m_affine, m_antialias);
        m_current = m_fonts[m_num_fonts];
        m_num_fonts++;
    }

    m_current->active();
    m_stamp_change = false;
    return true;
}

bool font_engine::initialize(void)
{
    return platform_font_init();
}

void font_engine::shutdown(void)
{
    platform_font_shutdown();
}

// font adapter
bool font_adapter::create_signature(const font_desc& desc, const trans_affine& mtx, bool anti, char* recv_sig)
{
    if (!recv_sig) {
        return false; //out of memory.
    }

    recv_sig[0] = 0;

    snprintf(recv_sig, MAX_SIGNATURE_BUFFER_LEN - 1,
             "%s,%d,%3d,%3d,%d,%d,%d,%d-",
             desc.name(),
             desc.charset(),
             (int)desc.height(),
             (int)desc.weight(),
             (int)desc.italic(),
             (int)desc.hint(),
             (int)desc.flip_y(),
             (int)anti);

    char mbuf[64] = {0};
    snprintf(mbuf, 64,
             "%08X%08X%08X%08X%08X%08X",
             fxmath::flt_to_fixed(SCALAR_TO_FLT(mtx.sx())),
             fxmath::flt_to_fixed(SCALAR_TO_FLT(mtx.sy())),
             fxmath::flt_to_fixed(SCALAR_TO_FLT(mtx.shx())),
             fxmath::flt_to_fixed(SCALAR_TO_FLT(mtx.shy())),
             fxmath::flt_to_fixed(SCALAR_TO_FLT(mtx.tx())),
             fxmath::flt_to_fixed(SCALAR_TO_FLT(mtx.ty())));

    strcat(recv_sig, mbuf);
    return true;
}

void font_adapter::active(void)
{
    m_impl->active();
    m_prev_glyph = m_last_glyph = 0;
}

void font_adapter::deactive(void)
{
    m_prev_glyph = m_last_glyph = 0;
    m_impl->deactive();
}

void font_adapter::add_kerning(scalar* x, scalar* y)
{
    if (m_prev_glyph && m_last_glyph) {
        m_impl->add_kerning(m_prev_glyph->index, m_last_glyph->index, x, y);
    }
}

const glyph* font_adapter::get_glyph(unsigned int code)
{
    const glyph* gl = m_cache->find_glyph(code);
    if (gl) {
        m_prev_glyph = m_last_glyph;
        m_last_glyph = gl;
        return gl;
    } else {
        if (m_impl->prepare_glyph(code)) {
            m_prev_glyph = m_last_glyph;
            gl = m_cache->cache_glyph(code,
                                      m_impl->glyph_index(),
                                      m_impl->data_size(),
                                      m_impl->data_type(),
                                      m_impl->bounds(),
                                      m_impl->height(),
                                      m_impl->advance_x(),
                                      m_impl->advance_y());
            m_impl->write_glyph_to(gl->data);
            m_last_glyph = gl;
            return gl;
        }
    }
    return 0;
}

bool font_adapter::generate_raster(const glyph* g, scalar x, scalar y)
{
    if (g) {
        if (g->type == glyph_type_mono) {
            m_mono_storage.serialize_from(g->data, g->data_size, x, y);
            return true;
        } else {
            unsigned int count = 0;
            unsigned int offset = sizeof(unsigned int);
            mem_copy(&count, g->data, offset);
            m_path_adaptor.serialize_from(count, g->data + offset, g->data_size - offset);
            m_path_adaptor.translate(x, y);
        }
        return true;
    } else {
        return false;
    }
}

font_adapter::gray_glyph_raster* font_adapter::find_gray_glyph(unsigned int code)
{
    unsigned int bucket = code & (gray_glyph_buckets - 1);
    for (gray_glyph_raster* e = m_gray_glyphs[bucket]; e; e = e->next) {
        if (e->code == code) {
            return e;
        }
    }
    return 0;
}

font_adapter::gray_glyph_raster* font_adapter::add_gray_glyph(unsigned int code, byte* data, unsigned int size)
{
    if (m_gray_glyph_count >= gray_glyph_max) {
        // Bounded per font: once full, further glyphs keep using the outline path.
        mem_free(data);
        return 0;
    }
    gray_glyph_raster* e = (gray_glyph_raster*)mem_malloc(sizeof(gray_glyph_raster));
    if (!e) {
        mem_free(data);
        return 0;
    }
    e->code = code;
    e->data = data;
    e->size = size;
    unsigned int bucket = code & (gray_glyph_buckets - 1);
    e->next = m_gray_glyphs[bucket];
    m_gray_glyphs[bucket] = e;
    m_gray_glyph_count++;
    return e;
}

void font_adapter::clear_gray_glyphs(void)
{
    for (unsigned int i = 0; i < gray_glyph_buckets; ++i) {
        gray_glyph_raster* e = m_gray_glyphs[i];
        while (e) {
            gray_glyph_raster* next = e->next;
            if (e->data) {
                mem_free(e->data);
            }
            mem_free(e);
            e = next;
        }
        m_gray_glyphs[i] = 0;
    }
    m_gray_glyph_count = 0;
}

int font_adapter::prepare_gray_glyph(const glyph* g, scalar x, scalar y, scalar tx, scalar ty)
{
    if (!g) {
        return 0;
    }
    if (g->type != glyph_type_outline) {
        return -1;
    }
    if (!g->data || !g->data_size) {
        return 0;
    }
    static int cache_enabled = -1;
    if (cache_enabled < 0) {
        const char* env = getenv("AGB_GLYPH_CACHE");
        cache_enabled = (env && env[0] == '0') ? 0 : 1;
    }
    if (!cache_enabled) {
        return -1;
    }

    scalar px = x + tx;
    scalar py = y + ty;
    // The cached raster carries no sub-pixel phase: integer device positions only.
    // (Callers round-trip the baseline through the font ascent, so allow the
    // float noise of that hop and snap to the nearest integer.)
    scalar rx = Floor(px + FLT_TO_SCALAR(0.5f));
    scalar ry = Floor(py + FLT_TO_SCALAR(0.5f));
    scalar ex = px - rx;
    scalar ey = py - ry;
    if (ex < 0) { ex = -ex; }
    if (ey < 0) { ey = -ey; }
    if (ex > FLT_TO_SCALAR(0.001f) || ey > FLT_TO_SCALAR(0.001f)) {
        return -1;
    }
    px = rx;
    py = ry;

    gray_glyph_raster* e = find_gray_glyph(g->code);
    if (!e) {
        byte* data = 0;
        unsigned int size = 0;
        if (!m_impl->rasterize_gray_glyph(g->data, g->data_size, &data, &size)) {
            return -1;
        }
        if (!data || !size) {
            return 0;
        }
        e = add_gray_glyph(g->code, data, size);
        if (!e) {
            return -1;
        }
    }

    m_gray_storage.serialize_from(e->data, e->size, px, py);
    return 1;
}

}
