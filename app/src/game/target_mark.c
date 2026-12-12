#include "target_mark.h"

#include <math.h>
#include <stdio.h>
#include <string.h>

#include "../user.h"
#include "global_chat.h"
#ifdef ANDROID
#include "../android_glfw_shim.h"
#endif

#ifndef IM_COL32
#define IM_COL32(R, G, B, A)                                        \
  (((ImU32)(A) << 24) | ((ImU32)(B) << 16) | ((ImU32)(G) << 8) | \
   (ImU32)(R))
#endif
#define MARK_MAX 24
#define MARK_TTL 300.0     /* forgotten 5 minutes after last seen */
#define MARK_RESEND 5.0    /* how often a mark is re-shared */
#define PICK_MAX 16        /* snakes offered at once */

typedef struct {
  int skin, id, pattern;
  double seen, sent;
  bool used, off; /* off: removed by me, ignore teammates' repeats */
} mark;

static mark s_marks[MARK_MAX];
static bool s_picking;
static char s_server[96];
static int s_snake_id = -1;

static mark* find_mark(int skin, int id) {
  for (int i = 0; i < MARK_MAX; i++)
    if (s_marks[i].used && s_marks[i].skin == skin && s_marks[i].id == id)
      return &s_marks[i];
  return NULL;
}

/* Existing slot, else a free one, else the stalest. */
static mark* add_mark(int skin, int id, int pattern) {
  mark* m = find_mark(skin, id);
  if (m) return m;
  m = &s_marks[0];
  for (int i = 0; i < MARK_MAX; i++) {
    if (!s_marks[i].used) { m = &s_marks[i]; break; }
    if (s_marks[i].seen < m->seen) m = &s_marks[i];
  }
  *m = (mark){.skin = skin, .id = id, .pattern = pattern, .used = true,
              .sent = -MARK_RESEND};
  return m;
}

void target_mark_receive(const char* key) {
  int skin, id, pattern = 0;
  if (!key || sscanf(key, "%d_%d_%d", &skin, &id, &pattern) < 2) return;
  add_mark(skin, id, pattern)->seen = igGetTime();
}

void target_mark_next_outgoing(char* out, size_t cap) {
  double now = igGetTime();
  if (cap) out[0] = 0;
  for (int i = 0; i < MARK_MAX; i++) {
    mark* m = &s_marks[i];
    if (!m->used || m->off || now - m->sent < MARK_RESEND ||
        now - m->seen > MARK_RESEND)
      continue;
    snprintf(out, cap, "%d_%d_%d", m->skin, m->id, m->pattern);
    m->sent = now;
    return;
  }
}

static int skin_pattern(const game_data* g, const snake* o) {
  if (o->cusk && o->cusk_len > 0) return o->cusk_data[0] + o->cusk_len;
  return g->default_skins[o->cv][1] + g->default_skins[o->cv][0];
}

static bool tapped(tenv* env, float* x, float* y) {
#ifdef ANDROID
  touch_state* ui = &env->wnd->ui_touch;
  if (!ui->just_down) return false;
  *x = ui->x;
  *y = ui->y;
  return true;
#else
  (void)env;
  if (!igIsMouseClicked_Bool(0, false)) return false;
  ImVec2 p;
  igGetMousePos(&p);
  *x = p.x;
  *y = p.y;
  return true;
#endif
}

static void capture(float x, float y, float rx, float ry) {
#ifdef ANDROID
  android_ui_capture_rect(x - rx, y - ry, x + rx, y + ry);
#else
  (void)x; (void)y; (void)rx; (void)ry;
#endif
}

static void draw_bullseye(ImDrawList* dl, ImVec2 c, float r) {
  for (int i = 0; i < 5; i++)
    ImDrawList_AddCircle(dl, c, r * (1.0f - i * 0.2f),
                         i % 2 ? IM_COL32(255, 255, 255, 255)
                               : IM_COL32(255, 40, 40, 255),
                         24, r * 0.14f);
}

