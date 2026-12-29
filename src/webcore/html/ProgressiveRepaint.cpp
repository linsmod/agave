/*
 * Progressive repaint (tile16 schedule) shared support.
 *
 * tile16 layout (same as canvas-cpp):
 *   - one 16x16 tile is split into 4x4 blocks (cells 0..F, row-major);
 *   - odd (tx + ty) tiles are rotated 90 degrees clockwise (rx = 15 - ly,
 *     ry = lx) so the checkerboard of pasted tiles alternates orientation;
 *   - draw order of cells is 0 5 9 C F A 6 3 7 B E D 8 4 1 2;
 *   - step is 4 ranks/frame (4 frames per cycle) normally and 2 ranks/frame
 *     (8 frames per cycle) when the canvas's largest edge exceeds 3072 px;
 *   - 16 is a power of two and tile parity repeats every two tiles, so the
 *     precomputed mask is one 32x32 period table indexed by (x & 31, y & 31).
 */

#include "config.h"
#include "ProgressiveRepaint.h"

#include <picasso/picasso.h>
#include <cstdlib>
#include <cstring>

namespace WebCore {

namespace {

static unsigned g_progressiveRepaintFrame = 1;
static int g_progressiveCanvasTile16Enabled = -1;
static int g_progressiveBackgroundTile16Enabled = -1;

static const unsigned char kTile16Order[16] = {
    0x0, 0x5, 0x9, 0xC, 0xF, 0xA, 0x6, 0x3,
    0x7, 0xB, 0xE, 0xD, 0x8, 0x4, 0x1, 0x2
};

static unsigned char g_tile16Rank[32 * 32];
static unsigned char g_tile16Table[2][8][32 * 32];
static bool g_tile16LutReady = false;

struct Tile16SelectorUser {
    const unsigned char* mask;
};

static unsigned char g_tile16CurrentMask[32 * 32];

static void initTile16Lut()
{
    if (g_tile16LutReady)
        return;

    unsigned char rankByCell[16];
    for (int r = 0; r < 16; ++r)
        rankByCell[kTile16Order[r]] = static_cast<unsigned char>(r);

    for (int ty = 0; ty < 2; ++ty) {
        for (int tx = 0; tx < 2; ++tx) {
            for (int ly = 0; ly < 16; ++ly) {
                for (int lx = 0; lx < 16; ++lx) {
                    int rx = lx;
                    int ry = ly;
                    if (((tx + ty) & 1) != 0) {
                        rx = 15 - ly;
                        ry = lx;
                    }
                    int cx = rx / 4;
                    int cy = ry / 4;
                    int cell = cy * 4 + cx;
                    g_tile16Rank[(ty * 16 + ly) * 32 + (tx * 16 + lx)] =
                        rankByCell[cell];
                }
            }
        }
    }

    for (int level = 0; level < 2; ++level) {
        int step = level == 0 ? 4 : 2;
        int period = 16 / step;
        for (int frame = 0; frame < period; ++frame) {
            for (int i = 0; i < 32 * 32; ++i) {
                int rank = g_tile16Rank[i];
                g_tile16Table[level][frame][i] =
                    (rank >= frame * step && rank < (frame + 1) * step) ? 1 : 0;
            }
        }
    }
    g_tile16LutReady = true;
}

static float PICAPI progressiveTile16Func(int x, int y, double /*t*/, void* user)
{
    Tile16SelectorUser* p = static_cast<Tile16SelectorUser*>(user);
    if (!p || !p->mask)
        return 0.0f;
    int xx = x & 31;
    int yy = y & 31;
    return p->mask[(yy << 5) + xx] ? 1.0f : 0.0f;
}

static bool envTurnsOnTile16(const char* value)
{
    if (!value || !*value)
        return false;
    return !strcmp(value, "tile16") || !strcmp(value, "TILE16") || !strcmp(value, "16");
}

} // namespace

bool progressiveCanvasTile16Enabled()
{
    if (g_progressiveCanvasTile16Enabled < 0) {
        const char* value = getenv("AGB_PROGRESSIVE_CANVAS");
        g_progressiveCanvasTile16Enabled = envTurnsOnTile16(value) ? 1 : 0;
    }
    return g_progressiveCanvasTile16Enabled == 1;
}

bool progressiveBackgroundTile16Enabled()
{
    if (g_progressiveBackgroundTile16Enabled < 0) {
        const char* value = getenv("AGB_PROGRESSIVE_BACKGROUND");
        bool disable = value && (!strcmp(value, "0") || !strcmp(value, "off")
                                  || !strcmp(value, "false") || !strcmp(value, "OFF")
                                  || !strcmp(value, "FALSE"));
        g_progressiveBackgroundTile16Enabled = disable ? 0 : 1;
    }
    return g_progressiveBackgroundTile16Enabled == 1;
}

void progressiveRepaintAdvanceFrame()
{
    ++g_progressiveRepaintFrame;
    if (!g_progressiveRepaintFrame)
        g_progressiveRepaintFrame = 1;
}

unsigned progressiveRepaintFrame()
{
    return g_progressiveRepaintFrame;
}

int progressiveRepaintTile16Step(int width, int height)
{
    int maxEdge = width > height ? width : height;
    return maxEdge > 3072 ? 2 : 4;
}

int progressiveRepaintTile16Period(int width, int height)
{
    return 16 / progressiveRepaintTile16Step(width, height);
}

void progressiveRepaintBeginTile16Mask(int tileFrame, int width, int height)
{
    initTile16Lut();
    int step = progressiveRepaintTile16Step(width, height);
    int level = step == 2 ? 1 : 0;
    int period = 16 / step;
    int frame = period > 0 ? ((tileFrame % period) + period) % period : 0;
    std::memcpy(g_tile16CurrentMask, g_tile16Table[level][frame], sizeof(g_tile16CurrentMask));

    static Tile16SelectorUser s_user;
    s_user.mask = g_tile16CurrentMask;

    ps_repaint_mask mask;
    std::memset(&mask, 0, sizeof(mask));
    mask.func = progressiveTile16Func;
    mask.user = &s_user;
    mask.t = 0.0;
    mask.threshold = 0.5f;
    mask.width = width;
    mask.height = height;
    mask.tile = g_tile16CurrentMask;
    mask.tile_width = 32;
    mask.tile_height = 32;
    ps_set_repaint_mask(&mask);
}

void progressiveRepaintEndTile16Mask()
{
    ps_set_repaint_mask(0);
}

} // namespace WebCore