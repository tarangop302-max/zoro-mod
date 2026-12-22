#ifdef ANDROID
#include "../android_glfw_shim.h"

#ifndef IM_COL32
#define IM_COL32(R,G,B,A) \
  crystal_tint_u32((((ImU32)(A)<<24)|((ImU32)(B)<<16)|((ImU32)(G)<<8)|((ImU32)(R)<<0)))
#endif
#endif
#include "ui_overlay.h"

#include <math.h>
#include <stdio.h>
#include <string.h>
#include "../user.h"
#include "../network/server.h"
#include "../ui/crystal_theme.h"
#include "../arrow_styles.h"
#include "net_graph.h"
#include "user_settings.h"
#include "sbot.h"
#include "ntl_team.h"
#include "lifetime_stats.h"
#include "global_chat.h"
#include "lb_text_fx.h"
#include "../arrow_shapes.h"

/* Moves a point on the touch-arrow cursor away from (k > 1) or toward (k < 1)
   the head along the same line from the head, so the direction (and so the
   steering) never changes. Used for both the drawn arrow and the laser so the
   laser always ends exactly at the arrow. Kept inside the screen. */
static void arrow_start_point(float k, float sw, float sh, float* x, float* y) {
  if (k == 1.0f) return;
  float sdx = *x - sw * 0.5f;
  float sdy = *y - sh * 0.5f;
  if (k > 1.0f) {
    float lim_x = sw * 0.5f * 0.94f;
    float lim_y = sh * 0.5f * 0.94f;
    if (fabsf(sdx) * k > lim_x) k = lim_x / fabsf(sdx);
    if (fabsf(sdy) * k > lim_y) k = lim_y / fabsf(sdy);
    if (k < 1.0f) k = 1.0f;
  }
  *x = sw * 0.5f + sdx * k;
  *y = sh * 0.5f + sdy * k;
}
#ifdef ANDROID
#include "../android_glfw_shim.h"
#endif

/*
 * Shared by the leaderboard, teammates list, and (for resizing)
 * the leaderboard's corner handle, all under the dedicated HUD
 * layout editor screen (see ui/hud_layout_editor.c) reached via
 * "Adjust HUD Layout" in Settings -- unlike the minimap's own
 * separate move+resize editor further down, gated by its own
 * `minimap_drag_enabled` setting, these are only draggable while
 * actually on that screen. `edit_action`/`drag_dx`/`drag_dy`/
 * `was_editing` are each caller's own persistent (static) state;
 * `pos_custom`/`rel_x`/`rel_y` point at the matching user_settings
 * fields to update.
 */
#ifdef ANDROID
static void hud_layout_drag_rect(
    tenv* env, user_settings* usrs, tcontext* ctx, ImGuiStyle* style,
    float x, float y, float w, float h,
    bool* pos_custom, float* rel_x, float* rel_y,
    int* edit_action, float* drag_dx, float* drag_dy, bool* was_editing) {
  if (env->usr->gdata.curr_screen == HUD_LAYOUT_EDITOR) {
    float hit_pad = 10.0f;
    android_ui_capture_rect(x - hit_pad, y - hit_pad, x + w + hit_pad,
                            y + h + hit_pad);

    touch_state* ui = &env->wnd->ui_touch;
    if (ui->just_down && *edit_action == 0 && ui->x >= x - hit_pad &&
        ui->x <= x + w + hit_pad && ui->y >= y - hit_pad &&
        ui->y <= y + h + hit_pad) {
      *edit_action = 1;
      *was_editing = true;
      *drag_dx = ui->x - x;
      *drag_dy = ui->y - y;
    }

    if (*edit_action == 1 && ui->down) {
      float nx = ui->x - *drag_dx;
      float ny = ui->y - *drag_dy;
      nx = fmaxf(style->WindowPadding.x,
                fminf(nx, ctx->size[0] - w - style->WindowPadding.x));
      ny = fmaxf(style->WindowPadding.y,
                fminf(ny, ctx->size[1] - h - style->WindowPadding.y));
      *pos_custom = true;
      *rel_x = nx / ctx->size[0];
      *rel_y = ny / ctx->size[1];
    } else if (*edit_action == 1 && !ui->down) {
      *edit_action = 0;
      if (*was_editing) save_user_settings(usrs);
      *was_editing = false;
    }

    ImDrawList* edit_dl =
        igGetForegroundDrawList_ViewportPtr(igGetMainViewport());
    ImDrawList_AddRect(edit_dl, (ImVec2){x, y}, (ImVec2){x + w, y + h},
                       IM_COL32(255, 255, 255, 130), 4.0f, 0, 1.5f);
  } else if (*edit_action != 0) {
    *edit_action = 0;
    *was_editing = false;
  }
}

/*
 * Bottom-right corner resize handle for the leaderboard, adjusting
 * its scale (font size and everything derived from it) rather than
 * an independent width/height -- the table's own content dictates
 * its size, there's nothing else to resize. `base_w`/`base_x`/
 * `base_y`/`base_scale` are the caller's own persistent (static)
 * state, capturing the box's size/position/scale at the moment the
 * drag starts so the resulting scale stays proportional to how far
 * the corner has actually moved, the same way the minimap's own
 * resize handle works.
 */
static void hud_layout_resize_handle(
    tenv* env, user_settings* usrs, float x, float y, float w, float h,
    float* scale, float scale_min, float scale_max,
    int* edit_action, float* base_x, float* base_y, float* base_w,
    float* base_scale, bool* was_editing) {
  if (env->usr->gdata.curr_screen == HUD_LAYOUT_EDITOR) {
    float handle = 22.0f;
    float hx0 = x + w - handle * 0.5f;
    float hy0 = y + h - handle * 0.5f;
    float hx1 = x + w + handle;
    float hy1 = y + h + handle;

    android_ui_capture_rect(hx0, hy0, hx1, hy1);

    touch_state* ui = &env->wnd->ui_touch;
    if (ui->just_down && *edit_action == 0 && ui->x >= hx0 && ui->x <= hx1 &&
        ui->y >= hy0 && ui->y <= hy1) {
      *edit_action = 2;
      *was_editing = true;
      *base_x = x;
      *base_y = y;
      *base_w = w > 1.0f ? w : 1.0f;
      *base_scale = *scale;
    }

    if (*edit_action == 2 && ui->down) {
      float desired_w = fmaxf(60.0f, ui->x - *base_x);
      float ratio = desired_w / *base_w;
      float new_scale = *base_scale * ratio;
      if (new_scale < scale_min) new_scale = scale_min;
      if (new_scale > scale_max) new_scale = scale_max;
      *scale = new_scale;
    } else if (*edit_action == 2 && !ui->down) {
      *edit_action = 0;
      if (*was_editing) save_user_settings(usrs);
      *was_editing = false;
    }

    ImDrawList* edit_dl =
        igGetForegroundDrawList_ViewportPtr(igGetMainViewport());
    ImDrawList_AddRectFilled(
        edit_dl, (ImVec2){x + w - handle, y + h - handle},
        (ImVec2){x + w + handle * 0.4f, y + h + handle * 0.4f},
        IM_COL32(255, 255, 255, 90), 3.0f, 0);
  } else if (*edit_action == 2) {
    *edit_action = 0;
    *was_editing = false;
  }
}
#endif


/* ---------------------------------------------------------------------------
 * Centre ring + assist turn path (ported from NTL).
 * ------------------------------------------------------------------------- */

#define TP_MAX_POINTS 6100

typedef struct tp_point {
  float x;
  float y;
} tp_point;

/* Simulate the path the local snake follows if it turns as hard as it can in
 * one direction (`sign` = -1 turns counter-clockwise, +1 clockwise), using the
 * same turn-rate / step-length formulas as the game loop (oef.c). Stops after
 * one full revolution. Returns the number of points written to `out`
 * (including the head position), or 0 if the snake can't be simulated. */
static int tp_simulate(const snake* me, const game_data* gdata, int sign,
                       tp_point* out) {
  float sp = me->sp;
  if (!(sp > 0.0f)) return 0;

  float spangdv = gdata->data.spangdv > 0.0f ? gdata->data.spangdv : 4.8f;
  float scang = me->scang;
  if (!(scang > 0.0f))
    scang = .13f + .87f * powf((7.0f - me->sc) / 6.0f, 2.0f);
  float spang = me->spang;
  if (!(spang > 0.0f)) spang = fminf(1.0f, sp / spangdv);

  float turn = gdata->data.mamu * scang * spang; /* radians per tick */
  if (!(turn > 0.0f)) return 0;

  float msl = me->msl > 0.0f ? me->msl : 42.0f;
  float step = sp / 4.0f;
  if (step > msl) step = msl;

  const float two_pi = 6.2831853f;
  int max_ticks = (int)ceilf(two_pi / turn) + 32;
  if (max_ticks < 120) max_ticks = 120;
  if (max_ticks > TP_MAX_POINTS - 1) max_ticks = TP_MAX_POINTS - 1;

  float x = me->xx + me->fx;
  float y = me->yy + me->fy;
  float ang = me->ang;
  float turned = 0.0f;
  int n = 0;
  out[n++] = (tp_point){x, y};
  for (int i = 0; i < max_ticks && turned < two_pi; i++) {
    ang += (float)sign * turn;
    if (ang < 0.0f)
      ang += two_pi;
    else if (ang >= two_pi)
      ang -= two_pi;
    turned += turn;
    x += cosf(ang) * step;
    y += sinf(ang) * step;
    out[n++] = (tp_point){x, y};
  }
  return n;
}

/* True when the middle part of the path (25%..75%, like NTL) passes within
 * `radius` of any other snake's body. */
static bool tp_hits_enemy(const snake* me, const game_data* gdata,
                          const tp_point* p, int n, float radius) {
  int a = (int)floorf(0.25f * n);
  int b = (int)floorf(0.75f * n);
  if (b - a < 2) {
    a = 0;
    b = n;
  }
  if (b > n) b = n;
  if (b - a < 1) return false;

  float minx = p[a].x, maxx = p[a].x, miny = p[a].y, maxy = p[a].y;
  for (int i = a; i < b; i++) {
    if (p[i].x < minx) minx = p[i].x;
    if (p[i].x > maxx) maxx = p[i].x;
    if (p[i].y < miny) miny = p[i].y;
    if (p[i].y > maxy) maxy = p[i].y;
  }

  float r2 = radius * radius;
  int snakes_len = tdarray_length(gdata->data.snakes);
  for (int si = 0; si < snakes_len; si++) {
    const snake* o = gdata->data.snakes + si;
    if (o->dead || o->id == me->id || !o->pts) continue;
    int pts_len = tdarray_length(o->pts);
    for (int k = 0; k < pts_len; k++) {
      const body_part* bp = o->pts + k;
      if (bp->dying) continue;
      float bx = bp->xx + bp->fx;
      float by = bp->yy + bp->fy;
      if (bx < minx - radius || bx > maxx + radius || by < miny - radius ||
          by > maxy + radius)
        continue;
      for (int i = a; i < b; i++) {
        float dx = p[i].x - bx;
        float dy = p[i].y - by;
        if (dx * dx + dy * dy < r2) return true;
      }
    }
  }
  return false;
}

/* Draw p[from..to) as a dashed polyline in screen space. */
static void tp_draw_dashed(ImDrawList* dl, const tp_point* p, int from, int to,
                           float mww2, float mhh2, float view_x, float view_y,
                           float gsc, ImU32 col, float thickness, float dash,
                           float gap) {
  if (to - from < 2) return;
  float rem = dash;
  bool on = true;
  ImVec2 prev = {mww2 + (p[from].x - view_x) * gsc,
                 mhh2 + (p[from].y - view_y) * gsc};
  for (int i = from + 1; i < to; i++) {
    ImVec2 cur = {mww2 + (p[i].x - view_x) * gsc,
                  mhh2 + (p[i].y - view_y) * gsc};
    float dx = cur.x - prev.x;
    float dy = cur.y - prev.y;
    float len = sqrtf(dx * dx + dy * dy);
    if (len > 0.0001f) {
      float ux = dx / len;
      float uy = dy / len;
      float pos = 0.0f;
      while (len - pos > 0.0001f) {
        float take = fminf(rem, len - pos);
        if (on) {
          ImDrawList_AddLine(
              dl, (ImVec2){prev.x + ux * pos, prev.y + uy * pos},
              (ImVec2){prev.x + ux * (pos + take), prev.y + uy * (pos + take)},
              col, thickness);
        }
        pos += take;
        rem -= take;
        if (rem <= 0.0001f) {
          on = !on;
          rem = on ? dash : gap;
        }
      }
    }
    prev = cur;
  }
}