void target_mark_draw(tenv* env) {
  tuser_data* usr = env->usr;
  game_data* g = &usr->gdata;
  if (g->conn != CONNECTED || g->curr_screen != PLAYING) {
    s_picking = false;
    return;
  }
  if (strncmp(s_server, usr->usrs.ipv4, sizeof s_server - 1)) {
    memset(s_marks, 0, sizeof s_marks); /* snake ids are per server */
    snprintf(s_server, sizeof s_server, "%s", usr->usrs.ipv4);
  }
  if (s_snake_id != g->data.snake_id) {
    s_snake_id = g->data.snake_id;
    s_picking = false;
  }
  if (g->settings_popup || igIsPopupOpen_Str("", ImGuiPopupFlags_AnyPopup))
    return;

  const float sw = (float)env->ctx->size[0], sh = (float)env->ctx->size[1];
  const double now = igGetTime();
  ImDrawList* dl = igGetBackgroundDrawList(igGetMainViewport());
  float tx = 0, ty = 0;
  bool tap = tapped(env, &tx, &ty);

  /* Mark / Cancel button, top centre. */
  const char* label = s_picking ? "CANCEL" : "MARK";
  ImVec2 ts;
  igCalcTextSize(&ts, label, NULL, false, -1);
  const float bw = ts.x * 0.5f + sh * 0.025f, bh = ts.y * 0.5f + sh * 0.012f;
  const ImVec2 bc = {sw * 0.5f, bh + 8.0f};
  capture(bc.x, bc.y, bw, bh);
  ImDrawList_AddRectFilled(dl, (ImVec2){bc.x - bw, bc.y - bh},
                           (ImVec2){bc.x + bw, bc.y + bh},
                           s_picking ? IM_COL32(190, 50, 50, 210)
                                     : IM_COL32(0, 0, 0, 140),
                           bh, 0);
  ImDrawList_AddText_Vec2(dl, (ImVec2){bc.x - ts.x * 0.5f, bc.y - ts.y * 0.5f},
                          IM_COL32(255, 255, 255, 230), label, NULL);
  if (tap && fabsf(tx - bc.x) <= bw && fabsf(ty - bc.y) <= bh) {
    s_picking = !s_picking;
    return;
  }

  snake* picked = NULL;
  float best = 1e18f;
  int offered = 0;
  const int count = tdarray_length(g->data.snakes);
  for (int i = 0; i < count; i++) {
    snake* o = g->data.snakes + i;
    if (o->id == g->data.snake_id || o->dead) continue;
    const float x =
        sw * 0.5f + (o->xx + o->fx - g->data.view_xx) * g->data.gsc;
    const float y =
        sh * 0.5f + (o->yy + o->fy - g->data.view_yy) * g->data.gsc;
    if (x < 0 || y < 0 || x > sw || y > sh) continue;

    mark* m = find_mark(o->cv, o->id);
    if (m && now - m->seen > MARK_TTL) {
      m->used = false;
      m = NULL;
    }
    if (m) m->seen = now;
    if (m && !m->off) {
      const float r = sh * 0.016f;
      draw_bullseye(dl, (ImVec2){x, y + 14.5f * o->sc * g->data.gsc + r * 2.5f},
                    r);
    }

    if (!s_picking || offered >= PICK_MAX || global_chat_is_teammate(o->nk))
      continue;
    offered++;
    const float hit = fmaxf(sh * 0.05f, 20.0f * o->sc * g->data.gsc);
    capture(x, y, hit, hit);
    ImDrawList_AddCircle(dl, (ImVec2){x, y}, hit, IM_COL32(255, 220, 40, 230),
                         32, 3.0f);
    const float d2 = (tx - x) * (tx - x) + (ty - y) * (ty - y);
    if (tap && d2 <= hit * hit && d2 < best) {
      best = d2;
      picked = o;
    }
  }

  if (picked) {
    mark* m = find_mark(picked->cv, picked->id);
    const bool remove = m && !m->off;
    m = add_mark(picked->cv, picked->id, skin_pattern(g, picked));
    m->off = remove;
    m->seen = now;
    m->sent = -MARK_RESEND;
    s_picking = false;
  }
}
