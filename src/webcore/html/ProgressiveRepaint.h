/*
 * Progressive repaint (tile16 schedule) shared support.
 *
 * Canvas 2D is opt-in through AGB_PROGRESSIVE_CANVAS=tile16. The first large
 * fillRect of each browser frame is masked by the tile16 repaint mask, so
 * skipped pixels keep the previous frame's pixels while foreground drawing on
 * top stays crisp.
 */
#ifndef ProgressiveRepaint_h
#define ProgressiveRepaint_h

namespace WebCore {

bool progressiveCanvasTile16Enabled();
// Page backgrounds use tile16 by default when the viewport is larger than
// 320x480 and the root/body background has an explicit paint.
// AGB_PROGRESSIVE_BACKGROUND=0/off disables it for A/B testing.
bool progressiveBackgroundTile16Enabled();
void progressiveRepaintAdvanceFrame();
unsigned progressiveRepaintFrame();

int progressiveRepaintTile16Step(int width, int height);
int progressiveRepaintTile16Period(int width, int height);
void progressiveRepaintBeginTile16Mask(int tileFrame, int width, int height);
void progressiveRepaintEndTile16Mask();

} // namespace WebCore

#endif