static void draw_center_ring(ImDrawList* dl, game_data* gdata,
                             user_settings* usrs, tcontext* ctx, float mww2,
                             float mhh2) {
  float gsc = gdata->data.gsc;
  float cx = mww2 + (gdata->data.grd - gdata->data.view_xx) * gsc;
  float cy = mhh2 + (gdata->data.grd - gdata->data.view_yy) * gsc;
  float r = usrs->center_ring_radius * gsc;
  float th = fmaxf(1.5f, 16.0f * gsc); /* NTL: 16 game units wide */
  float reach = r + th;
  if (cx + reach < 0.0f || cx - reach > (float)ctx->size[0] ||
      cy + reach < 0.0f || cy - reach > (float)ctx->size[1])
    return;
  ImDrawList_AddCircle(
      dl, (ImVec2){cx, cy}, r,
      igColorConvertFloat4ToU32((ImVec4){usrs->center_ring_color[0],
                                         usrs->center_ring_color[1],
                                         usrs->center_ring_color[2], 0.35f}),
      64, th);
}

static void draw_turn_path(ImDrawList* dl, game_data* gdata,
                           user_settings* usrs, const snake* me, float alive,
                           float mww2, float mhh2) {
  static tp_point path_a[TP_MAX_POINTS];
  static tp_point path_b[TP_MAX_POINTS];

  float gsc = gdata->data.gsc;
  /* Same body width NTL uses: round(29.2 * scale); the hit test uses its
     half. */
  float hit_radius = 0.5f * roundf(29.2f * me->sc);
  float thickness = usrs->turn_path_width;
  float dash = fmaxf(thickness * 2.5f, 8.0f * gsc);
  float gap = fmaxf(thickness * 1.5f, 6.0f * gsc);

  tp_point* paths[2] = {path_a, path_b};
  for (int d = 0; d < 2; d++) {
    int n = tp_simulate(me, gdata, d == 0 ? -1 : 1, paths[d]);
    if (n < 4) continue;
    int from = (int)floorf(0.25f * n);
    int to = (int)floorf(0.75f * n);
    if (to - from < 2) {
      from = 0;
      to = n;
    }
    bool hit = tp_hits_enemy(me, gdata, paths[d], n, hit_radius);
    const float* c = hit ? usrs->turn_path_danger_color : usrs->turn_path_color;
    ImU32 col = igColorConvertFloat4ToU32(
        (ImVec4){c[0], c[1], c[2], alive});
    tp_draw_dashed(dl, paths[d], from, to, mww2, mhh2, gdata->data.view_xx,
                   gdata->data.view_yy, gsc, col, thickness, dash, gap);
  }
}

/* HUD theme tint: keeps the text's own alpha, takes the colour from the
 * theme colour chosen in Settings > HUD theme (see hud_theme_apply()). */
static inline ImVec4 hud_tint(const float* c, float a) {
  return (ImVec4){c[0], c[1], c[2], a * c[3]};
}

/* Per-row state of the leaderboard rank-change effects. Filled whenever a new
 * leaderboard list arrives (see game_data.h, lb_old_idx). */
typedef struct lb_row_anim {
  int dir;          /* +1 moved up, -1 moved down, 0 none */
  double arrow_t;   /* when the arrow started */
  float slide_from; /* start offset in rows (+ = drawn lower), 0 = no slide */
  double slide_t;   /* when the slide started */
} lb_row_anim;

/* Moves the vertices added since `v0` down by `dy` pixels and scales their
 * alpha by `a`. Used to slide / fade one leaderboard row without touching the
 * table layout (the vertex buffer is shared by all table columns). */
static void lb_shift_alpha(ImDrawList* dl, int v0, int v1, float dy, float a) {
  if (v1 > dl->VtxBuffer.Size) v1 = dl->VtxBuffer.Size;
  for (int i = v0; i < v1; ++i) {
    ImDrawVert* v = &dl->VtxBuffer.Data[i];
    v->pos.y += dy;
    if (a < 1.0f) {
      ImU32 al = (v->col >> 24) & 0xFFu;
      al = (ImU32)((float)al * a + 0.5f);
      v->col = (v->col & 0x00FFFFFFu) | (al << 24);
    }
  }
}

static ui_leaderboard_rect s_lb_rect;

void ui_overlay_get_leaderboard_rect(ui_leaderboard_rect* out) {
  if (out) *out = s_lb_rect;
}

