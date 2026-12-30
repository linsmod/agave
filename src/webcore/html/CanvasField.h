/*
 * Canvas 2D field-driven progressive fill support.
 *
 * Opt-in through AGB_CANVAS_FIELD=tile16 (CANVAS_CPU_FIELD is accepted as a
 * compatibility alias). The first large fillRect of each browser frame is
 * masked by the selected field, so skipped pixels keep the previous frame's
 * pixels while foreground drawing on top stays crisp.
 */
#ifndef CanvasField_h
#define CanvasField_h

namespace WebCore {

bool canvasFieldTile16Enabled();
void canvasFieldAdvanceFrame();
unsigned canvasFieldFrame();

int canvasFieldTile16Step(int width, int height);
int canvasFieldTile16Period(int width, int height);
void canvasFieldBeginTile16Mask(int tileFrame, int width, int height);
void canvasFieldEndTile16Mask();

} // namespace WebCore

#endif