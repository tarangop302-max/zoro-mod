#ifndef UI_OVERLAY_H
#define UI_OVERLAY_H

#include <thermite.h>

void ui_overlay(tenv* env);

/* Where the leaderboard was drawn this frame (screen pixels), so other HUD
 * pieces -- the NTL players box -- can sit right under it and match its
 * width and text size. valid is false when no leaderboard is on screen.
 * bottom is the y just below the last row; text_px is the row font size. */
typedef struct {
  bool valid;
  float x, y, w, bottom, text_px;
} ui_leaderboard_rect;
void ui_overlay_get_leaderboard_rect(ui_leaderboard_rect* out);

#endif