void ui_overlay(tenv* env) {
  tuser_data* usr = env->usr;
  tcontext* ctx = env->ctx;
  game_data* gdata = &usr->gdata;
  user_settings* usrs = &usr->usrs;

  float mww2 = ctx->size[0] / 2.0f;
  float mhh2 = ctx->size[1] / 2.0f;

  int snakes_len = tdarray_length(gdata->data.snakes);
  if (snakes_len) {
    snake* me = gdata->data.snakes + (snakes_len - 1);

    if (gdata->data.snake_id == me->id) {
      float a = me->alive_amt * (1 - me->dead_amt);
      int sct = me->sct + me->rsc;
      float hx = me->xx + me->fx;
      float hy = me->yy + me->fy;
      gdata->data.score = (int)floorf((gdata->data.fpsls[sct] +
                                       me->fam / gdata->data.fmlts[sct] - 1) *
                                          15 -
                                      5) /
                          1;
      if (!gdata->preview_active)
        lifetime_stats_note_length(gdata->data.score);

      /* Current length, computed exactly like the number on other snakes'
         name labels (redraw.c): segment count only. `score` above also adds
         rsc (the extra count the server sends for your own snake), which
         makes it the larger "total" figure. */
      {
        int len_sct = me->sct;
        int max_sct = tdarray_length(gdata->data.fpsls) - 1;
        if (len_sct < 0) len_sct = 0;
        if (len_sct > max_sct) len_sct = max_sct;
        int cur = (int)floorf((gdata->data.fpsls[len_sct] +
                               me->fam / gdata->data.fmlts[len_sct] - 1) *
                                  15 -
                              5);
        gdata->data.cur_length = GLM_MIN(GLM_MAX(cur, 0), 999999);
      }

      if (!me->dead) {
        draw_center_ring(igGetWindowDrawList(), gdata, usrs, ctx, mww2, mhh2);
      }

      if (usrs->hotkeys[HOTKEY_ASSIST].active && usrs->turn_path_enabled &&
          !me->dead && a > 0.0f) {
        draw_turn_path(igGetWindowDrawList(), gdata, usrs, me, a, mww2, mhh2);
      }

      if (usrs->hotkeys[HOTKEY_ASSIST].active) {

#ifdef ANDROID
        float laser_tx = gdata->touch_ctrl.tp_cursor_x;
        float laser_ty = gdata->touch_ctrl.tp_cursor_y;

        if (laser_tx == 0.0f && laser_ty == 0.0f) {
          laser_tx = mww2;
          laser_ty = mhh2;
        }
        if (usrs->ctrl_mode_trackpad && !(laser_tx == mww2 && laser_ty == mhh2))
          arrow_start_point(user_settings_get_arrow_start(usrs),
                            (float)ctx->size[0], (float)ctx->size[1],
                            &laser_tx, &laser_ty);

        /* Joystick mode: there is no cursor, so fire the laser along the
           joystick direction from the head to the screen edge. */
        bool joystick_laser = !usrs->ctrl_mode_trackpad;
        if (joystick_laser) {
          float ang = gdata->touch_ctrl.joy_has_direction
                          ? gdata->touch_ctrl.joy_angle
                          : me->ehang;
          float sx = mww2 + (hx - gdata->data.view_xx) * gdata->data.gsc;
          float sy = mhh2 + (hy - gdata->data.view_yy) * gdata->data.gsc;
          float sw_ = (float)ctx->size[0], sh_ = (float)ctx->size[1];
          float ddx = cosf(ang), ddy = sinf(ang);
          /* Same length in every direction: 100% = half the screen width
             (head to the horizontal screen edge). Longer than the screen
             height just runs off-screen vertically. */
          float len = sw_ * 0.5f * (float)user_settings_joy_laser_pct(usrs) / 100.0f;
          laser_tx = sx + ddx * len;
          laser_ty = sy + ddy * len;
        }
#else
        float laser_tx = env->ms->pos[0];
        float laser_ty = env->ms->pos[1];
#endif
        ImDrawList_AddLine(
            igGetWindowDrawList(),
            (ImVec2){mww2 + (hx - gdata->data.view_xx) * gdata->data.gsc,
                     mhh2 + (hy - gdata->data.view_yy) * gdata->data.gsc},
            (ImVec2){laser_tx, laser_ty},
            igColorConvertFloat4ToU32(
                (ImVec4){usrs->laser_color[0], usrs->laser_color[1],
                         usrs->laser_color[2], usrs->laser_color[3] * a}),
            usrs->laser_thickness);
#ifdef ANDROID
        /* Dot at the laser tip when steering with the joystick. */
        if (!usrs->ctrl_mode_trackpad)
          ImDrawList_AddCircleFilled(
              igGetWindowDrawList(), (ImVec2){laser_tx, laser_ty},
              fmaxf(3.0f, usrs->laser_thickness * 1.6f),
              igColorConvertFloat4ToU32(
                  (ImVec4){usrs->laser_color[0], usrs->laser_color[1],
                           usrs->laser_color[2], usrs->laser_color[3] * a}),
              16);
#endif
      }
    }
  }

  usr->r->global.minimap_opacity = 0;
  if (usrs->hotkeys[HOTKEY_HUD].active) {
    ImGuiStyle* style = igGetStyle();
    float frame_height = igGetFrameHeight();

    /* Keep the minimap usable on every device resolution. The configured
       pixel size is treated as a preference and capped against the current
       shorter screen edge so it cannot cover most of a small display. */
    float mm_max = fminf((float)ctx->size[0], (float)ctx->size[1]) * 0.46f;
    float mm_min = fminf(72.0f, mm_max);
    float mm_size = fminf((float)usrs->minimap_size, mm_max);
    if (mm_size < mm_min) mm_size = mm_min;
    /* Dynamic minimap: shrink a little as the arena (flux_grd) shrinks. */
    if (user_settings_dynamic_minimap(usrs) && gdata->data.grd > 1.0f) {
      float arena_scale = gdata->data.flux_grd / gdata->data.grd;
      arena_scale = fmaxf(0.72f, fminf(arena_scale, 1.0f));
      mm_size = fmaxf(mm_min, mm_size * (0.78f + arena_scale * 0.22f));
    }

    /*
     * The player stats block (nickname/IP/ping/FPS/timer) and the
     * heading/zoom readout both now live below the minimap, so its
     * default position needs to reserve room for all of that, not
     * just one line.
     */
    float mm_bottom_reserve = frame_height * 7.0f;

    float mm_x;
    float mm_y;
    if (usrs->minimap_pos_custom) {
      mm_x = usrs->minimap_rel_x * ctx->size[0] - mm_size * 0.5f;
      mm_y = usrs->minimap_rel_y * ctx->size[1] - mm_size * 0.5f;
      float max_x = ctx->size[0] - mm_size - style->WindowPadding.x;
      float max_y = ctx->size[1] - mm_size - style->WindowPadding.y;
      mm_x = fmaxf(style->WindowPadding.x, fminf(mm_x, max_x));
      mm_y = fmaxf(style->WindowPadding.y, fminf(mm_y, max_y));
    } else {
      mm_x = ctx->size[0] - mm_size - style->WindowPadding.x;
      mm_y = ctx->size[1] - mm_size - style->WindowPadding.y -
             mm_bottom_reserve;
    }

    /*
     * Draw the player stats block (nickname/IP/ping/FPS/
     * timer) below the minimap instead of the top-left
     * corner.
     */
    igSetCursorPosX(mm_x);
    igSetCursorPosY(mm_y + mm_size + style->WindowPadding.y);

    igPushFont(usr->imgui_data.mono_font[usrs->stats_font_size],
               usr->imgui_data.mono_font[usrs->stats_font_size]->LegacySize);
    float line_height = igGetCursorPosY();
    igTextColored(hud_tint(usrs->hud_icon_color, 0.3f), "\ue971");
    igSameLine(0, -1);
    igTextColored(hud_tint(usrs->hud_value_color, 0.5f), usrs->nickname);
    line_height = igGetCursorPosY() - line_height;

    igSetCursorPosX(mm_x);
    igTextColored(hud_tint(usrs->hud_icon_color, 0.3f), "\ueaec");
    igSameLine(0, -1);
    igTextColored(hud_tint(usrs->hud_value_color, 0.5f), usrs->ipv4);

    float ping_norm =
        (gdata->data.ping_follow - GOOD_PING) / (BAD_PING - GOOD_PING);
    float lag_norm =
        (gdata->data.lag_mult - LAG_MULT_MIN) / (1 - LAG_MULT_MIN);
    vec3 ping_col;
    glm_vec3_lerp((vec3){0.5f, 1, 0.5f}, (vec3){1, 0.5f, 0.5f}, ping_norm,
                  ping_col);
    vec3 ic_col;
    glm_vec3_lerp((vec3){1, 0.5f, 0.5f}, (vec3){1, 1, 1}, lag_norm, ic_col);

    igSetCursorPosX(mm_x);
    igTextColored(
        (ImVec4){ic_col[0], ic_col[1], ic_col[2], glm_lerp(0.8, 0.3, lag_norm)},
        "\ue91b");
    igSameLine(0, -1);
    igTextColored(
        (ImVec4){ping_col[0], ping_col[1], ping_col[2], 0.6 * lag_norm},
        "%d ms", gdata->data.ping);

    igSetCursorPosX(mm_x);
    igTextColored(hud_tint(usrs->hud_icon_color, 0.3f), "\ue99c");
    igSameLine(0, -1);
    igTextColored(hud_tint(usrs->hud_value_color, 0.5f), "%d FPS", gdata->data.fps);

    igSetCursorPosX(mm_x);
    igTextColored(hud_tint(usrs->hud_icon_color, 0.3f), "\ue952");
    igSameLine(0, -1);

    int tot_sec = (int)gdata->data.play_etm;
    int hours = tot_sec / 3600;
    int minutes = (tot_sec % 3600) / 60;
    int seconds = tot_sec % 60;

    igTextColored(hud_tint(usrs->hud_value_color, 0.7f), "%02d:%02d:%02d", hours, minutes,
                  seconds);
    igText("");

    float px = (((gdata->data.view_xx - gdata->data.grd) * 2) /
                ((gdata->data.flux_grd) * 2));
    float py = (((gdata->data.view_yy - gdata->data.grd) * 2) /
                ((gdata->data.flux_grd) * 2));
    int pang = (int)roundf(glm_deg(atan2f(-py, px)));
    if (pang < 0) pang += 360;
    int dst = (int)roundf(sqrtf(px * px + py * py) * 100.0f);

    igSetCursorPosY(ctx->size[1] - (line_height * 3) - style->WindowPadding.y);

    igTextColored(hud_tint(usrs->hud_icon_color, 0.3f), "\ueaeb");
    igSameLine(0, -1);
    /* Battledome: the server resets kills on death and lowers them over
       time, so show its real-time number instead of our own tally -- our
       row on the leaderboard when we are on it, otherwise the counter the
       server sent with our last kill (what NTL shows). */
    int hud_kills = gdata->data.kills;
    if (server_is_battledome(usrs->ipv4)) {
      const int lp = gdata->data.lb_pos;
      if (gdata->data.gotlb && lp >= 1 && lp <= NUM_LEADERBOARD_ENTRIES)
        hud_kills = gdata->data.lb.entries[lp - 1].score;
      else if (gdata->data.bd_k_valid)
        hud_kills = gdata->data.bd_k_counter;
      else
        hud_kills = 0;
      if (hud_kills < 0) hud_kills = 0;
    }
    igTextColored(hud_tint(usrs->hud_value_color, 0.7f), "%d", hud_kills);

    igTextColored(hud_tint(usrs->hud_icon_color, 0.3f), "\ue9d9");
    igSameLine(0, -1);

    igTextColored(hud_tint(usrs->hud_value_color, 0.7f), "%d", gdata->data.rank);

    igSameLine(0, 0);
    igTextColored(hud_tint(usrs->hud_value_color, 0.5f), " / %d", gdata->data.slither_count);

    igTextColored(hud_tint(usrs->hud_icon_color, 0.3f), "\ue99e");
    igSameLine(0, -1);
    igPushFont(
        usr->imgui_data.mono_font_bold[usrs->stats_font_size],
        usr->imgui_data.mono_font_bold[usrs->stats_font_size]->LegacySize);
    igTextColored(hud_tint(usrs->hud_value_color, 0.7f), "%d", gdata->data.cur_length);
    igPopFont();

    igPopFont();

    /*
     * Ping/FPS history graph (see net_graph.c). Default spot is just above
     * the kills/rank/length block in the bottom-left corner -- where NTL puts
     * its own -- and it can be dragged anywhere from the HUD layout editor.
     * It is also drawn on that editor screen when switched off in Settings,
     * so it can still be positioned.
     */
    {
      bool ng_editing = gdata->curr_screen == HUD_LAYOUT_EDITOR;
      if (usrs->show_net_graph || ng_editing) {
        float ng_base =
            usr->imgui_data.mono_font[usrs->stats_font_size]->LegacySize;
        float ng_w, ng_h;
        net_graph_default_size(ng_base, &ng_w, &ng_h);

        float ng_x, ng_y;
        if (usrs->net_graph_pos_custom) {
          ng_x = usrs->net_graph_rel_x * ctx->size[0];
          ng_y = usrs->net_graph_rel_y * ctx->size[1];
        } else {
          ng_x = style->WindowPadding.x;
          ng_y = ctx->size[1] - line_height * 3 - style->WindowPadding.y -
                 ng_h - style->ItemSpacing.y * 2;
        }
        ng_x = fmaxf(style->WindowPadding.x,
                     fminf(ng_x, ctx->size[0] - ng_w - style->WindowPadding.x));
        ng_y = fmaxf(style->WindowPadding.y,
                     fminf(ng_y, ctx->size[1] - ng_h - style->WindowPadding.y));

        net_graph_draw(igGetWindowDrawList(),
                       usr->imgui_data.mono_font_bold[usrs->stats_font_size],
                       ng_base * 0.68f, ng_x, ng_y, ng_w, ng_h);

#ifdef ANDROID
        static int s_ng_edit_action = 0;
        static float s_ng_drag_dx = 0.0f, s_ng_drag_dy = 0.0f;
        static bool s_ng_was_editing = false;
        hud_layout_drag_rect(env, usrs, ctx, style, ng_x, ng_y, ng_w, ng_h,
                             &usrs->net_graph_pos_custom,
                             &usrs->net_graph_rel_x, &usrs->net_graph_rel_y,
                             &s_ng_edit_action, &s_ng_drag_dx, &s_ng_drag_dy,
                             &s_ng_was_editing);
#endif
      }
    }

    /* Scale applied to the leaderboard (and the teammates list
     * below it) only -- shrinks their on-screen footprint without
     * touching the lb_font_size setting or anything else in the
     * HUD. This build's ImGui sizes fonts per-push (no separate
     * window-scale call), so the shrink is baked into the explicit
     * size passed to every igPushFont() in this block instead.
     * Player-adjustable (default 0.72) via the corner-drag resize
     * handle in the HUD layout editor -- see hud_layout_resize_handle. */
    float lb_scale = usrs->leaderboard_scale;
    if (lb_scale < 0.40f) lb_scale = 0.40f;
    if (lb_scale > 1.50f) lb_scale = 1.50f;
    float lb_size =
        usr->imgui_data.mono_font[usrs->lb_font_size]->LegacySize * lb_scale;
    float lb_size_bold =
        usr->imgui_data.mono_font_bold[usrs->lb_font_size]->LegacySize *
        lb_scale;
    float lb_bottom_y = style->WindowPadding.y;
    s_lb_rect.valid = false;

    if (gdata->data.gotlb) {
      igPushFont(usr->imgui_data.mono_font[usrs->lb_font_size], lb_size);
      ImVec2 psize;
      igCalcTextSize(&psize, "10.", NULL, false, -1);

      ImVec2 nksize;
      char tmp[MAX_NICKNAME_LEN + 1] = {0};
      memset(tmp, (int)'a', MAX_NICKNAME_LEN);
      igCalcTextSize(&nksize, tmp, NULL, false, -1);
      nksize.x *= 1.25f;

      ImVec2 scsize;
      igCalcTextSize(&scsize, "999999", NULL, false, -1);
      igPopFont();

      float tb_width =
          psize.x + nksize.x + scsize.x + (style->CellPadding.x * 2 * 3);

      /* NTL-style title above the table (Settings > Leaderboard title). */
      const char* lb_title_txt =
          usrs->lb_title[0] ? usrs->lb_title : LB_TITLE_DEFAULT;
      /* Title is drawn a little larger than the rows so it stands out. */
      const float lb_title_font_size = lb_size_bold * 1.3f;
      igPushFont(usr->imgui_data.mono_font_bold[usrs->lb_font_size],
                 lb_title_font_size);
      ImVec2 lb_title_size;
      igCalcTextSize(&lb_title_size, lb_title_txt, NULL, false, -1);
      igPopFont();
      /* Box that holds the title and the table; the table is centred in it
       * when a long title makes it wider than the table. */
      const float lb_box_w = fmaxf(tb_width, lb_title_size.x);
      const float lb_table_dx = (lb_box_w - tb_width) * 0.5f;

      float lb_x, lb_y;
      if (usrs->leaderboard_pos_custom) {
        lb_x = usrs->leaderboard_rel_x * ctx->size[0];
        lb_y = usrs->leaderboard_rel_y * ctx->size[1];
      } else {
        lb_x = ctx->size[0] - lb_box_w - style->WindowPadding.x;
        lb_y = style->WindowPadding.y;
      }
      lb_x = fmaxf(style->WindowPadding.x,
                   fminf(lb_x, ctx->size[0] - lb_box_w - style->WindowPadding.x));
      lb_y = fmaxf(style->WindowPadding.y, lb_y);

      igSetCursorPosX(lb_x);
      igSetCursorPosY(lb_y);

      igPushFont(usr->imgui_data.mono_font_bold[usrs->lb_font_size],
                 lb_title_font_size);
      igSetCursorPosX(lb_x + (lb_box_w - lb_title_size.x) * 0.5f);
      {
        const ImVec4 lb_title_col = {usrs->lb_title_color[0],
                                     usrs->lb_title_color[1],
                                     usrs->lb_title_color[2],
                                     usrs->lb_title_color[3]};
        if (lb_fx_active(&usrs->lb_title_fx))
          lb_fx_text(&usrs->lb_title_fx, lb_title_col,
                     lb_fx_color2(&usrs->lb_title_fx, 1.0f), 0.0f, 1.0f,
                     lb_title_txt);
        else
          igTextColored(lb_title_col, "%s", lb_title_txt);
      }
      igPopFont();
      igSetCursorPosX(lb_x + lb_table_dx);

      /* Rank-change arrows + slide/fade: work out which rows just moved. */
      static lb_row_anim s_lb_rows[NUM_LEADERBOARD_ENTRIES];
      static unsigned s_lb_serial_seen = 0;
      static bool s_lb_seen = false;
      const double lb_now = igGetTime();
      if (!s_lb_seen || s_lb_serial_seen != gdata->data.lb_serial) {
        lb_row_anim prev[NUM_LEADERBOARD_ENTRIES];
        memcpy(prev, s_lb_rows, sizeof prev);
        for (int i = 0; i < NUM_LEADERBOARD_ENTRIES; ++i) {
          const int j = gdata->data.lb_old_idx[i];
          lb_row_anim n;
          memset(&n, 0, sizeof n);
          if (s_lb_seen && j >= 0 && j < NUM_LEADERBOARD_ENTRIES) {
            if (j == i) {
              n = prev[i]; /* same snake, same place: keep its arrow */
            } else {
              n.dir = j > i ? 1 : -1;
              n.arrow_t = lb_now;
              n.slide_from = (float)(j - i);
              n.slide_t = lb_now;
            }
          }
          s_lb_rows[i] = n;
        }
        s_lb_serial_seen = gdata->data.lb_serial;
        s_lb_seen = true;
      }

      if (igBeginTable("leaderboard_table", 3, ImGuiTableFlags_NoHostExtendX,
                       (ImVec2){}, 0)) {
        igTableSetupColumn("##position", ImGuiTableColumnFlags_WidthFixed,
                           psize.x, 0);
        igTableSetupColumn("##nickname", ImGuiTableColumnFlags_WidthFixed,
                           nksize.x, 0);
        igTableSetupColumn("##score", ImGuiTableColumnFlags_WidthFixed,
                           scsize.x, 0);

        for (int row = 0; row < NUM_LEADERBOARD_ENTRIES; row++) {
          bool is_my_snake = gdata->data.lb_pos == (row + 1);
          vec3s* scolor = gdata->cg_colors + gdata->data.lb.entries[row].cv;
          vec3 tcolor;
          glm_vec3_lerp((float*)scolor, (vec3){1, 1, 1}, 0.4f, tcolor);
          ImVec4 itcolor = {tcolor[0], tcolor[1], tcolor[2], 1};
          /* Optional NTL-style colour overrides (Settings > Leaderboard). */
          const bool lb_custom_col =
              is_my_snake ? usrs->lb_own_color_enabled
                          : usrs->lb_names_color_enabled;
          if (lb_custom_col) {
            const float* oc =
                is_my_snake ? usrs->lb_own_color : usrs->lb_names_color;
            itcolor = (ImVec4){oc[0], oc[1], oc[2], oc[3]};
          }
          if (is_my_snake) {
            igPushFont(
                usr->imgui_data.mono_font_bold[usrs->lb_font_size],
                lb_size_bold);
          } else {
            igPushFont(
                usr->imgui_data.mono_font[usrs->lb_font_size],
                lb_size);
            if (!lb_custom_col) itcolor.w = 0.6f;
          }

          igTableNextRow(ImGuiTableRowFlags_None, 0);

          /* Slide + fade for a row that just changed rank. */
          float lb_dy = 0.0f, lb_fade = 1.0f;
          if (usrs->lb_anim_enabled && s_lb_rows[row].slide_from != 0.0f) {
            const float dur = 0.30f / usrs->lb_anim_speed;
            float p = (float)((lb_now - s_lb_rows[row].slide_t) / dur);
            if (p < 0.0f) p = 0.0f;
            if (p < 1.0f) {
              const float e = 1.0f - (1.0f - p) * (1.0f - p) * (1.0f - p);
              lb_dy = s_lb_rows[row].slide_from * (1.0f - e) *
                      (igGetTextLineHeight() + style->CellPadding.y * 2.0f);
              lb_fade = 0.35f + 0.65f * e;
            }
          }
          const bool lb_moving = lb_dy != 0.0f || lb_fade < 1.0f;
          const ImU32 lb_own_bg_u32 =
              igColorConvertFloat4ToU32((ImVec4){usrs->lb_own_bg_color[0],
                                                 usrs->lb_own_bg_color[1],
                                                 usrs->lb_own_bg_color[2],
                                                 usrs->lb_own_bg_color[3]});

          if (is_my_snake && usrs->lb_own_bg_enabled && !lb_moving)
            igTableSetBgColor(ImGuiTableBgTarget_RowBg0, lb_own_bg_u32, -1);
          igTableSetColumnIndex(0);
          ImVec2 lb_row_pos;
          igGetCursorScreenPos(&lb_row_pos);
          ImDrawList* lb_dl = igGetWindowDrawList();
          const int lb_vtx0 = lb_dl->VtxBuffer.Size;
          if (is_my_snake && usrs->lb_own_bg_enabled && lb_moving) {
            /* The table's own row background can't slide, so while this row
               is moving the highlight is drawn by hand (and slides with it). */
            const float bx = lb_row_pos.x - style->CellPadding.x;
            ImDrawList_PushClipRectFullScreen(lb_dl);
            ImDrawList_AddRectFilled(
                lb_dl, (ImVec2){bx, lb_row_pos.y - style->CellPadding.y},
                (ImVec2){bx + tb_width, lb_row_pos.y + igGetTextLineHeight() +
                                            style->CellPadding.y},
                lb_own_bg_u32, 0.0f, 0);
            ImDrawList_PopClipRect(lb_dl);
          }
          igTextColored((ImVec4){1, 1, 1, itcolor.w}, "%2d.", row + 1);

          /* Names + scores: optional gradient / rainbow / wave / pulse /
             outline / shadow (Settings > Leaderboard ...). Plain colour keeps
             the original igTextColored path. */
          const lb_text_fx* rfx =
              is_my_snake ? &usrs->lb_own_fx : &usrs->lb_names_fx;
          char score_txt[16];
          snprintf(score_txt, sizeof score_txt, "%d",
                   gdata->data.lb.entries[row].score);
          igTableSetColumnIndex(1);
          if (lb_fx_active(rfx)) {
            /* "Down the list" gives each row one colour of the effect, so it
               runs from rank 1 to rank 10; otherwise it runs along the text. */
            float fx_t0 = 0.0f, fx_t1 = 1.0f;
            if (!is_my_snake && usrs->lb_names_fx_down) {
              fx_t0 = fx_t1 =
                  (float)row / (float)(NUM_LEADERBOARD_ENTRIES - 1);
            }
            /* Skin-coloured rows are drawn dimmer; keep colour 2 in step. */
            ImVec4 fx_c2 = lb_fx_color2(
                rfx, (!is_my_snake && !lb_custom_col) ? 0.6f : 1.0f);
            lb_fx_text(rfx, itcolor, fx_c2, fx_t0, fx_t1,
                       gdata->data.lb.entries[row].nickname);
            igTableSetColumnIndex(2);
            lb_fx_text(rfx, itcolor, fx_c2, fx_t0, fx_t1, score_txt);
          } else {
            igTextColored(itcolor, "%s", gdata->data.lb.entries[row].nickname);
            igTableSetColumnIndex(2);
            igTextColored(itcolor, "%s", score_txt);
          }

          if (lb_moving)
            lb_shift_alpha(lb_dl, lb_vtx0, lb_dl->VtxBuffer.Size, lb_dy,
                           lb_fade);

          /* Rank-change arrow: a small triangle in the gutter beside the row
             (or on the right when there is no room on the left). */
          if (usrs->lb_arrows_enabled && s_lb_rows[row].dir != 0) {
            const float age = (float)(lb_now - s_lb_rows[row].arrow_t);
            const float hold = usrs->lb_arrow_hold;
            if (age >= 0.0f && age < hold) {
              const float aa = fminf(1.0f, age / 0.12f) *
                               fminf(1.0f, (hold - age) / 0.6f) * lb_fade;
              const float aw = lb_size * 0.55f, ah = lb_size * 0.50f;
              const float gap = lb_size * 0.25f;
              const float tl = lb_row_pos.x - style->CellPadding.x;
              float cx = tl - gap - aw * 0.5f;
              if (cx - aw * 0.5f < 2.0f) cx = tl + tb_width + gap + aw * 0.5f;
              const float cy =
                  lb_row_pos.y + igGetTextLineHeight() * 0.5f + lb_dy;
              const bool up = s_lb_rows[row].dir > 0;
              ImVec2 q1, q2, q3;
              if (up) {
                q1 = (ImVec2){cx, cy - ah * 0.5f};
                q2 = (ImVec2){cx - aw * 0.5f, cy + ah * 0.5f};
                q3 = (ImVec2){cx + aw * 0.5f, cy + ah * 0.5f};
              } else {
                q1 = (ImVec2){cx, cy + ah * 0.5f};
                q2 = (ImVec2){cx + aw * 0.5f, cy - ah * 0.5f};
                q3 = (ImVec2){cx - aw * 0.5f, cy - ah * 0.5f};
              }
              const ImU32 fill = igColorConvertFloat4ToU32(
                  up ? (ImVec4){0.30f, 1.00f, 0.40f, aa}
                     : (ImVec4){1.00f, 0.35f, 0.35f, aa});
              const ImU32 edge =
                  igColorConvertFloat4ToU32((ImVec4){0.0f, 0.0f, 0.0f, 0.55f * aa});
              ImDrawList_PushClipRectFullScreen(lb_dl);
              ImDrawList_AddTriangleFilled(lb_dl, q1, q2, q3, fill);
              ImDrawList_AddTriangle(lb_dl, q1, q2, q3, edge, 1.0f);
              ImDrawList_PopClipRect(lb_dl);
            }
          }

          igPopFont();
        }
        igEndTable();
      }

      lb_bottom_y = igGetCursorPosY();
      s_lb_rect = (ui_leaderboard_rect){true, lb_x, lb_y, lb_box_w, lb_bottom_y,
                                        lb_size};

#ifdef ANDROID
      static int s_lb_edit_action = 0;
      static float s_lb_drag_dx = 0.0f, s_lb_drag_dy = 0.0f;
      static bool s_lb_was_editing = false;
      static float s_lb_resize_base_x = 0.0f, s_lb_resize_base_y = 0.0f;
      static float s_lb_resize_base_w = 0.0f, s_lb_resize_base_scale = 0.72f;
      /* Resize handle checked first so a touch right on the corner
       * (where its hit-region overlaps the move rect below) claims
       * the drag as a resize, not a move. */
      hud_layout_resize_handle(env, usrs, lb_x, lb_y, lb_box_w,
                               lb_bottom_y - lb_y, &usrs->leaderboard_scale,
                               0.40f, 1.50f, &s_lb_edit_action,
                               &s_lb_resize_base_x, &s_lb_resize_base_y,
                               &s_lb_resize_base_w, &s_lb_resize_base_scale,
                               &s_lb_was_editing);
      hud_layout_drag_rect(env, usrs, ctx, style, lb_x, lb_y, lb_box_w,
                           lb_bottom_y - lb_y, &usrs->leaderboard_pos_custom,
                           &usrs->leaderboard_rel_x, &usrs->leaderboard_rel_y,
                           &s_lb_edit_action, &s_lb_drag_dx, &s_lb_drag_dy,
                           &s_lb_was_editing);
#endif
    }

    /*
     * Teammates list: every JSR-authenticated teammate on our own
     * game server (see the green name-label highlight elsewhere in
     * this file), with their own chosen dot and live score --
     * sourced from the same location broadcast that already powers
     * the minimap markers, so a teammate shows up here no matter
     * where they are on the map, not only while they're close
     * enough for the game server to include them in our local
     * snake list. Drawn just below the leaderboard, at the same
     * reduced scale. Skipped entirely if no teammate is currently
     * detected, so it never takes up space for nothing.
     */
    {
      global_chat_teammate teammates[16];
      int teammate_count =
          global_chat_get_teammates(env, teammates, 16);

      /* Highest score first, like the leaderboard above it. */
      for (int a = 0; a < teammate_count - 1; a++) {
        for (int b = 0; b < teammate_count - 1 - a; b++) {
          if (teammates[b].score < teammates[b + 1].score) {
            global_chat_teammate tmp = teammates[b];
            teammates[b] = teammates[b + 1];
            teammates[b + 1] = tmp;
          }
        }
      }

      /* The NTL players box takes this spot when it is showing. */
      if (teammate_count > 0 && !ntl_team_players_box_active(env)) {
        igPushFont(usr->imgui_data.mono_font[usrs->lb_font_size], lb_size);

        ImVec2 tm_nksize;
        char tmp2[MAX_NICKNAME_LEN + 1] = {0};
        memset(tmp2, (int)'a', MAX_NICKNAME_LEN);
        igCalcTextSize(&tm_nksize, tmp2, NULL, false, -1);
        tm_nksize.x *= 1.25f;

        ImVec2 tm_scsize;
        igCalcTextSize(&tm_scsize, "999999", NULL, false, -1);

        ImVec2 tm_pingsize;
        igCalcTextSize(&tm_pingsize, "999ms", NULL, false, -1);

        float tm_dot_w = igGetFrameHeight() * 0.9f;

        float tm_width = tm_dot_w + tm_nksize.x + tm_scsize.x +
                         tm_pingsize.x + (style->CellPadding.x * 2 * 4);

        float tm_x, tm_y;
        if (usrs->teammates_pos_custom) {
          tm_x = usrs->teammates_rel_x * ctx->size[0];
          tm_y = usrs->teammates_rel_y * ctx->size[1];
        } else {
          tm_x = ctx->size[0] - tm_width - style->WindowPadding.x;
          tm_y = lb_bottom_y + style->ItemSpacing.y * 2.0f;
        }
        tm_x = fmaxf(style->WindowPadding.x,
                     fminf(tm_x, ctx->size[0] - tm_width - style->WindowPadding.x));
        tm_y = fmaxf(style->WindowPadding.y, tm_y);

        igSetCursorPosX(tm_x);
        igSetCursorPosY(tm_y);
        igTextColored(hud_tint(usrs->hud_team_color, 0.85f), "Teammates");

        igSetCursorPosX(tm_x);

        if (igBeginTable("teammates_table", 4, ImGuiTableFlags_NoHostExtendX,
                         (ImVec2){}, 0)) {
          igTableSetupColumn("##tm_dot", ImGuiTableColumnFlags_WidthFixed,
                             tm_dot_w, 0);
          igTableSetupColumn("##tm_nickname", ImGuiTableColumnFlags_WidthFixed,
                             tm_nksize.x, 0);
          igTableSetupColumn("##tm_score", ImGuiTableColumnFlags_WidthFixed,
                             tm_scsize.x, 0);
          igTableSetupColumn("##tm_ping", ImGuiTableColumnFlags_WidthFixed,
                             tm_pingsize.x, 0);

          for (int row = 0; row < teammate_count; row++) {
            igTableNextRow(ImGuiTableRowFlags_None, 0);

            igTableSetColumnIndex(0);
            ImVec2 dot_cursor;
            igGetCursorScreenPos(&dot_cursor);
            float dot_r = tm_dot_w * 0.32f;
            ImVec2 dot_center = {dot_cursor.x + tm_dot_w * 0.5f,
                                 dot_cursor.y + igGetTextLineHeight() * 0.5f};
            ImU32 dot_col = igColorConvertFloat4ToU32((ImVec4){
                teammates[row].color[0], teammates[row].color[1],
                teammates[row].color[2], 1.0f});
            ntl_draw_marker(igGetWindowDrawList(), dot_center, dot_r,
                            teammates[row].shape, dot_col);

            igTableSetColumnIndex(1);
            igTextColored(hud_tint(usrs->hud_team_color, 1.0f), "%s",
                          teammates[row].nickname);
            igTableSetColumnIndex(2);
            /* score is -1 when this teammate's broadcast didn't
             * carry a score at all (older client build, or a
             * relay hop that dropped the trailing bytes) --
             * show "--" instead of a misleading "0". */
            if (teammates[row].score < 0) {
              igTextColored(hud_tint(usrs->hud_team_color, 0.6f), "--");
            } else {
              igTextColored(hud_tint(usrs->hud_team_color, 1.0f), "%d",
                            teammates[row].score);
            }

            igTableSetColumnIndex(3);
            /* Same "unknown" treatment as score above, and the same
             * green/yellow/orange/red latency bands used in the server
             * list popup (title_screen.c), so a teammate's connection
             * quality reads the same way everywhere in the app. */
            if (teammates[row].ping < 0) {
              igTextColored(hud_tint(usrs->hud_team_color, 0.6f), "--");
            } else {
              ImVec4 ping_col;
              int ping = teammates[row].ping;
              if (ping < 80)        ping_col = (ImVec4){0.3f, 1.0f, 0.4f, 1.0f};
              else if (ping < 150)  ping_col = (ImVec4){1.0f, 1.0f, 0.3f, 1.0f};
              else if (ping < 300)  ping_col = (ImVec4){1.0f, 0.65f, 0.2f, 1.0f};
              else                  ping_col = (ImVec4){1.0f, 0.4f, 0.4f, 1.0f};
              igTextColored(ping_col, "%dms", ping);
            }
          }
          igEndTable();
        }

        float tm_bottom_y = igGetCursorPosY();

        igPopFont();

#ifdef ANDROID
        static int s_tm_edit_action = 0;
        static float s_tm_drag_dx = 0.0f, s_tm_drag_dy = 0.0f;
        static bool s_tm_was_editing = false;
        hud_layout_drag_rect(env, usrs, ctx, style, tm_x, tm_y, tm_width,
                             tm_bottom_y - tm_y, &usrs->teammates_pos_custom,
                             &usrs->teammates_rel_x, &usrs->teammates_rel_y,
                             &s_tm_edit_action, &s_tm_drag_dx, &s_tm_drag_dy,
                             &s_tm_was_editing);
#endif
      }
    }


#ifdef ANDROID
    /* Direct minimap editing. The hit rectangle is registered for the next
       input poll, so the touch never starts the trackpad/boost path. */
    static int s_minimap_edit_action = 0; /* 1=move, 2=resize */
    static float s_minimap_drag_dx = 0.0f, s_minimap_drag_dy = 0.0f;
    static float s_minimap_fixed_x = 0.0f, s_minimap_fixed_y = 0.0f;
    static bool s_minimap_was_editing = false;

    if (usrs->minimap_drag_enabled || gdata->curr_screen == HUD_LAYOUT_EDITOR) {
      float hit_pad = fmaxf(10.0f, mm_size * 0.05f);
      android_ui_capture_rect(mm_x - hit_pad, mm_y - hit_pad,
                              mm_x + mm_size + hit_pad,
                              mm_y + mm_size + hit_pad);

      touch_state* ui = &env->wnd->ui_touch;
      float handle = fmaxf(22.0f, mm_size * 0.12f);
      if (ui->just_down && ui->x >= mm_x - hit_pad &&
          ui->x <= mm_x + mm_size + hit_pad &&
          ui->y >= mm_y - hit_pad && ui->y <= mm_y + mm_size + hit_pad) {
        bool resize_hit = ui->x >= mm_x + mm_size - handle &&
                          ui->y >= mm_y + mm_size - handle;
        s_minimap_edit_action = resize_hit ? 2 : 1;
        s_minimap_was_editing = true;
        s_minimap_drag_dx = ui->x - mm_x;
        s_minimap_drag_dy = ui->y - mm_y;
        s_minimap_fixed_x = mm_x;
        s_minimap_fixed_y = mm_y;

        /* The minimap pointer is UI-owned. Keep any different gameplay
           pointer active so trackpad movement can continue while editing. */
      }

      if (s_minimap_edit_action != 0 && ui->down) {
        if (s_minimap_edit_action == 1) {
          float nx = ui->x - s_minimap_drag_dx;
          float ny = ui->y - s_minimap_drag_dy;
          nx = fmaxf(style->WindowPadding.x,
                     fminf(nx, ctx->size[0] - mm_size - style->WindowPadding.x));
          ny = fmaxf(style->WindowPadding.y,
                     fminf(ny, ctx->size[1] - mm_size - style->WindowPadding.y));
          usrs->minimap_pos_custom = true;
          usrs->minimap_rel_x = (nx + mm_size * 0.5f) / ctx->size[0];
          usrs->minimap_rel_y = (ny + mm_size * 0.5f) / ctx->size[1];
          mm_x = nx; mm_y = ny;
        } else {
          float desired = fmaxf(ui->x - s_minimap_fixed_x,
                                ui->y - s_minimap_fixed_y);
          float cap_x = ctx->size[0] - s_minimap_fixed_x - style->WindowPadding.x;
          float cap_y = ctx->size[1] - s_minimap_fixed_y - style->WindowPadding.y;
          float cap = fminf(cap_x, cap_y);
          cap = fminf(cap,
                      fminf((float)ctx->size[0], (float)ctx->size[1]) * 0.46f);
          desired = fmaxf(72.0f, fminf(desired, cap));
          usrs->minimap_size = (int)roundf(desired);
          mm_size = desired;
          usrs->minimap_pos_custom = true;
          usrs->minimap_rel_x = (s_minimap_fixed_x + mm_size * 0.5f) / ctx->size[0];
          usrs->minimap_rel_y = (s_minimap_fixed_y + mm_size * 0.5f) / ctx->size[1];
          mm_x = s_minimap_fixed_x; mm_y = s_minimap_fixed_y;
        }
      } else if (s_minimap_edit_action != 0 && !ui->down) {
        s_minimap_edit_action = 0;
        if (s_minimap_was_editing) save_user_settings(usrs);
        s_minimap_was_editing = false;
      }

      ImDrawList* edit_dl = igGetForegroundDrawList_ViewportPtr(igGetMainViewport());
      ImU32 edit_col = IM_COL32(255, 255, 255, 130);
      ImDrawList_AddRect(edit_dl, (ImVec2){mm_x, mm_y},
                         (ImVec2){mm_x + mm_size, mm_y + mm_size},
                         edit_col, 4.0f, 0, 1.5f);
      ImDrawList_AddRectFilled(edit_dl,
          (ImVec2){mm_x + mm_size - handle * 0.65f,
                   mm_y + mm_size - handle * 0.65f},
          (ImVec2){mm_x + mm_size, mm_y + mm_size},
          IM_COL32(255,255,255,70), 3.0f, 0);
    } else if (s_minimap_edit_action != 0) {
      s_minimap_edit_action = 0;
      s_minimap_was_editing = false;
    }
#endif

    usr->r->global.minimap_circ[0] = mm_x;
    usr->r->global.minimap_circ[1] = mm_y;
    usr->r->global.minimap_circ[2] = mm_size;
    usr->r->global.minimap_opacity = 1;

    ntl_team_draw_minimap(env, mm_x, mm_y, mm_size);
    global_chat_draw_minimap_markers(env, mm_x, mm_y, mm_size);

    igPushFont(usr->imgui_data.mono_font[usrs->stats_font_size],
               usr->imgui_data.mono_font[usrs->stats_font_size]->LegacySize);
    ImVec2 lctxtsz;
    igCalcTextSize(&lctxtsz, "--360° 100%", NULL, false, -1);

    float label_x = mm_x + mm_size * 0.5f - lctxtsz.x * 0.5f;
    float stats_block_height = line_height * 6.0f;
    float label_y =
        mm_y + mm_size + style->WindowPadding.y +
        stats_block_height + 2.0f;
    if (label_y + line_height > ctx->size[1] - style->WindowPadding.y)
      label_y = mm_y - line_height;
    label_x = fmaxf(style->WindowPadding.x,
                    fminf(label_x, ctx->size[0] - lctxtsz.x - style->WindowPadding.x));
    label_y = fmaxf(style->WindowPadding.y, label_y);
    igSetCursorPosX(label_x);
    igSetCursorPosY(label_y);

    igTextColored(hud_tint(usrs->hud_icon_color, 0.3f), "\ue947");
    igSameLine(0, -1);
    igTextColored(hud_tint(usrs->hud_value_color, 0.7f), "%d° %d%%", pang, dst);
    igPopFont();
  }

#ifdef ANDROID

  { extern bool g_overlay_drawn_this_frame; g_overlay_drawn_this_frame = true; }

  extern bool g_ctrl_swap_sides;
  g_ctrl_swap_sides = usrs->ctrl_swap_sides;

  if (gdata->data.follow_view || gdata->curr_screen == CONTROLS ||
      gdata->curr_screen == KEYBOARD_EDITOR) {
    /* Normally these draw on the foreground layer (always on top, as
       real gameplay controls should be). While a hidden background
       preview snake is running behind the Settings/Controls screen,
       that would paint over the actual adjustment sliders — so draw
       to the background layer instead, underneath the real UI, purely
       as an ambient look-behind preview. */
    bool panel_preview = (gdata->curr_screen == CONTROLS ||
                          gdata->curr_screen == KEYBOARD_EDITOR);
    ImDrawList* dl  = (gdata->preview_active || panel_preview)
                          ? igGetBackgroundDrawList(igGetMainViewport())
                          : igGetForegroundDrawList_ViewportPtr(igGetMainViewport());
    float sw        = (float)ctx->size[0];
    float sh        = (float)ctx->size[1];
    float margin    = sw * 0.025f;

    bool  boost_on  = env->wnd->touch.boost_down;
    bool  swapped   = usrs->ctrl_swap_sides;

    extern float g_zslider_left, g_zslider_top, g_zslider_right, g_zslider_bottom;
    extern float g_zslider_half_h;
    extern float g_zoom_sensitivity;
    g_zoom_sensitivity = usrs->zoom_sensitivity;

    float br, bcx, bcy;
    if (usrs->boost_pos_custom) {
        br  = sh * usrs->boost_rel_size;
        bcx = sw * usrs->boost_rel_x;
        bcy = sh * usrs->boost_rel_y;
    } else {
        br  = sh * 0.125f;
        bcx = swapped ? (br + margin) : (sw - br - margin);
        bcy = sh - br - margin;
    }

    float jr, jcx, jcy;
    if (usrs->joy_pos_custom) {
        jr  = sh * usrs->joy_rel_size;
        jcx = sw * usrs->joy_rel_x;
        jcy = sh * usrs->joy_rel_y;
    } else {
        jr  = sh * 0.175f;
        jcx = swapped ? (sw - jr - margin) : (jr + margin);
        jcy = sh - jr - margin;
    }

    { extern float g_boost_cx,g_boost_cy,g_boost_r,g_joy_cx,g_joy_cy,g_joy_r;
      extern bool  g_is_trackpad_mode, g_panel_open;
      g_boost_cx = bcx; g_boost_cy = bcy; g_boost_r = br;
      g_joy_cx   = jcx; g_joy_cy   = jcy; g_joy_r   = jr;
      g_is_trackpad_mode = usrs->ctrl_mode_trackpad;
      (void)g_panel_open;  }

    if (!usrs->ctrl_mode_trackpad) {
      bool  joy_on = gdata->touch_ctrl.joy_tracking;

      float jo = usrs->joy_opacity;
      ImDrawList_AddCircle(dl,
        (ImVec2){jcx, jcy}, jr,
        IM_COL32(255,255,255,(int)((joy_on?70:38)*jo)), 64, 3.0f);
      ImDrawList_AddCircle(dl,
        (ImVec2){jcx, jcy}, jr * 0.32f,
        IM_COL32(255,255,255,(int)(18*jo)), 32, 1.5f);

      ImU32 cross = IM_COL32(255,255,255,(int)(18*jo));
      ImDrawList_AddLine(dl,
        (ImVec2){jcx - jr * 0.78f, jcy}, (ImVec2){jcx + jr * 0.78f, jcy}, cross, 1.5f);
      ImDrawList_AddLine(dl,
        (ImVec2){jcx, jcy - jr * 0.78f}, (ImVec2){jcx, jcy + jr * 0.78f}, cross, 1.5f);

      /* Thumb position now comes straight from joy_angle -- the same value
         that drives steering in input.c -- so the visible thumb always
         matches what the game is actually reading as your input. */
      float jtx = jcx, jty = jcy;
      float cap = jr * 0.68f;
      if (gdata->touch_ctrl.joy_has_direction) {
        jtx = jcx + cosf(gdata->touch_ctrl.joy_angle) * cap;
        jty = jcy + sinf(gdata->touch_ctrl.joy_angle) * cap;
      }
      ImDrawList_AddCircleFilled(dl,
        (ImVec2){jtx, jty}, jr * 0.29f,
        joy_on ? IM_COL32(255, 255, 255, 210) : IM_COL32(255, 255, 255, 60), 32);

      float hint_sz = jr * 0.22f;
      ImVec2 mv_sz; igCalcTextSize(&mv_sz, "MOVE", NULL, false, -1.0f);
      float mv_scale = hint_sz / igGetFontSize();
      ImDrawList_AddText_FontPtr(dl, igGetFont(), hint_sz,
        (ImVec2){jcx - mv_sz.x * mv_scale * 0.5f, jcy + jr + 4},
        IM_COL32(255, 255, 255, 65), "MOVE", NULL, 0.0f, NULL);

    } else {

      float ar = 0.776f, ag = 0.263f, ab = 0.310f;
      {
        int sl2 = tdarray_length(gdata->data.snakes);
        if (sl2 > 0) {
          snake* mptr = gdata->data.snakes + (sl2 - 1);
          if (gdata->data.snake_id == mptr->id) {
            int cv = mptr->cv;
            if (cv < 0) cv = 0;
            if (cv >= NUM_COLOR_GROUPS) cv = NUM_COLOR_GROUPS - 1;
            vec3s* sc = gdata->cg_colors + cv;
            ar = 0.25f + 0.75f * sc->r;
            ag = 0.25f + 0.75f * sc->g;
            ab = 0.25f + 0.75f * sc->b;
            if (ar > 1.0f) ar = 1.0f;
            if (ag > 1.0f) ag = 1.0f;
            if (ab > 1.0f) ab = 1.0f;
          }
        }
      }

      static float s_accel_a  = 0.0f;
      static float s_accel_fr = 0.0f;
      bool is_boosting = boost_on;
      float vfr2 = gdata->data.vfr > 0.0f ? gdata->data.vfr : 1.0f;

      if (is_boosting) {
        s_accel_a += vfr2 * 0.03f;
        if (s_accel_a > 1.0f) s_accel_a = 1.0f;
      } else {
        s_accel_a -= vfr2 * 0.03f;
        if (s_accel_a < 0.0f) s_accel_a = 0.0f;
      }
      s_accel_fr += vfr2 * 0.22f;

      if (gdata->touch_ctrl.tp_tracking && gdata->touch_ctrl.tp_visible
          && !usrs->hotkeys[HOTKEY_BOT].active && !usrs->arrow_invisible) {
        float acx = gdata->touch_ctrl.tp_cursor_x;
        float acy = gdata->touch_ctrl.tp_cursor_y;
        arrow_start_point(user_settings_get_arrow_start(usrs), sw, sh, &acx,
                          &acy);

        /* Must match the real steering vector in input.c (xm/ym =
         * cursor - center, i.e. "point toward where you're dragging").
         * This used to be computed the other way around (center -
         * cursor), which pointed the arrow back at the player instead
         * of in the direction of travel. */
        float dir_angle = atan2f(acy - sh * 0.5f, acx - sw * 0.5f);
        float rot  = dir_angle;
        float cs   = cosf(rot);
        float sn_v = sinf(rot);

        float boost_sz = usrs->boost_arrow_anim ? (1.0f + 0.5f * s_accel_a) : 1.0f;
        float aw = sh * 0.11f  * usrs->arrow_size * boost_sz;
        float ah = sh * 0.066f * usrs->arrow_size * boost_sz;

        #define ARPT(px, py) \
          (ImVec2){ acx + (px)*cs - (py)*sn_v, \
                    acy + (px)*sn_v + (py)*cs }

        ImU32 fill_col   = IM_COL32((int)(ar*255),(int)(ag*255),(int)(ab*255), 230);

        ImU32 border_col = IM_COL32((int)(ar*178),(int)(ag*178),(int)(ab*178), 255);

        if (usrs->arrow_style >= ARROW_STYLE_COUNT) {
          /* Recolourable shape: drawn as polygons in the colour picked in
             Settings > Controls > Arrow shapes (arrow_shape_color). Same
             centre, rotation and width as the atlas arrows below, so Size
             and "Grows on boost" apply to it too. */
          arrow_shape_draw(dl, usrs->arrow_style - ARROW_STYLE_COUNT, acx, acy,
                           cs, sn_v, aw, usrs->arrow_shape_color, 0.92f);
        } else if (usr->r && usr->r->arrow_atlas_ds) {
          /* Textured steering arrow: whichever design is picked in
             Settings > Controls > Arrow design (usrs->arrow_style) is
             what actually gets drawn here now. qw/qh keep the same
             overall footprint the old hand-drawn shape used, but
             qh is derived from the source image's real aspect ratio
             instead of a fixed constant, so non-square designs (like
             the newest one) aren't stretched. */
          float style_aspect = arrow_style_aspect(usrs->arrow_style);
          float qw = aw;
          float qh = aw / style_aspect;

          float u0, v0, u1, v1;
          arrow_style_uv_bounds(usrs->arrow_style, &u0, &v0, &u1, &v1);

          ImVec2 p_tl = ARPT(-0.5f*qw, -0.5f*qh);
          ImVec2 p_tr = ARPT( 0.5f*qw, -0.5f*qh);
          ImVec2 p_br = ARPT( 0.5f*qw,  0.5f*qh);
          ImVec2 p_bl = ARPT(-0.5f*qw,  0.5f*qh);

          ImTextureRef arrow_tex = {NULL, (ImTextureID)usr->r->arrow_atlas_ds};

          /* Verified empirically against a device screenshot: with a
             direct (unflipped) UV mapping the tip rendered on the
             wrong side, so this flips U -- tip (low u) goes on local
             +X, tail (high u) on local -X. */
          ImDrawList_AddImageQuad(dl, arrow_tex, p_tl, p_tr, p_br, p_bl,
            (ImVec2){u1, v0}, (ImVec2){u0, v0},
            (ImVec2){u0, v1}, (ImVec2){u1, v1},
            IM_COL32(255, 255, 255, 230));

        } else {
          /* Fallback if the atlas texture failed to load for any
             reason: the original hand-drawn dart shape. */
          ImVec2 body[4] = {
            ARPT(-0.10f*aw, -0.25f*ah),
            ARPT( 0.50f*aw, -0.25f*ah),
            ARPT( 0.50f*aw,  0.25f*ah),
            ARPT(-0.10f*aw,  0.25f*ah),
          };
          ImDrawList_AddConvexPolyFilled(dl, body, 4, fill_col);

          ImDrawList_AddTriangleFilled(dl,
            ARPT(-0.10f*aw, -0.50f*ah),
            ARPT(-0.10f*aw, -0.25f*ah),
            ARPT(-0.50f*aw,  0.00f   ),
            fill_col);

          ImDrawList_AddTriangleFilled(dl,
            ARPT(-0.10f*aw,  0.25f*ah),
            ARPT(-0.10f*aw,  0.50f*ah),
            ARPT(-0.50f*aw,  0.00f   ),
            fill_col);

          ImVec2 outline[7] = {
            ARPT(-0.10f*aw, -0.50f*ah),
            ARPT(-0.10f*aw, -0.25f*ah),
            ARPT( 0.50f*aw, -0.25f*ah),
            ARPT( 0.50f*aw,  0.25f*ah),
            ARPT(-0.10f*aw,  0.25f*ah),
            ARPT(-0.10f*aw,  0.50f*ah),
            ARPT(-0.50f*aw,  0.00f   ),
          };
          ImDrawList_AddPolyline(dl, outline, 7, border_col,
            ImDrawFlags_Closed, 3.0f);
        }

        /* Boost pulse-glow layer removed: the arrow used to grow a
           second, brighter copy of itself behind it (pulsing opacity
           via s_accel_a/s_accel_fr) whenever boosting. That glow
           silhouette is gone for good; the arrow's own size on boost
           is controlled separately by boost_arrow_anim above (off by
           default, toggle in Controls > Touch Arrow Cursor). */

        #undef ARPT
      }
    }

    {
      static float s_boost_a = 0.78f;
      float vfr3 = gdata->data.vfr > 0.0f ? gdata->data.vfr : 1.0f;
      if (boost_on) { s_boost_a += vfr3 * 0.035f; if (s_boost_a > 1.00f) s_boost_a = 1.00f; }
      else          { s_boost_a -= vfr3 * 0.035f; if (s_boost_a < 0.78f) s_boost_a = 0.78f; }

      float eff_a = s_boost_a * usrs->boost_opacity;
      float img_half = br * (boost_on ? 1.02f : 1.00f);
      ImVec2 p0 = { bcx - img_half, bcy - img_half };
      ImVec2 p1 = { bcx + img_half, bcy + img_half };

      if (usr->r && usr->r->boost_button_ds) {
        ImTextureRef tex = (ImTextureRef){ NULL, (ImTextureID)usr->r->boost_button_ds };
        ImDrawList_AddImage(dl, tex, p0, p1, (ImVec2){0,0}, (ImVec2){1,1},
          IM_COL32(255, 255, 255, (int)(eff_a * 255.0f)));
      } else {
        ImU32 fill_c = IM_COL32(170, 170, 170, (int)(eff_a * 180.0f));
        ImU32 icon_c = IM_COL32(255, 255, 255, (int)(eff_a * 255.0f));
        ImDrawList_AddCircleFilled(dl, (ImVec2){bcx,bcy}, br, fill_c, 48);
        ImVec2 a = { bcx,        bcy - br * 0.34f };
        ImVec2 b = { bcx - br*0.44f, bcy + br * 0.18f };
        ImVec2 c = { bcx + br*0.44f, bcy + br * 0.18f };
        ImDrawList_AddTriangleFilled(dl, a, b, c, icon_c);
      }
    }

  }

  if (gdata->data.follow_view) {
    float sh = (float)ctx->size[1];
    float sw = (float)ctx->size[0];
    static const char* hk_short[NUM_STORED_HOTKEYS] = {
      "HUD","Names","BigF","Asst","Bot","Menu","Restart","Quit"
    };
    ImDrawList* hkdl = igGetForegroundDrawList_ViewportPtr(igGetMainViewport());
    float btn_h  = sh * 0.065f;
    float btn_w  = sw * 0.130f;
    float margin2 = sw * 0.012f;
    float start_y = sh * 0.012f;
    int   hk_col  = 0;

    for (int hi = 0; hi < NUM_STORED_HOTKEYS; hi++) {
      if (!usrs->hk_show_btn[hi]) continue;
      float bx = margin2 + (float)hk_col * (btn_w + margin2);
      float by = start_y;
      hk_col++;
      bool is_on = usrs->hotkeys[hi].active;
      ImU32 hk_bg  = is_on ? IM_COL32(55,175,75,200)  : IM_COL32(30,30,50,170);
      ImU32 hk_brd = is_on ? IM_COL32(100,220,120,230): IM_COL32(140,140,160,180);
      ImU32 hk_txt = IM_COL32(255,255,255, is_on ? 240 : 180);
      float rnd    = btn_h * 0.22f;
      ImDrawList_AddRectFilled(hkdl,
        (ImVec2){bx, by}, (ImVec2){bx+btn_w, by+btn_h}, hk_bg,  rnd, 0);
      ImDrawList_AddRect(hkdl,
        (ImVec2){bx, by}, (ImVec2){bx+btn_w, by+btn_h}, hk_brd, rnd, 0, 1.5f);
      float fsz = btn_h * 0.40f;
      float tsc = fsz / igGetFontSize();
      ImVec2 tsz; igCalcTextSize(&tsz, hk_short[hi], NULL, false, -1.0f);
      ImDrawList_AddText_FontPtr(hkdl, igGetFont(), fsz,
        (ImVec2){bx + btn_w*0.5f - tsz.x*tsc*0.5f, by + btn_h*0.5f - fsz*0.5f},
        hk_txt, hk_short[hi], NULL, 0, NULL);

      ImGuiIO* hkio = igGetIO_Nil();
      if (hkio && igIsMouseClicked_Bool(0, false)) {
        float mx = hkio->MousePos.x, my = hkio->MousePos.y;
        if (mx >= bx && mx <= bx+btn_w && my >= by && my <= by+btn_h)
          usrs->hotkeys[hi].active = !usrs->hotkeys[hi].active;
      }
    }
  }

  if (gdata->data.follow_view || gdata->curr_screen == CONTROLS ||
      gdata->curr_screen == KEYBOARD_EDITOR) {

    extern float g_zslider_left, g_zslider_top, g_zslider_right, g_zslider_bottom;
    extern float g_zslider_half_h;
    extern bool  g_zslider_horizontal;

    float sw2 = (float)ctx->size[0];
    float sh2 = (float)ctx->size[1];

    float zs_half_h = sh2 * usrs->zslider_rel_h;
    float zs_thick  = usrs->zslider_thick;
    if (!(zs_thick >= 0.5f && zs_thick <= 3.0f)) zs_thick = 1.0f;
    float zs_half_w = sh2 * 0.022f * zs_thick;
    float zs_cx     = sw2 * usrs->zslider_rel_x;
    float zs_cy     = sh2 * usrs->zslider_rel_y;

    g_zslider_horizontal = usrs->zslider_horizontal;

    bool preview_controls = (gdata->curr_screen == CONTROLS ||
                             gdata->curr_screen == KEYBOARD_EDITOR);
    if (usrs->zslider_hidden && !preview_controls) {

      g_zslider_left = g_zslider_right = g_zslider_top = g_zslider_bottom = 0;
      g_zslider_half_h = 1;
    } else {
      ImDrawList* zdl = (gdata->preview_active || preview_controls)
                              ? igGetBackgroundDrawList(igGetMainViewport())
                              : igGetForegroundDrawList_ViewportPtr(igGetMainViewport());
      float zopa = usrs->zslider_opacity;
      ImU32 track_col = IM_COL32(255, 255, 255, (int)(50  * zopa));
      ImU32 track_brd = IM_COL32(255, 255, 255, (int)(90  * zopa));
      ImU32 thumb_col = IM_COL32(255, 255, 255, (int)(180 * zopa));
      ImU32 thumb_brd = IM_COL32(255, 255, 255, (int)(230 * zopa));

      static float s_thumb_vis_offset = 0.0f;
      float target_offset = env->wnd->touch.zslider_offset;
      s_thumb_vis_offset += (target_offset - s_thumb_vis_offset) * 0.25f;
      bool  touching = (env->wnd->touch.zslider_ptr_id != -1);

      if (touching && target_offset != 0.0f) {
        float half = zs_half_h > 1.0f ? zs_half_h : 1.0f;
        float norm = target_offset / half;
        if (norm >  1.0f) norm =  1.0f;
        if (norm < -1.0f) norm = -1.0f;

        gdata->data.ms_zoom *= expf(norm * 4.0f
                                    * usrs->zoom_sensitivity
                                    * usrs->zoom_step);
        if (gdata->data.ms_zoom > MAX_ZOOM_IN)  gdata->data.ms_zoom = MAX_ZOOM_IN;
        if (gdata->data.ms_zoom < MAX_ZOOM_OUT) gdata->data.ms_zoom = MAX_ZOOM_OUT;
      }

      ImU32 t_fill = touching ? IM_COL32(180,220,255,(int)(220*zopa))
                               : IM_COL32(255,255,255,(int)(160*zopa));

      if (usrs->zslider_horizontal) {

        float half_l = zs_half_h;
        float half_t = zs_half_w;

        g_zslider_left   = zs_cx - half_l * 1.5f;
        g_zslider_right  = zs_cx + half_l * 1.5f;
        g_zslider_top    = zs_cy - half_t * 1.5f;
        g_zslider_bottom = zs_cy + half_t * 1.5f;
        g_zslider_half_h = half_l;

        ImDrawList_AddRectFilled(zdl,
          (ImVec2){zs_cx - half_l, zs_cy - half_t * 0.18f},
          (ImVec2){zs_cx + half_l, zs_cy + half_t * 0.18f},
          track_col, half_t * 0.18f, 0);

        float lbl_sz = half_t * 1.1f;
        ImVec2 lbl_m_sz; igCalcTextSize(&lbl_m_sz, "-", NULL, false, -1.0f);
        ImVec2 lbl_p_sz; igCalcTextSize(&lbl_p_sz, "+", NULL, false, -1.0f);
        float  lbl_sc = lbl_sz / igGetFontSize();
        ImDrawList_AddText_FontPtr(zdl, igGetFont(), lbl_sz,
          (ImVec2){zs_cx - half_l - lbl_m_sz.x * lbl_sc - 4,
                   zs_cy - lbl_sz * 0.5f},
          IM_COL32(255,255,255,(int)(120*zopa)), "-", NULL, 0, NULL);
        ImDrawList_AddText_FontPtr(zdl, igGetFont(), lbl_sz,
          (ImVec2){zs_cx + half_l + 4, zs_cy - lbl_sz * 0.5f},
          IM_COL32(255,255,255,(int)(120*zopa)), "+", NULL, 0, NULL);

        float thumb_x = zs_cx + s_thumb_vis_offset;
        float thumb_hw = half_t * 1.4f;
        float thumb_hh = half_t * 1.1f;
        ImDrawList_AddRectFilled(zdl,
          (ImVec2){thumb_x - thumb_hw, zs_cy - thumb_hh},
          (ImVec2){thumb_x + thumb_hw, zs_cy + thumb_hh},
          t_fill, thumb_hw * 0.5f, 0);
        ImDrawList_AddRect(zdl,
          (ImVec2){thumb_x - thumb_hw, zs_cy - thumb_hh},
          (ImVec2){thumb_x + thumb_hw, zs_cy + thumb_hh},
          thumb_brd, thumb_hw * 0.5f, 0, 1.8f);

      } else {

        g_zslider_half_h = zs_half_h;
        g_zslider_left   = zs_cx - zs_half_w * 1.5f;
        g_zslider_right  = zs_cx + zs_half_w * 1.5f;
        g_zslider_top    = zs_cy - zs_half_h;
        g_zslider_bottom = zs_cy + zs_half_h;

        ImDrawList_AddRectFilled(zdl,
          (ImVec2){zs_cx - zs_half_w * 0.18f, zs_cy - zs_half_h},
          (ImVec2){zs_cx + zs_half_w * 0.18f, zs_cy + zs_half_h},
          track_col, zs_half_w * 0.18f, 0);

        float lbl_sz = zs_half_w * 1.1f;
        ImVec2 lbl_in_sz;  igCalcTextSize(&lbl_in_sz,  "+", NULL, false, -1.0f);
        ImVec2 lbl_out_sz; igCalcTextSize(&lbl_out_sz, "-", NULL, false, -1.0f);
        float lbl_sc = lbl_sz / igGetFontSize();
        ImDrawList_AddText_FontPtr(zdl, igGetFont(), lbl_sz,
          (ImVec2){zs_cx - lbl_in_sz.x  * lbl_sc * 0.5f, zs_cy + zs_half_h + 4},
          IM_COL32(255,255,255,(int)(120*zopa)), "+", NULL, 0, NULL);
        ImDrawList_AddText_FontPtr(zdl, igGetFont(), lbl_sz,
          (ImVec2){zs_cx - lbl_out_sz.x * lbl_sc * 0.5f, zs_cy - zs_half_h - lbl_sz - 4},
          IM_COL32(255,255,255,(int)(120*zopa)), "-", NULL, 0, NULL);

        float thumb_y = zs_cy + s_thumb_vis_offset;
        float thumb_h = zs_half_w * 1.4f;
        float thumb_w = zs_half_w * 1.1f;
        ImDrawList_AddRectFilled(zdl,
          (ImVec2){zs_cx - thumb_w, thumb_y - thumb_h},
          (ImVec2){zs_cx + thumb_w, thumb_y + thumb_h},
          t_fill, thumb_w * 0.5f, 0);
        ImDrawList_AddRect(zdl,
          (ImVec2){zs_cx - thumb_w, thumb_y - thumb_h},
          (ImVec2){zs_cx + thumb_w, thumb_y + thumb_h},
          thumb_brd, thumb_w * 0.5f, 0, 1.8f);
      }
    }
  }

  if (usrs->hotkeys[HOTKEY_BOT].active && usrs->bot_vis) {
    extern sbot_dbg g_bot_dbg;
    if (g_bot_dbg.active) {
      ImDrawList* bdl = igGetWindowDrawList();
      float gsc = gdata->data.gsc;
      float vx  = gdata->data.view_xx;
      float vy  = gdata->data.view_yy;
      double T  = igGetTime();
#define W2SX(wx) (mww2 + ((wx) - vx) * gsc)
#define W2SY(wy) (mhh2 + ((wy) - vy) * gsc)
#define PULSE(base, spd) ((float)((base) * (0.5 + 0.5 * sin(T * (spd)))))

      float shx = W2SX(g_bot_dbg.bx);
      float shy = W2SY(g_bot_dbg.by);

      /* 1. body segments (type=1): blue filled dots */
      for (int _i = 0; _i < g_bot_dbg.coll_n; _i++) {
        if (g_bot_dbg.coll_type[_i] != 1) continue;
        float cx = W2SX(g_bot_dbg.coll_x[_i]);
        float cy = W2SY(g_bot_dbg.coll_y[_i]);
        float cr = (g_bot_dbg.coll_r[_i] * 0.5f) * gsc;
        if (cr < 3.0f) cr = 3.0f;
        ImDrawList_AddCircleFilled(bdl, (ImVec2){cx, cy}, cr,
          IM_COL32(50, 120, 255, 128), 16);
      }

      /* 2. gradient threat lines + heatmap (head -> each coll pt) */
      for (int _i = 0; _i < g_bot_dbg.coll_n; _i++) {
        float cx  = W2SX(g_bot_dbg.coll_x[_i]);
        float cy  = W2SY(g_bot_dbg.coll_y[_i]);
        float d   = sqrtf(g_bot_dbg.coll_d2[_i]);
        float rad = g_bot_dbg.brad;
        ImU32 col;
        if (d < rad * 5.0f) {
          col = IM_COL32(255, 60,  0, 200);
          /* heatmap: concentric red glow */
          float hr = g_bot_dbg.coll_r[_i] * gsc * 3.0f;
          ImDrawList_AddCircleFilled(bdl,(ImVec2){cx,cy},hr,  IM_COL32(255,0,0,30),20);
          ImDrawList_AddCircleFilled(bdl,(ImVec2){cx,cy},hr*.6f,IM_COL32(255,80,0,50),16);
          ImDrawList_AddCircleFilled(bdl,(ImVec2){cx,cy},hr*.3f,IM_COL32(255,165,0,70),12);
        } else if (d < rad * 15.0f) {
          col = IM_COL32(255, 220, 0, 180);
          float hr = g_bot_dbg.coll_r[_i] * gsc * 2.0f;
          ImDrawList_AddCircleFilled(bdl,(ImVec2){cx,cy},hr,  IM_COL32(255,165,0,25),16);
          ImDrawList_AddCircleFilled(bdl,(ImVec2){cx,cy},hr*.5f,IM_COL32(255,220,0,40),12);
        } else {
          col = IM_COL32(50, 220, 80, 140);
        }
        ImDrawList_AddLine(bdl, (ImVec2){shx, shy}, (ImVec2){cx, cy}, col, 1.5f);
      }

      /* 3. collision point circles by type */
      for (int _i = 0; _i < g_bot_dbg.coll_n; _i++) {
        float cx = W2SX(g_bot_dbg.coll_x[_i]);
        float cy = W2SY(g_bot_dbg.coll_y[_i]);
        float cr = g_bot_dbg.coll_r[_i] * gsc;
        if (cr < 3.0f) cr = 3.0f;
        if (g_bot_dbg.coll_type[_i] == 0) {
          /* enemy head: red outline */
          ImDrawList_AddCircle(bdl, (ImVec2){cx, cy}, cr,
            IM_COL32(255, 50, 50, 220), 24, 2.0f);
        } else if (g_bot_dbg.coll_type[_i] == 2) {
          /* wall point: yellow outline */
          ImDrawList_AddCircle(bdl, (ImVec2){cx, cy}, cr,
            IM_COL32(255, 220, 0, 200), 16, 1.5f);
        }
      }

      /* 4. head detection circle (yellow, pulsing) */
      float hcx = W2SX(g_bot_dbg.head_cx);
      float hcy = W2SY(g_bot_dbg.head_cy);
      float hcr = g_bot_dbg.head_cr * gsc;
      ImDrawList_AddCircle(bdl, (ImVec2){hcx, hcy}, hcr,
        IM_COL32(255, 230, 0, (int)(PULSE(200.0f, 2.0f))), 32, 1.5f);

      /* 5. encircle detection circles */
      float er1 = g_bot_dbg.encircle_r1 * gsc;
      float er2 = g_bot_dbg.encircle_r2 * gsc;
      if (g_bot_dbg.encircle_state == 1) {
        /* being encircled by one snake: red filled */
        ImDrawList_AddCircleFilled(bdl, (ImVec2){shx, shy}, er1,
          IM_COL32(255, 50, 50, (int)(PULSE(60.0f, 3.0f))), 48);
        ImDrawList_AddCircle(bdl, (ImVec2){shx, shy}, er1,
          IM_COL32(255, 50, 50, (int)(PULSE(200.0f, 3.0f))), 48, 2.0f);
      } else if (g_bot_dbg.encircle_state == 2) {
        /* all-around threat: yellow filled */
        ImDrawList_AddCircleFilled(bdl, (ImVec2){shx, shy}, er2,
          IM_COL32(255, 180, 0, (int)(PULSE(50.0f, 2.0f))), 48);
        ImDrawList_AddCircle(bdl, (ImVec2){shx, shy}, er2,
          IM_COL32(255, 180, 0, (int)(PULSE(180.0f, 2.0f))), 48, 2.0f);
      } else {
        /* no threat: quiet blue pulsing outline */
        ImDrawList_AddCircle(bdl, (ImVec2){shx, shy}, er1,
          IM_COL32(80, 180, 255, (int)(PULSE(120.0f, 1.0f))), 48, 1.5f);
      }

      /* 6. avoidance lines (orange forward + red to intersect) */
      if (g_bot_dbg.avoid_active) {
        float fwdx = W2SX(g_bot_dbg.avoid_fwd_x);
        float fwdy = W2SY(g_bot_dbg.avoid_fwd_y);
        float aix  = W2SX(g_bot_dbg.avoid_ix);
        float aiy  = W2SY(g_bot_dbg.avoid_iy);
        ImDrawList_AddLine(bdl, (ImVec2){shx, shy}, (ImVec2){fwdx, fwdy},
          IM_COL32(255, 140, 0, 220), 2.0f);
        ImDrawList_AddLine(bdl, (ImVec2){shx, shy}, (ImVec2){aix, aiy},
          IM_COL32(255, 40, 40, 220), 2.0f);
        ImDrawList_AddCircleFilled(bdl, (ImVec2){aix, aiy}, 6.0f,
          IM_COL32(255, 40, 40, 255), 12);
      }

      /* 6a. coil zones: outer oval (yellow) and red zone (red) */
      if (g_bot_dbg.arc_n > 1) {
        for (int _e = 0; _e < 2; _e++) {
          float ecx = _e ? g_bot_dbg.zone_cx : g_bot_dbg.outer_cx;
          float ecy = _e ? g_bot_dbg.zone_cy : g_bot_dbg.outer_cy;
          float ea_ = _e ? g_bot_dbg.zone_a : g_bot_dbg.outer_a;
          float eb_ = _e ? g_bot_dbg.zone_b : g_bot_dbg.outer_b;
          ImU32 ecol = _e ? IM_COL32(255, 60, 60, 200)
                          : IM_COL32(255, 220, 0, 110);
          ImVec2 eprev = {0.0f, 0.0f};
          for (int _k = 0; _k <= 32; _k++) {
            float eang = (float)_k / 32.0f * 6.2831853f;
            float lu = ea_ * cosf(eang), lv = eb_ * sinf(eang);
            float wx = ecx + lu * g_bot_dbg.zone_ax - lv * g_bot_dbg.zone_ay;
            float wy = ecy + lu * g_bot_dbg.zone_ay + lv * g_bot_dbg.zone_ax;
            ImVec2 ecur = {W2SX(wx), W2SY(wy)};
            if (_k > 0) ImDrawList_AddLine(bdl, eprev, ecur, ecol, 1.5f);
            eprev = ecur;
          }
        }
      }

      /* 6b. coil: predicted arc (cyan) + the threat it reacts to */
      if (g_bot_dbg.arc_n > 1) {
        for (int _i = 0; _i + 1 < g_bot_dbg.arc_n; _i++)
          ImDrawList_AddLine(bdl,
            (ImVec2){W2SX(g_bot_dbg.arc_x[_i]),     W2SY(g_bot_dbg.arc_y[_i])},
            (ImVec2){W2SX(g_bot_dbg.arc_x[_i + 1]), W2SY(g_bot_dbg.arc_y[_i + 1])},
            IM_COL32(0, 230, 255, 170), 2.0f);
      }
      if (g_bot_dbg.thr_kind != 0) {
        ImU32 tc = g_bot_dbg.thr_kind == 3 ? IM_COL32(255, 40, 40, 230)
                 : g_bot_dbg.thr_kind == 2 ? IM_COL32(255, 200, 0, 230)
                 :                           IM_COL32(60, 140, 255, 230);
        float tex = W2SX(g_bot_dbg.thr_ex), tey = W2SY(g_bot_dbg.thr_ey);
        float tqx = W2SX(g_bot_dbg.thr_qx), tqy = W2SY(g_bot_dbg.thr_qy);
        ImDrawList_AddLine(bdl, (ImVec2){tex, tey}, (ImVec2){tqx, tqy}, tc, 2.5f);
        ImDrawList_AddCircleFilled(bdl, (ImVec2){tqx, tqy}, 7.0f, tc, 12);
        ImDrawList_AddCircle(bdl, (ImVec2){tex, tey}, 10.0f, tc, 16, 2.5f);
      }

      /* 7. food target: green crosshair + dim line */
      if (g_bot_dbg.has_food) {
        float fx  = W2SX(g_bot_dbg.food_x);
        float fy  = W2SY(g_bot_dbg.food_y);
        float fcs = 12.0f;
        ImDrawList_AddLine(bdl,(ImVec2){shx,shy},(ImVec2){fx,fy},
          IM_COL32(50,220,80,80),1.0f);
        ImDrawList_AddCircleFilled(bdl,(ImVec2){fx,fy},5.0f,
          IM_COL32(50,255,100,230),12);
        ImDrawList_AddLine(bdl,(ImVec2){fx-fcs,fy},(ImVec2){fx+fcs,fy},
          IM_COL32(50,255,100,230),1.8f);
        ImDrawList_AddLine(bdl,(ImVec2){fx,fy-fcs},(ImVec2){fx,fy+fcs},
          IM_COL32(50,255,100,230),1.8f);
      }

      /* 8. goal: magenta crosshair + line from head */
      float gx  = W2SX(g_bot_dbg.goal_x);
      float gy  = W2SY(g_bot_dbg.goal_y);
      float gcs = 14.0f;
      ImDrawList_AddLine(bdl,(ImVec2){shx,shy},(ImVec2){gx,gy},
        IM_COL32(255,80,255,160),1.5f);
      ImDrawList_AddLine(bdl,(ImVec2){gx-gcs,gy},(ImVec2){gx+gcs,gy},
        IM_COL32(255,80,255,255),2.0f);
      ImDrawList_AddLine(bdl,(ImVec2){gx,gy-gcs},(ImVec2){gx,gy+gcs},
        IM_COL32(255,80,255,255),2.0f);
      ImDrawList_AddCircle(bdl,(ImVec2){gx,gy},6.0f,
        IM_COL32(255,80,255,255),12,2.0f);

      /* 9. stage badge */
      const char* stage_lbl = g_bot_dbg.stage == 2 ? "BOT: COIL"
                            : g_bot_dbg.stage == 1 ? "BOT: ENCIRCLE"
                            :                        "BOT: AVOID";
      ImU32 stage_col = g_bot_dbg.stage == 2 ? IM_COL32(255,160, 40,255)
                      : g_bot_dbg.stage == 1 ? IM_COL32(255, 80, 80,255)
                      :                        IM_COL32( 80,200,255,255);
      float badge_x = mww2 * 0.06f;
      float badge_y = mhh2 * 0.08f;
      ImDrawList_AddRectFilled(bdl,
        (ImVec2){badge_x - 6, badge_y - 4},
        (ImVec2){badge_x + 170, badge_y + 68},
        IM_COL32(0,0,0,160), 4.0f, 0);
      ImDrawList_AddText_FontPtr(bdl, NULL, 18.0f,
        (ImVec2){badge_x, badge_y}, stage_col, stage_lbl, NULL, 0, NULL);
      const char* accel_lbl = g_bot_dbg.accel ? "  BOOST" : "  coast";
      ImU32 accel_col = g_bot_dbg.accel ? IM_COL32(255,220,50,255)
                                         : IM_COL32(160,160,160,180);
      ImDrawList_AddText_FontPtr(bdl, NULL, 16.0f,
        (ImVec2){badge_x, badge_y + 24}, accel_col, accel_lbl, NULL, 0, NULL);
      if (g_bot_dbg.arc_n > 1) {
        const char* tier_lbl = g_bot_dbg.zone_tier == 3 ? "  zone: REACT"
                             : g_bot_dbg.zone_tier == 2 ? "  zone: push"
                             :                            "  zone: free";
        ImU32 tier_col = g_bot_dbg.zone_tier == 3 ? IM_COL32(255, 80, 80, 255)
                       : g_bot_dbg.zone_tier == 2 ? IM_COL32(255, 220, 50, 255)
                       :                            IM_COL32(80, 255, 120, 255);
        ImDrawList_AddText_FontPtr(bdl, NULL, 16.0f,
          (ImVec2){badge_x, badge_y + 44}, tier_col, tier_lbl, NULL, 0, NULL);
      }

#undef PULSE
#undef W2SX
#undef W2SY
    }
  }
#endif
}
