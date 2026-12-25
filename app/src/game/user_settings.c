#include "user_settings.h"
#include "backgrounds.h"
#include "ntl_emoji.h"
#include "profile_emoji.h"
#include "../external/mongoose.h" /* mg_random */

#include <stdbool.h>
#include <stddef.h>
#include <math.h>
#include <ctype.h>
#include <string.h>
#include <stdio.h>
#include <stdlib.h>
#include <thermite.h>
#include <unistd.h>

#ifdef ANDROID
#include "../android_path.h"
#define OPEN_SETTINGS_FILE(mode) \
    (android_build_path(_settings_path, sizeof(_settings_path), USER_SETTINGS_FILE), \
     fopen(_settings_path, (mode)))
#else
#define OPEN_SETTINGS_FILE(mode) fopen(USER_SETTINGS_FILE, (mode))
#endif

bool g_ctrl_swap_sides = false;

void user_settings_default(user_settings* usr_settings) {
  usr_settings->ui_font_size = FONT_SIZE_SMALL;
  usr_settings->lb_font_size = FONT_SIZE_REGULAR;
  usr_settings->snake_names_font_size = FONT_SIZE_REGULAR;
  usr_settings->stats_font_size = FONT_SIZE_REGULAR;

  strcpy(usr_settings->version, SETTINGS_VERSION);

  usr_settings->bd_color[0] = 1;
  usr_settings->bd_color[1] = 0.25f;
  usr_settings->bd_color[2] = 0.25f;
  usr_settings->laser_color[0] = 0.5f;
  usr_settings->laser_color[1] = 1;
  usr_settings->laser_color[2] = 0.5f;
  usr_settings->laser_color[3] = 1;
  usr_settings->laser_thickness = 2;
  usr_settings->cursor_size = 48;
  usr_settings->minimap_size = 300;
  usr_settings->minimap_pos_custom = false;
  usr_settings->minimap_rel_x = 0.84f;
  usr_settings->minimap_rel_y = 0.78f;
  usr_settings->zoom_step = 0.1f;
  usr_settings->snake_scores = true;
  usr_settings->restart_rc = false;
  usr_settings->quit_mc = false;
  usr_settings->smooth_zoom = false;
  usr_settings->vsync = true;
  usr_settings->instant_restart = false;
  usr_settings->bot_radius_mult = 20;
  usr_settings->bot_follow_circle_score = 2000;
  usr_settings->ctrl_mode_trackpad = true;
  usr_settings->ctrl_trackpad_direct = false;

  usr_settings->boost_pos_custom = false;
  usr_settings->boost_rel_x      = 0.875f;
  usr_settings->boost_rel_y      = 0.875f;
  usr_settings->boost_rel_size   = 0.125f;
  usr_settings->boost_opacity    = 1.0f;

  usr_settings->joy_pos_custom   = false;
  usr_settings->joy_rel_x        = 0.125f;
  usr_settings->joy_rel_y        = 0.825f;
  usr_settings->joy_rel_size     = 0.175f;
  usr_settings->joy_opacity      = 1.0f;

  usr_settings->zoom_sensitivity    = 1.0f;
  usr_settings->arrow_size          = 1.0f;
  usr_settings->arrow_sensitivity   = 1.0f;
  usr_settings->boost_arrow_anim    = true;
  usr_settings->arrow_invisible     = false;
  usr_settings->bot_vis             = true;
  usr_settings->zslider_rel_x       = 0.968f;
  usr_settings->zslider_rel_y       = 0.500f;
  usr_settings->zslider_rel_h       = 0.280f;
  usr_settings->zslider_opacity     = 1.0f;
  usr_settings->zslider_horizontal  = false;
  usr_settings->zslider_hidden      = false;

  for (int i = 0; i < NUM_STORED_HOTKEYS; i++)
    usr_settings->hk_show_btn[i] = false;
  usr_settings->ctrl_swap_sides    = false;

  usr_settings->ntl_enabled = true;
  usr_settings->ntl_team_id[0] = '\0';
  usr_settings->ntl_auth_key[0] = '\0';

  usr_settings->modes[0].food_flicker = true;
  usr_settings->modes[0].food_float = true;
  usr_settings->modes[0].uniform_food_color = false;
  usr_settings->modes[0].food_type = 0;
  usr_settings->modes[0].food_scale = 1;
  usr_settings->modes[0].food_color[0] = 1;
  usr_settings->modes[0].food_color[1] = 1;
  usr_settings->modes[0].food_color[2] = 1;
  usr_settings->modes[0].boost_type = 0;
  usr_settings->modes[0].qsm = 0.7f; /* finer body; NTL rendering's own spacing is 1.0 */
  usr_settings->modes[0].bg_scale = 599 / 4096.0f;
  usr_settings->modes[0].boost_strength = 1;
  usr_settings->modes[0].show_crosshair = false;
  usr_settings->modes[0].show_boost = true;
  usr_settings->modes[0].show_shadows = true;
  usr_settings->modes[0].show_background = true;
  usr_settings->modes[0].show_accessories = true;
  usr_settings->modes[0].death_effect = true;
  usr_settings->modes[0].player_names_outline = false;
  usr_settings->modes[0].render_mode = 0;
  usr_settings->modes[0].transparent_skin = false;
  usr_settings->modes[0].center_line = false;

  usr_settings->modes[1].food_flicker = false;
  usr_settings->modes[1].food_float = false;
  usr_settings->modes[1].uniform_food_color = true;
  usr_settings->modes[1].food_type = 1;
  usr_settings->modes[1].food_scale = 1;
  usr_settings->modes[1].food_color[0] = 0.7f;
  usr_settings->modes[1].food_color[1] = 0.7f;
  usr_settings->modes[1].food_color[2] = 0.7f;
  usr_settings->modes[1].boost_type = 1;
  usr_settings->modes[1].qsm = 1;
  usr_settings->modes[1].bg_scale = 599 / 4096.0f;
  usr_settings->modes[1].boost_strength = 1;
  usr_settings->modes[1].show_crosshair = true;
  usr_settings->modes[1].show_boost = false;
  usr_settings->modes[1].show_shadows = true;
  usr_settings->modes[1].show_background = false;
  usr_settings->modes[1].show_accessories = false;
  usr_settings->modes[1].death_effect = false;
  usr_settings->modes[1].player_names_outline = true;
  usr_settings->modes[1].render_mode = 1;
  usr_settings->modes[1].transparent_skin = false;
  usr_settings->modes[1].center_line = false;

  usr_settings->hotkeys[HOTKEY_HUD] = (hotkey){GLFW_KEY_H, true, 0, "HUD"};
  usr_settings->hotkeys[HOTKEY_SHOW_NAMES] =
      (hotkey){GLFW_KEY_P, true, 0, "Show names"};
  usr_settings->hotkeys[HOTKEY_BIG_FOOD] =
      (hotkey){GLFW_KEY_F, false, 0, "Big food"};
  usr_settings->hotkeys[HOTKEY_ASSIST] =
      (hotkey){GLFW_KEY_K, false, 0, "Assist"};
  usr_settings->hotkeys[HOTKEY_BOT] =
      (hotkey){GLFW_KEY_T, false, 0, "Bot"};
  usr_settings->hotkeys[HOTKEY_MENU] =
      (hotkey){GLFW_KEY_Z, true, 0, "Hotkey menu"};
  usr_settings->hotkeys[HOTKEY_RESTART] =
      (hotkey){GLFW_KEY_R, false, 1, "Restart"};
  usr_settings->hotkeys[HOTKEY_QUIT] = (hotkey){GLFW_KEY_Q, false, 1, "Quit"};
  usr_settings->hotkey_open_settings =
      (hotkey){GLFW_KEY_O, false, 0, "Open settings"};
  usr_settings->hotkey_eyes_back =
      (hotkey){GLFW_KEY_U, false, 0, "Eyes back"};
  memset(usr_settings->key_editor_reserved, 0,
         sizeof(usr_settings->key_editor_reserved));
  usr_settings->hotkey_key_editor =
      (hotkey){GLFW_KEY_L, false, 0, "Keyboard layout"};
  memset(usr_settings->team_chat_reserved, 0,
         sizeof(usr_settings->team_chat_reserved));
  usr_settings->hotkey_team_chat =
      (hotkey){GLFW_KEY_C, false, 0, "Team chat"};
  memset(usr_settings->game_bg_reserved, 0,
         sizeof(usr_settings->game_bg_reserved));
  usr_settings->game_bg_style = 0;
  memset(usr_settings->lb_fx_reserved, 0, sizeof(usr_settings->lb_fx_reserved));
  {
    lb_text_fx* fxs[3] = {&usr_settings->lb_title_fx, &usr_settings->lb_names_fx,
                          &usr_settings->lb_own_fx};
    /* second colours: cool blue for heading/names, warm gold for your line */
    const float c2[3][4] = {{0.40f, 0.80f, 1.0f, 1.0f},
                            {0.40f, 0.80f, 1.0f, 1.0f},
                            {1.0f, 0.85f, 0.20f, 1.0f}};
    for (int k = 0; k < 3; ++k) {
      fxs[k]->mode = LB_FX_SOLID;
      fxs[k]->outline = LB_OUTLINE_NONE;
      fxs[k]->shadow = false;
      fxs[k]->speed = 1.0f;
      for (int c = 0; c < 4; ++c) fxs[k]->color2[c] = c2[k][c];
      fxs[k]->outline_color[0] = 0.0f;
      fxs[k]->outline_color[1] = 0.0f;
      fxs[k]->outline_color[2] = 0.0f;
      fxs[k]->outline_color[3] = 0.9f;
    }
  }
  usr_settings->lb_names_fx_down = false;
  usr_settings->lb_own_bg_enabled = false;
  usr_settings->lb_own_bg_color[0] = 1.0f;
  usr_settings->lb_own_bg_color[1] = 1.0f;
  usr_settings->lb_own_bg_color[2] = 1.0f;
  usr_settings->lb_own_bg_color[3] = 0.14f;
  memset(usr_settings->hud_theme_reserved, 0,
         sizeof(usr_settings->hud_theme_reserved));
  usr_settings->hud_theme_id = 0;
  for (int c = 0; c < 4; ++c) {
    usr_settings->hud_icon_color[c] = 1.0f;
    usr_settings->hud_value_color[c] = 1.0f;
  }
  usr_settings->hud_team_color[0] = 0.25f;
  usr_settings->hud_team_color[1] = 1.0f;
  usr_settings->hud_team_color[2] = 0.35f;
  usr_settings->hud_team_color[3] = 1.0f;
  usr_settings->lb_anim_enabled = true;
  usr_settings->lb_arrows_enabled = true;
  usr_settings->lb_anim_speed = 1.0f;
  usr_settings->lb_arrow_hold = LB_ARROW_HOLD_DEFAULT;
  memset(usr_settings->lobby_bg_reserved, 0,
         sizeof(usr_settings->lobby_bg_reserved));
  usr_settings->lobby_bg_index = -1;
  usr_settings->lobby_bg_dim = 0.25f;
  memset(usr_settings->lb_style_reserved, 0,
         sizeof(usr_settings->lb_style_reserved));
  usr_settings->center_line_width[0] = CENTER_LINE_WIDTH_DEFAULT;
  usr_settings->center_line_width[1] = CENTER_LINE_WIDTH_DEFAULT;
  usr_settings->lb_title_color[0] = 1.0f;
  usr_settings->lb_title_color[1] = 1.0f;
  usr_settings->lb_title_color[2] = 1.0f;
  usr_settings->lb_title_color[3] = 0.85f;
  usr_settings->lb_names_color[0] = 1.0f;
  usr_settings->lb_names_color[1] = 1.0f;
  usr_settings->lb_names_color[2] = 1.0f;
  usr_settings->lb_names_color[3] = 1.0f;
  usr_settings->lb_own_color[0] = 0.0f;
  usr_settings->lb_own_color[1] = 1.0f;
  usr_settings->lb_own_color[2] = 1.0f;
  usr_settings->lb_own_color[3] = 1.0f;
  usr_settings->lb_names_color_enabled = false;
  usr_settings->lb_own_color_enabled = false;
  memset(usr_settings->lb_title, 0, sizeof(usr_settings->lb_title));

  for (int i = 0; i < MAX_KEY_BTNS; i++) {
    usr_settings->key_btns[i].active   = false;
    usr_settings->key_btns[i].glfw_key = 0;
    usr_settings->key_btns[i].label[0] = '\0';
    usr_settings->key_btns[i].rel_x    = 0.5f;
    usr_settings->key_btns[i].rel_y    = 0.5f;
    usr_settings->key_btns[i].rel_size = 0.08f;
    usr_settings->key_btns[i].opacity  = 0.85f;
  }

  usr_settings->transparent_skin_opacity[0] = 0.80f;
  usr_settings->transparent_skin_opacity[1] = 0.80f;
  usr_settings->minimap_drag_enabled = false;
  usr_settings->fps_limit = 0;
  usr_settings->performance_mode = false;

  usr_settings->ntl_chat_rel_x = 0.012f;
  usr_settings->ntl_chat_rel_y = 0.020f;
  usr_settings->ntl_chat_rel_w = 0.36f;
  usr_settings->ntl_chat_rel_h = 0.44f;
  usr_settings->ntl_players_rel_x = 0.72f;
  usr_settings->ntl_players_rel_y = 0.020f;
  usr_settings->ntl_players_rel_w = 0.265f;
  usr_settings->ntl_players_rel_h = 0.44f;

  usr_settings->ntl_chat_minimized = false;
  usr_settings->ntl_show_teammates = true;
  usr_settings->ntl_marker_labels = true;
  usr_settings->ntl_marker_shape = 0;
  usr_settings->ntl_marker_size = 5.0f;
  usr_settings->ntl_marker_color[0] = 0.05f;
  usr_settings->ntl_marker_color[1] = 1.0f;
  usr_settings->ntl_marker_color[2] = 0.55f;
  usr_settings->ntl_marker_color[3] = 1.0f;
  usr_settings->own_marker_shape = 0;
  usr_settings->own_marker_size = 5.5f;
  usr_settings->own_marker_color[0] = 1.0f;
  usr_settings->own_marker_color[1] = 0.35f;
  usr_settings->own_marker_color[2] = 0.35f;
  usr_settings->own_marker_color[3] = 1.0f;
  usr_settings->ntl_team_profile_count = 0;
  usr_settings->ntl_active_team_profile = -1;
  memset(usr_settings->ntl_team_profiles, 0,
         sizeof usr_settings->ntl_team_profiles);
  usr_settings->ntl_client_id[0] = '\0';
  usr_settings->public_chat_key[0] = '\0';

  usr_settings->public_chat_pos_custom = false;
  usr_settings->public_chat_rel_x = 0.02f;
  usr_settings->public_chat_rel_y = 0.03f;
  usr_settings->public_chat_rel_w = 0.36f;
  usr_settings->public_chat_rel_h = 0.44f;

  usr_settings->hud_layout_edit_mode = false;
  usr_settings->leaderboard_pos_custom = false;
  usr_settings->leaderboard_rel_x = 0.80f;
  usr_settings->leaderboard_rel_y = 0.02f;
  usr_settings->leaderboard_scale = 0.72f;
  usr_settings->teammates_pos_custom = false;
  usr_settings->teammates_rel_x = 0.80f;
  usr_settings->teammates_rel_y = 0.30f;

  memset(usr_settings->key_btn_shape, 0, sizeof(usr_settings->key_btn_shape));
  usr_settings->arrow_style = 0;
  usr_settings->arrow_shape_color[0] = 0.90f;
  usr_settings->arrow_shape_color[1] = 0.16f;
  usr_settings->arrow_shape_color[2] = 0.20f;
  usr_settings->arrow_shape_color[3] = 1.0f;
  memset(usr_settings->teammate_highlight_reserved, 0,
         sizeof usr_settings->teammate_highlight_reserved);
  usr_settings->teammate_highlight[0] = true;
  usr_settings->teammate_highlight[1] = true;
  memset(usr_settings->native_text_box_reserved, 0,
         sizeof usr_settings->native_text_box_reserved);
  usr_settings->native_text_box = false;
  memset(usr_settings->center_line_color_reserved, 0,
         sizeof usr_settings->center_line_color_reserved);
  for (int m = 0; m < 2; ++m) {
    usr_settings->center_line_color[m][0] = 1.0f;
    usr_settings->center_line_color[m][1] = 1.0f;
    usr_settings->center_line_color[m][2] = 1.0f;
    usr_settings->center_line_color_set[m] = false;
  }
  memset(usr_settings->enemy_skin_color_reserved, 0,
         sizeof usr_settings->enemy_skin_color_reserved);
  usr_settings->enemy_skin_color[0] = 1.0f;
  usr_settings->enemy_skin_color[1] = 1.0f;
  usr_settings->enemy_skin_color[2] = 1.0f;
  memset(usr_settings->ntl_ui_reserved, 0, sizeof usr_settings->ntl_ui_reserved);
  usr_settings->ntl_chat_opacity = 0.20f;
  usr_settings->ntl_chat_text_scale = 1.0f;
  usr_settings->ntl_players_text_scale = 1.0f;
  usr_settings->ntl_chat_font = 2; /* NTL_FONT_DEFAULT (Inter) */
  usr_settings->ntl_players_visible = true;
  usr_settings->ntl_players_stats = false;
  usr_settings->ntl_players_pos_custom = false;
  usr_settings->ntl_players_size_custom = false;
  usr_settings->ntl_beep_sos = true;
  usr_settings->ntl_beep_new_player = false;
  usr_settings->ntl_beep_chat = false;
  usr_settings->ntl_sos_send_help = true;
  usr_settings->arrow_sync_with_zoom = true;
  usr_settings->head_dot_color[0] = 1.0f;
  usr_settings->head_dot_color[1] = 1.0f;
  usr_settings->head_dot_color[2] = 1.0f;

  memset(usr_settings->head_dot_reserved, 0,
         sizeof(usr_settings->head_dot_reserved));
  for (int m = 0; m < 2; ++m) {
    usr_settings->head_dot_enabled[m] = false;
    usr_settings->head_dot_size[m] = HEAD_DOT_SIZE_DEFAULT;
    usr_settings->head_dot_colors[m][0] = 1.0f;
    usr_settings->head_dot_colors[m][1] = 1.0f;
    usr_settings->head_dot_colors[m][2] = 1.0f;
  }
  memset(usr_settings->ntl_pulse_reserved, 0,
         sizeof(usr_settings->ntl_pulse_reserved));
  usr_settings->ntl_pulse_enabled = false;
  usr_settings->ntl_pulse_interval = 1.0f;

  memset(usr_settings->saved_names_reserved, 0,
         sizeof(usr_settings->saved_names_reserved));
  usr_settings->saved_name_count = 0;
  memset(usr_settings->saved_names, 0, sizeof(usr_settings->saved_names));

  memset(usr_settings->snakey_rain_ui_reserved, 0,
         sizeof(usr_settings->snakey_rain_ui_reserved));
  usr_settings->snakey_rain_last_mode = 1;
  usr_settings->snakey_rain_last_boost = false;
  usr_settings->snakey_rain_bar_collapsed = false;

  memset(usr_settings->center_ring_reserved, 0,
         sizeof(usr_settings->center_ring_reserved));
  usr_settings->center_ring_reserved[0] = 1;
  usr_settings->center_ring_enabled = true;
  usr_settings->center_ring_radius = 64.0f;
  usr_settings->center_ring_color[0] = 1.0f;
  usr_settings->center_ring_color[1] = 0.0f;
  usr_settings->center_ring_color[2] = 0.0f;
  usr_settings->center_ring_color[3] = 0.35f; /* opacity */
  usr_settings->center_ring_reserved[1] = 1;  /* opacity initialised */
  usr_settings->turn_path_enabled = true;
  usr_settings->turn_path_min_score = 0;
  usr_settings->turn_path_color[0] = 0.4f;
  usr_settings->turn_path_color[1] = 0.85f;
  usr_settings->turn_path_color[2] = 1.0f;
  usr_settings->turn_path_color[3] = 1.0f;
  usr_settings->turn_path_danger_color[0] = 1.0f;
  usr_settings->turn_path_danger_color[1] = 0.27f;
  usr_settings->turn_path_danger_color[2] = 0.0f;
  usr_settings->turn_path_danger_color[3] = 1.0f;
  memset(usr_settings->turn_path_reserved, 0,
         sizeof(usr_settings->turn_path_reserved));
  usr_settings->turn_path_width = 3.0f;

  memset(usr_settings->key_geom_reserved, 0,
         sizeof(usr_settings->key_geom_reserved));
  for (int i = 0; i < MAX_KEY_BTNS; i++) usr_settings->key_btn_wmul[i] = 1.0f;
  usr_settings->zslider_thick = 1.0f;

  usr_settings->profile_emoji_id = 0;

  usr_settings->show_net_graph = true;
  usr_settings->net_graph_pos_custom = false;
  usr_settings->net_graph_rel_x = 0.02f;
  usr_settings->net_graph_rel_y = 0.60f;
  memset(usr_settings->net_graph_reserved, 0,
         sizeof(usr_settings->net_graph_reserved));

  memset(usr_settings->snakey_rain_settings_reserved, 0,
         sizeof(usr_settings->snakey_rain_settings_reserved));
  usr_settings->snakey_rain_enabled = false;
  strcpy(usr_settings->snakey_rain_username, "snakeyuser");
  strcpy(usr_settings->snakey_rain_password, "wormfood");
  usr_settings->food_glow[0] = false;
  usr_settings->food_glow[1] = false;
  usr_settings->snakey_rain_max_bots = 1000;
  strcpy(usr_settings->snakey_rain_bot_name, "SnakeyRain");
  strcpy(usr_settings->snakey_rain_bot_skin,
         "uuuuuuuauuuuuuaauuuuuaaauuuuaaaauuuaaaaauuaaaaaauaaaaaaa"
         "uuaaaaaauuuaaaaauuuuaaaauuuuuaaauuuuuuaa");

  /* Player ID: created lazily on first use (player_id_ensure). */
  memset(usr_settings->player_id_reserved, 0,
         sizeof(usr_settings->player_id_reserved));
  usr_settings->player_id[0] = '\0';
  usr_settings->player_id_force = false;
  snprintf(usr_settings->player_id_servers,
           sizeof usr_settings->player_id_servers, "%s",
           PLAYER_ID_DEFAULT_SERVERS);
}

/* True only on the first start after the 80% default was introduced. The
   marker file makes later manual changes stick. */
static bool take_opacity80_upgrade(void) {
  const char* name = "opacity80.done";
  char path[512];
#ifdef ANDROID
  android_build_path(path, sizeof(path), name);
#else
  snprintf(path, sizeof(path), "%s", name);
#endif
  FILE* f = fopen(path, "rb");
  if (f != NULL) {
    fclose(f);
    return false;
  }
  f = fopen(path, "wb");
  if (f == NULL) return false;
  fclose(f);
  return true;
}

/* Two game windows share user.dat: write a private temp file, then rename it,
   so the other window never reads a half-written one. */
static void store_settings(const user_settings* usr_settings) {
  char path[512], tmp[560];
#ifdef ANDROID
  android_build_path(path, sizeof(path), USER_SETTINGS_FILE);
#else
  snprintf(path, sizeof(path), "%s", USER_SETTINGS_FILE);
#endif
  snprintf(tmp, sizeof(tmp), "%s.%d.tmp", path, (int)getpid());
  FILE* f = fopen(tmp, "wb");
  if (f == NULL) return;
  bool ok = fwrite(usr_settings, sizeof(user_settings), 1, f) == 1;
  ok = fclose(f) == 0 && ok;
  if (!ok || rename(tmp, path) != 0) remove(tmp);
}

void write_default_settings(user_settings* usr_settings) {
  user_settings_default(usr_settings);
  store_settings(usr_settings);
}


void read_user_settings(user_settings* usr_settings) {
  const bool opacity_upgrade = take_opacity80_upgrade();
#ifdef ANDROID
  char _settings_path[512];
#endif
  FILE* f = OPEN_SETTINGS_FILE("rb");

  if (f == NULL) {
    write_default_settings(usr_settings);
    return;
  }

  /* Seed a temporary value with current defaults, then overwrite only the
     bytes that exist in the file. v2.3 files are a strict prefix of v2.4, so
     newly appended options receive safe defaults while all old preferences
     survive the upgrade. */
  user_settings loaded;
  user_settings_default(&loaded);

  if (fseek(f, 0, SEEK_END) != 0) {
    fclose(f);
    write_default_settings(usr_settings);
    return;
  }
  long file_size = ftell(f);
  rewind(f);
  if (file_size <= 0) {
    fclose(f);
    write_default_settings(usr_settings);
    return;
  }

  /* Each appended settings generation reuses space that may have been tail
     padding in the previous layout. Distinguish the known logical prefixes so
     legacy padding never overwrites newer defaults or the persistent NTL ID. */
  size_t v23_prefix = offsetof(user_settings, transparent_skin_opacity);
  size_t v24_prefix = offsetof(user_settings, ntl_chat_minimized);
  size_t v25_prefix = offsetof(user_settings, ntl_client_id);
  size_t v26_prefix = offsetof(user_settings, public_chat_key);
  size_t v27_prefix = offsetof(user_settings, public_chat_pos_custom);
  size_t v28_prefix = offsetof(user_settings, hud_layout_edit_mode);
  size_t v29_prefix = offsetof(user_settings, key_btn_shape);
  size_t v213_prefix = offsetof(user_settings, profile_emoji_id);
  size_t v214_prefix = offsetof(user_settings, show_net_graph);
  size_t v215_prefix = offsetof(user_settings, snakey_rain_settings_reserved);
  size_t v216_prefix = offsetof(user_settings, food_glow_reserved);
  size_t v217_prefix = offsetof(user_settings, food_glow_reserved2);
  size_t v218_prefix = offsetof(user_settings, eyes_back_reserved);
  size_t v219_prefix = offsetof(user_settings, head_dot_reserved);
  size_t v220_prefix = offsetof(user_settings, ntl_pulse_reserved);
  size_t v221_prefix = offsetof(user_settings, saved_names_reserved);
  size_t v222_prefix = offsetof(user_settings, snakey_rain_ui_reserved);
  size_t v223_prefix = offsetof(user_settings, center_ring_reserved);
  size_t v224_prefix = offsetof(user_settings, turn_path_reserved);
  size_t v225_prefix = offsetof(user_settings, key_geom_reserved);
  size_t v226_prefix = offsetof(user_settings, key_editor_reserved);
  size_t v227_prefix = offsetof(user_settings, lobby_bg_reserved);
  size_t v228_prefix = offsetof(user_settings, lb_style_reserved);
  size_t v229_prefix = offsetof(user_settings, team_chat_reserved);
  size_t v230_prefix = offsetof(user_settings, game_bg_reserved);
  size_t v231_prefix = offsetof(user_settings, lb_fx_reserved);
  size_t v232_prefix = offsetof(user_settings, hud_theme_reserved);
  size_t v233_prefix = offsetof(user_settings, player_id_reserved);
  size_t v234_prefix = offsetof(user_settings, arrow_shape_reserved);
  size_t v235_prefix = offsetof(user_settings, teammate_highlight_reserved);
  size_t v236_prefix = offsetof(user_settings, native_text_box_reserved);
  size_t v237_prefix = offsetof(user_settings, center_line_color_reserved);
  size_t v238_prefix = offsetof(user_settings, enemy_skin_color_reserved);
  size_t v239_prefix = offsetof(user_settings, ntl_ui_reserved);
  size_t bytes_to_read;
  if ((size_t)file_size >= sizeof loaded)
    bytes_to_read = sizeof loaded;
  else if ((size_t)file_size >= v239_prefix)
    /* A file saved before the NTL chat opacity / font / players-box options
       existed ends at v239_prefix (it already contains the Enemy skin
       colour). Keep every saved value; the new options keep their
       defaults. */
    bytes_to_read = v239_prefix;
  else if ((size_t)file_size >= v238_prefix)
    /* A file saved before the Enemy skin colour existed ends at v238_prefix.
       Keep every saved value; the colour stays white. */
    bytes_to_read = v238_prefix;
  else if ((size_t)file_size >= v237_prefix)
    /* A file saved before the Center line colour existed ends at
       v237_prefix. Keep every saved value; the colour stays automatic. */
    bytes_to_read = v237_prefix;
  else if ((size_t)file_size >= v236_prefix)
    /* A file saved before the Native text box option existed ends at
       v236_prefix. Keep every saved value; the option keeps its default
       (off). */
    bytes_to_read = v236_prefix;
  else if ((size_t)file_size >= v235_prefix)
    /* A file saved before Teammate highlight existed ends at v235_prefix
       (it already contains the arrow shape colour), possibly followed only by
       compiler tail padding. Keep every saved value; Teammate highlight keeps
       its default (on). */
    bytes_to_read = v235_prefix;
  else if ((size_t)file_size >= v234_prefix)
    /* A file saved before the arrow shape colour existed ends at v234_prefix,
       possibly followed only by compiler tail padding. Keep every saved
       value; the shape colour keeps its default. */
    bytes_to_read = v234_prefix;
  else if ((size_t)file_size >= v233_prefix)
    /* A file saved before the Player ID existed ends at v233_prefix, possibly
       followed only by compiler tail padding. Keep every saved value; the
       Player ID fields keep their defaults. */
    bytes_to_read = v233_prefix;
  else if ((size_t)file_size >= v232_prefix)
    /* A file saved before HUD themes / leaderboard rank animation existed
       ends at v232_prefix, possibly followed only by compiler tail padding.
       Keep every saved value; the new options keep their defaults. */
    bytes_to_read = v232_prefix;
  else if ((size_t)file_size >= v231_prefix)
    /* A file saved before the leaderboard text effects existed ends at
       v231_prefix, possibly followed only by compiler tail padding. Keep every
       saved value; the effects keep their defaults (plain colour). */
    bytes_to_read = v231_prefix;
  else if ((size_t)file_size >= v230_prefix)
    /* A file saved before the in-game background style existed ends at
       v230_prefix, possibly followed only by compiler tail padding. Keep every
       saved value; the style keeps its default (classic). */
    bytes_to_read = v230_prefix;
  else if ((size_t)file_size >= v229_prefix)
    /* A file saved before the Team chat hotkey existed ends at v229_prefix,
       possibly followed only by compiler tail padding. Keep every saved
       value; the new hotkey keeps its default. */
    bytes_to_read = v229_prefix;
  else if ((size_t)file_size >= v228_prefix)
    /* A file saved before the centre line width / leaderboard style options
       existed ends at v228_prefix (it already contains the lobby background),
       possibly followed only by compiler tail padding. Keep every saved
       value; the new options keep their defaults. */
    bytes_to_read = v228_prefix;
  else if ((size_t)file_size >= v227_prefix)
    /* A file saved before the lobby background existed ends at v227_prefix,
       possibly followed only by compiler tail padding. Keep every saved value;
       the new fields keep their defaults. */
    bytes_to_read = v227_prefix;
  else if ((size_t)file_size >= v226_prefix)
    /* A file saved before the Keyboard layout hotkey existed ends at
       v226_prefix, possibly followed only by compiler tail padding. Keep every
       saved value; the new hotkey keeps its default. */
    bytes_to_read = v226_prefix;
  else if ((size_t)file_size >= v225_prefix)
    /* A file saved before the key width / zoom thickness fields existed ends
       at v225_prefix (it already contains the turn path width), possibly
       followed only by compiler tail padding. Keep every saved value; the new
       fields keep their defaults. */
    bytes_to_read = v225_prefix;
  else if ((size_t)file_size >= v224_prefix)
    /* A file saved before the turn path width existed ends at v224_prefix
       (it already contains the ring and turn path colours), possibly
       followed only by compiler tail padding. Keep every saved value; the
       width keeps its default. */
    bytes_to_read = v224_prefix;
  else if ((size_t)file_size >= v223_prefix)
    /* A file saved before the centre ring / turn path existed ends at
       v223_prefix (it already contains the Snakey Rain panel state), possibly
       followed only by compiler tail padding. Keep every saved value; the
       ring and turn path keep their defaults (on, red ring, cyan path). */
    bytes_to_read = v223_prefix;
  else if ((size_t)file_size >= v222_prefix)
    /* A file saved before the Snakey Rain panel state existed ends at
       v222_prefix (it already contains the previous-names list), possibly
       followed only by compiler tail padding. Keep every saved value; the
       last mode / Boost / collapsed state keep their defaults. */
    bytes_to_read = v222_prefix;
  else if ((size_t)file_size >= v221_prefix)
    /* A file saved before the previous-names list existed ends at
       v221_prefix (it already contains the team dot pulse). Keep every saved
       value; the name list starts empty. */
    bytes_to_read = v221_prefix;
  else if ((size_t)file_size >= v220_prefix)
    /* A file saved before the team dot pulse existed ends at v220_prefix
       (it already contains the per-mode head dot). Keep every saved value;
       the pulse keeps its defaults (off, 1 s). */
    bytes_to_read = v220_prefix;
  else if ((size_t)file_size >= v219_prefix)
    /* A file saved before the per-mode head dot existed ends at v219_prefix
       (it already contains the Eyes back hotkey), possibly followed only by
       compiler tail padding. Keep every saved value; the head dot keeps its
       defaults (off, default size) and inherits the saved head dot colour. */
    bytes_to_read = v219_prefix;
  else if ((size_t)file_size >= v218_prefix)
    /* A file saved before the Eyes back hotkey existed ends at v218_prefix
       (it already contains the Open settings hotkey), possibly followed only
       by compiler tail padding. Keep every saved value; the new hotkey keeps
       its default (U, toggle). */
    bytes_to_read = v218_prefix;
  else if ((size_t)file_size >= v217_prefix)
    /* A file saved before the Open settings hotkey existed ends at
       v217_prefix, possibly followed only by compiler tail padding. Keep
       every saved value; the new hotkey keeps its default (O, toggle). */
    bytes_to_read = v217_prefix;
  else if ((size_t)file_size >= v216_prefix)
    /* A file saved before Food glow existed ends at v216_prefix, possibly
       followed only by compiler tail padding. Keep every saved value; Food
       glow keeps its default (off). */
    bytes_to_read = v216_prefix;
  else if ((size_t)file_size >= v215_prefix)
    /* A file saved before Snakey Rain existed ends at v215_prefix (everything
       up to and including net_graph_reserved), possibly followed only by
       compiler tail padding. Preserve every value in it, but keep Snakey Rain
       disabled with default credentials until the player opts in. */
    bytes_to_read = v215_prefix;
  else if ((size_t)file_size >= v214_prefix)
    /* A file saved before the ping/FPS graph fields existed ends at
       v214_prefix (everything up to and including profile_emoji_id),
       possibly followed only by compiler tail padding. Read all of it, but do
       not copy that padding into the graph fields: they keep their
       defaults. */
    bytes_to_read = v214_prefix;
  else if ((size_t)file_size >= v213_prefix)
    /* A file saved before profile_emoji_id existed ends at v213_prefix,
       possibly followed only by compiler tail padding. Do not copy that
       padding into the new field. */
    bytes_to_read = v213_prefix;
  else if ((size_t)file_size >= v29_prefix)
    /* A file saved before the Vlither-ported arrow/head-dot/key-shape
       fields existed ends at v29_prefix, possibly followed only by
       compiler tail padding. Do not copy that padding into the new
       fields. */
    bytes_to_read = v29_prefix;
  else if ((size_t)file_size >= v28_prefix)
    /* A file saved before the HUD layout fields existed ends at
       v28_prefix, possibly followed only by compiler tail padding. Do not
       copy that padding into the new fields. */
    bytes_to_read = v28_prefix;
  else if ((size_t)file_size >= v27_prefix)
    /* A file saved before the chat position/size fields existed ends at
       v27_prefix, possibly followed only by compiler tail padding. Do not
       copy that padding into the new fields. */
    bytes_to_read = v27_prefix;
  else if ((size_t)file_size >= v26_prefix)
    /* A file saved before the public chat key field existed ends at
       v26_prefix, possibly followed only by compiler tail padding. Do not
       copy that padding into the new key field. */
    bytes_to_read = v26_prefix;
  else if ((size_t)file_size >= v25_prefix)
    /* v2.5 ended at v25_prefix, followed only by compiler tail padding. Do not
       copy that padding into the new persistent NTL client ID. */
    bytes_to_read = v25_prefix;
  else if ((size_t)file_size >= v24_prefix)
    /* A complete v2.4 file is larger than v24_prefix only because the struct
       was rounded up to 16-byte alignment. Ignore those final padding bytes. */
    bytes_to_read = v24_prefix;
  else
    bytes_to_read = (size_t)file_size < v23_prefix
                        ? (size_t)file_size
                        : v23_prefix;
  size_t bytes_read = fread(&loaded, 1, bytes_to_read, f);
  fclose(f);
  const bool has_head_dot_fields = bytes_to_read >= v220_prefix;

  if (bytes_read < sizeof loaded.version ||
      strncmp(loaded.version, SETTINGS_VERSION, strlen(SETTINGS_VERSION)) != 0) {
    printf("Settings file outdated, recreating with default settings.\n");
    write_default_settings(usr_settings);
    return;
  }

  /* Validate appended settings in case a truncated or hand-edited file was
     loaded. */
  for (int i = 0; i < 2; ++i) {
    /* Food shader has 8 types (Solid, Rings + 6 shapes); reject garbage. */
    if (loaded.modes[i].food_type < 0 || loaded.modes[i].food_type > 7)
      loaded.modes[i].food_type = (i == 1) ? 1 : 0;
    if (loaded.modes[i].render_mode < 0 ||
        loaded.modes[i].render_mode >= NUM_RENDER_MODES)
      loaded.modes[i].render_mode = (i == 1) ? RENDER_MODE_SOLID : RENDER_MODE_TEXTURE;
    loaded.food_glow[i] = loaded.food_glow[i] ? true : false;
    /* Keep what the player chose: only a corrupt value goes back to the
       default; an out-of-range one is clamped to the nearest allowed value. */
    if (!isfinite(loaded.transparent_skin_opacity[i]))
      loaded.transparent_skin_opacity[i] = 0.80f;
    else if (loaded.transparent_skin_opacity[i] < 0.15f)
      loaded.transparent_skin_opacity[i] = 0.15f;
    else if (loaded.transparent_skin_opacity[i] > 0.85f)
      loaded.transparent_skin_opacity[i] = 0.85f;
  }
  /* The centre ring is always on; center_ring_enabled and
     turn_path_min_score are kept only so the settings file layout does not
     change. */
  loaded.center_ring_enabled = true;
  loaded.turn_path_enabled = loaded.turn_path_enabled ? true : false;
  loaded.turn_path_min_score = 0;
  if (!(loaded.center_ring_radius >= 8.0f && loaded.center_ring_radius <= 2000.0f))
    loaded.center_ring_radius = 64.0f;
  /* center_ring_reserved[0] is a "colours initialised" marker. A file that
     was saved before the colours were ever set holds zeros there (black), so
     restore the defaults once. Alpha is not user-editable. */
  if (!loaded.center_ring_reserved[0]) {
    user_settings d;
    user_settings_default(&d);
    memcpy(loaded.center_ring_color, d.center_ring_color,
           sizeof loaded.center_ring_color);
    memcpy(loaded.turn_path_color, d.turn_path_color,
           sizeof loaded.turn_path_color);
    memcpy(loaded.turn_path_danger_color, d.turn_path_danger_color,
           sizeof loaded.turn_path_danger_color);
    loaded.center_ring_reserved[0] = 1;
  }
  /* The ring's opacity is fixed (see draw_center_ring); keep the stored
     alpha at that value. */
  loaded.center_ring_color[3] = 0.35f;
  if (!isfinite(loaded.turn_path_width) || loaded.turn_path_width < 1.0f ||
      loaded.turn_path_width > 12.0f)
    loaded.turn_path_width = 3.0f;
  {
    float* cols[3] = {loaded.center_ring_color, loaded.turn_path_color,
                      loaded.turn_path_danger_color};
    for (int k = 0; k < 3; ++k)
      for (int c = 0; c < 3; ++c)
        if (!isfinite(cols[k][c]) || cols[k][c] < 0.0f || cols[k][c] > 1.0f)
          cols[k][c] = 1.0f;
  }
  loaded.net_graph_reserved[0] = loaded.net_graph_reserved[0] ? 1 : 0;
  if (loaded.turn_path_reserved[1] > 4) loaded.turn_path_reserved[1] = 0;
  if (loaded.turn_path_reserved[2] != 0 &&
      (loaded.turn_path_reserved[2] < 2 || loaded.turn_path_reserved[2] > 40))
    loaded.turn_path_reserved[2] = 0;
  loaded.turn_path_reserved[0] = loaded.turn_path_reserved[0] == 1 ? 1 : 0;
  loaded.turn_path_reserved[3] = loaded.turn_path_reserved[3] == 1 ? 1 : 0;
  if (loaded.net_graph_reserved[1] > 101) loaded.net_graph_reserved[1] = 0;
  if (loaded.net_graph_reserved[7] != 0 &&
      (loaded.net_graph_reserved[7] < 50 || loaded.net_graph_reserved[7] > 200))
    loaded.net_graph_reserved[7] = 0;
  if (loaded.net_graph_reserved[3] != 0 &&
      (loaded.net_graph_reserved[3] < 10 || loaded.net_graph_reserved[3] > 100))
    loaded.net_graph_reserved[3] = 0;
  if (loaded.fps_limit != 0 && loaded.fps_limit != 60 &&
      loaded.fps_limit != 90 && loaded.fps_limit != 120 &&
      loaded.fps_limit != 144)
    loaded.fps_limit = 0;

  const float ntl_defaults[8] = {
      0.012f, 0.020f, 0.36f, 0.44f,
      0.72f, 0.020f, 0.265f, 0.44f};
  float* ntl_values = &loaded.ntl_chat_rel_x;
  for (int i = 0; i < 8; ++i) {
    bool is_size = (i == 2 || i == 3 || i == 6 || i == 7);
    float min_value = is_size ? 0.10f : -0.25f;
    float max_value = is_size ? 1.00f : 1.25f;
    if (!isfinite(ntl_values[i]) || ntl_values[i] < min_value ||
        ntl_values[i] > max_value)
      ntl_values[i] = ntl_defaults[i];
  }
  if (!NTL_SHAPE_VALID(loaded.ntl_marker_shape))
    loaded.ntl_marker_shape = 0;
  if (!NTL_SHAPE_VALID(loaded.own_marker_shape))
    loaded.own_marker_shape = 0;
  loaded.ntl_pulse_enabled = loaded.ntl_pulse_enabled ? true : false;
  if (!isfinite(loaded.ntl_pulse_interval) || loaded.ntl_pulse_interval < 0.3f ||
      loaded.ntl_pulse_interval > 3.0f)
    loaded.ntl_pulse_interval = 1.0f;
  if (!isfinite(loaded.ntl_marker_size) || loaded.ntl_marker_size < 2.0f ||
      loaded.ntl_marker_size > 14.0f)
    loaded.ntl_marker_size = 5.0f;
  if (!isfinite(loaded.own_marker_size) || loaded.own_marker_size < 2.0f ||
      loaded.own_marker_size > 14.0f)
    loaded.own_marker_size = 5.5f;
  for (int c = 0; c < 4; ++c) {
    if (!isfinite(loaded.ntl_marker_color[c]) ||
        loaded.ntl_marker_color[c] < 0.0f || loaded.ntl_marker_color[c] > 1.0f)
      loaded.ntl_marker_color[c] =
          (const float[]){0.05f, 1.0f, 0.55f, 1.0f}[c];
    if (!isfinite(loaded.own_marker_color[c]) ||
        loaded.own_marker_color[c] < 0.0f || loaded.own_marker_color[c] > 1.0f)
      loaded.own_marker_color[c] =
          (const float[]){1.0f, 0.35f, 0.35f, 1.0f}[c];
  }
  if (loaded.ntl_team_profile_count < 0 ||
      loaded.ntl_team_profile_count > MAX_NTL_TEAM_PROFILES)
    loaded.ntl_team_profile_count = 0;
  if (loaded.ntl_active_team_profile < -1 ||
      loaded.ntl_active_team_profile >= loaded.ntl_team_profile_count)
    loaded.ntl_active_team_profile = -1;
  for (int i = 0; i < loaded.ntl_team_profile_count; ++i) {
    loaded.ntl_team_profiles[i].name[MAX_NTL_TEAM_NAME] = 0;
    loaded.ntl_team_profiles[i].team_id[95] = 0;
    loaded.ntl_team_profiles[i].auth_key[95] = 0;
    if (!loaded.ntl_team_profiles[i].name[0]) {
      if (loaded.ntl_active_team_profile == i)
        loaded.ntl_active_team_profile = -1;
      else if (loaded.ntl_active_team_profile > i)
        --loaded.ntl_active_team_profile;
      for (int j = i + 1; j < loaded.ntl_team_profile_count; ++j)
        loaded.ntl_team_profiles[j - 1] = loaded.ntl_team_profiles[j];
      --loaded.ntl_team_profile_count;
      --i;
    }
  }
  loaded.ntl_client_id[8] = 0;
  bool valid_ntl_client_id = strlen(loaded.ntl_client_id) == 8;
  for (int i = 0; valid_ntl_client_id && i < 8; ++i) {
    char c = loaded.ntl_client_id[i];
    valid_ntl_client_id =
        (c >= '0' && c <= '9') || (c >= 'a' && c <= 'f');
  }
  if (!valid_ntl_client_id) loaded.ntl_client_id[0] = 0;

  /* Player ID: a damaged ID is dropped (a new one is made on next use); the
     server list is force-terminated and must parse, else back to defaults. */
  loaded.player_id[PLAYER_ID_LEN] = 0;
  if (!player_id_is_valid(loaded.player_id)) loaded.player_id[0] = 0;
  loaded.player_id_force = loaded.player_id_force ? true : false;
  loaded.player_id_servers[PLAYER_ID_SERVERS_MAX - 1] = 0;
  if (player_id_servers_check(loaded.player_id_servers) != 0)
    snprintf(loaded.player_id_servers, sizeof loaded.player_id_servers, "%s",
             PLAYER_ID_DEFAULT_SERVERS);

  if (!isfinite(loaded.public_chat_rel_x) || loaded.public_chat_rel_x < -0.25f ||
      loaded.public_chat_rel_x > 1.25f)
    loaded.public_chat_rel_x = 0.02f;
  if (!isfinite(loaded.public_chat_rel_y) || loaded.public_chat_rel_y < -0.25f ||
      loaded.public_chat_rel_y > 1.25f)
    loaded.public_chat_rel_y = 0.03f;
  if (!isfinite(loaded.public_chat_rel_w) || loaded.public_chat_rel_w < 0.10f ||
      loaded.public_chat_rel_w > 1.00f)
    loaded.public_chat_rel_w = 0.36f;
  if (!isfinite(loaded.public_chat_rel_h) || loaded.public_chat_rel_h < 0.10f ||
      loaded.public_chat_rel_h > 1.00f)
    loaded.public_chat_rel_h = 0.44f;

  if (!isfinite(loaded.leaderboard_rel_x) || loaded.leaderboard_rel_x < -0.25f ||
      loaded.leaderboard_rel_x > 1.25f)
    loaded.leaderboard_rel_x = 0.80f;
  if (!isfinite(loaded.leaderboard_rel_y) || loaded.leaderboard_rel_y < -0.25f ||
      loaded.leaderboard_rel_y > 1.25f)
    loaded.leaderboard_rel_y = 0.02f;
  if (!isfinite(loaded.leaderboard_scale) || loaded.leaderboard_scale < 0.40f ||
      loaded.leaderboard_scale > 1.50f)
    loaded.leaderboard_scale = 0.72f;
  if (!isfinite(loaded.teammates_rel_x) || loaded.teammates_rel_x < -0.25f ||
      loaded.teammates_rel_x > 1.25f)
    loaded.teammates_rel_x = 0.80f;
  if (!isfinite(loaded.teammates_rel_y) || loaded.teammates_rel_y < -0.25f ||
      loaded.teammates_rel_y > 1.25f)
    loaded.teammates_rel_y = 0.30f;

  /* Never reopen mid-adjustment -- this is a live editing session
     (auto-play + auto-restart get force-enabled while it's on), not
     a preference, so a stale saved "true" (e.g. from a crash while
     editing) must not silently re-trigger it on next launch. */
  loaded.hud_layout_edit_mode = false;

  /* NTL team chat is back. Older builds forced this off on every load (and
     then saved that), so switch it on again; it connects only when a Team ID
     and Auth key are filled in. */
  loaded.ntl_enabled = true;

  if (loaded.arrow_style < 0 || loaded.arrow_style >= ARROW_STYLE_TOTAL)
    loaded.arrow_style = 0;
  for (int c = 0; c < 4; ++c) {
    if (!isfinite(loaded.arrow_shape_color[c]) || loaded.arrow_shape_color[c] < 0.0f ||
        loaded.arrow_shape_color[c] > 1.0f)
      loaded.arrow_shape_color[c] = (c == 0) ? 0.90f : (c == 1) ? 0.16f : (c == 2) ? 0.20f : 1.0f;
  }
  /* Normalise the bools so a damaged file can't leave them in a state that
     is neither true nor false. */
  for (int m = 0; m < 2; ++m)
    loaded.teammate_highlight[m] = loaded.teammate_highlight[m] ? true : false;
  loaded.native_text_box = loaded.native_text_box ? true : false;
  for (int m = 0; m < 2; ++m) {
    loaded.center_line_color_set[m] = loaded.center_line_color_set[m] ? true : false;
    for (int c = 0; c < 3; ++c) {
      float v = loaded.center_line_color[m][c];
      if (!isfinite(v) || v < 0.0f || v > 1.0f)
        loaded.center_line_color[m][c] = 1.0f;
    }
  }
  if (!isfinite(loaded.ntl_chat_opacity) || loaded.ntl_chat_opacity < 0.0f ||
      loaded.ntl_chat_opacity > 1.0f)
    loaded.ntl_chat_opacity = 0.20f;
  if (!isfinite(loaded.ntl_chat_text_scale) || loaded.ntl_chat_text_scale < 0.5f ||
      loaded.ntl_chat_text_scale > 2.0f)
    loaded.ntl_chat_text_scale = 1.0f;
  if (!isfinite(loaded.ntl_players_text_scale) ||
      loaded.ntl_players_text_scale < 0.5f || loaded.ntl_players_text_scale > 2.0f)
    loaded.ntl_players_text_scale = 1.0f;
  if (loaded.ntl_chat_font < 0 || loaded.ntl_chat_font >= 7)
    loaded.ntl_chat_font = 2;
  loaded.ntl_players_visible = loaded.ntl_players_visible ? true : false;
  loaded.ntl_players_stats = loaded.ntl_players_stats ? true : false;
  loaded.ntl_players_pos_custom = loaded.ntl_players_pos_custom ? true : false;
  loaded.ntl_players_size_custom = loaded.ntl_players_size_custom ? true : false;
  loaded.ntl_beep_sos = loaded.ntl_beep_sos ? true : false;
  loaded.ntl_beep_new_player = loaded.ntl_beep_new_player ? true : false;
  loaded.ntl_beep_chat = loaded.ntl_beep_chat ? true : false;
  loaded.ntl_sos_send_help = loaded.ntl_sos_send_help ? true : false;
  for (int c = 0; c < 3; ++c) {
    float v = loaded.enemy_skin_color[c];
    if (!isfinite(v) || v < 0.0f || v > 1.0f)
      loaded.enemy_skin_color[c] = 1.0f;
  }
  for (int c = 0; c < 3; ++c) {
    if (!isfinite(loaded.head_dot_color[c]) || loaded.head_dot_color[c] < 0.0f ||
        loaded.head_dot_color[c] > 1.0f)
      loaded.head_dot_color[c] = 1.0f;
  }
  /* Files from before v2.19 only had one shared head dot colour; carry it
     over to both modes so an existing colour choice is not lost. */
  if (!has_head_dot_fields) {
    for (int m = 0; m < 2; ++m)
      for (int c = 0; c < 3; ++c)
        loaded.head_dot_colors[m][c] = loaded.head_dot_color[c];
  }
  for (int m = 0; m < 2; ++m) {
    loaded.head_dot_enabled[m] = loaded.head_dot_enabled[m] ? true : false;
    if (!isfinite(loaded.head_dot_size[m]) ||
        loaded.head_dot_size[m] < HEAD_DOT_SIZE_MIN ||
        loaded.head_dot_size[m] > HEAD_DOT_SIZE_MAX)
      loaded.head_dot_size[m] = HEAD_DOT_SIZE_DEFAULT;
    for (int c = 0; c < 3; ++c) {
      if (!isfinite(loaded.head_dot_colors[m][c]) ||
          loaded.head_dot_colors[m][c] < 0.0f ||
          loaded.head_dot_colors[m][c] > 1.0f)
        loaded.head_dot_colors[m][c] = 1.0f;
    }
  }
  /* Previous nicknames: clamp the count, force termination, drop empties. */
  if (loaded.saved_name_count < 0 || loaded.saved_name_count > MAX_SAVED_NAMES)
    loaded.saved_name_count = 0;
  for (int i = 0; i < loaded.saved_name_count; ++i) {
    loaded.saved_names[i][MAX_NICKNAME_LEN] = 0;
    if (!loaded.saved_names[i][0]) {
      for (int j = i + 1; j < loaded.saved_name_count; ++j)
        memcpy(loaded.saved_names[j - 1], loaded.saved_names[j],
               sizeof loaded.saved_names[j]);
      --loaded.saved_name_count;
      --i;
    }
  }
  for (int i = 0; i < MAX_KEY_BTNS; ++i) {
    if (loaded.key_btn_shape[i] > 1) loaded.key_btn_shape[i] = 0;
    if (!isfinite(loaded.key_btn_wmul[i]) || loaded.key_btn_wmul[i] < 0.1f ||
        loaded.key_btn_wmul[i] > 10.0f)
      loaded.key_btn_wmul[i] = 1.0f;
  }
  /* One-time migration (key_geom_reserved[0] == 0): key width used to follow
     the key size. It is now independent, taken from a fixed 0.06 reference
     times key_btn_wmul, so fold each key's old size into its width to keep
     every existing key looking exactly as it did. */
  if (!loaded.key_geom_reserved[0]) {
    for (int i = 0; i < MAX_KEY_BTNS; ++i) {
      if (!loaded.key_btns[i].active || !isfinite(loaded.key_btns[i].rel_size))
        continue;
      loaded.key_btn_wmul[i] *= loaded.key_btns[i].rel_size / 0.060f;
    }
    loaded.key_geom_reserved[0] = 1;
  }
  for (int i = 0; i < MAX_KEY_BTNS; ++i) {
    if (loaded.key_btn_wmul[i] < 0.5f) loaded.key_btn_wmul[i] = 0.5f;
    if (loaded.key_btn_wmul[i] > 3.0f) loaded.key_btn_wmul[i] = 3.0f;
  }
  if (!isfinite(loaded.zslider_thick) || loaded.zslider_thick < 0.5f ||
      loaded.zslider_thick > 3.0f)
    loaded.zslider_thick = 1.0f;
  if (!profile_emoji_valid(loaded.profile_emoji_id))
    loaded.profile_emoji_id = 0;
  if (!isfinite(loaded.net_graph_rel_x) || loaded.net_graph_rel_x < -0.25f ||
      loaded.net_graph_rel_x > 1.25f)
    loaded.net_graph_rel_x = 0.02f;
  if (!isfinite(loaded.net_graph_rel_y) || loaded.net_graph_rel_y < -0.25f ||
      loaded.net_graph_rel_y > 1.25f)
    loaded.net_graph_rel_y = 0.60f;

  /* Snakey Rain panel state: only the modes the control bar can select are
     valid (1-5, 8-11, 13, 14). */
  {
    int lm = loaded.snakey_rain_last_mode;
    bool lm_ok = (lm >= 1 && lm <= 5) || (lm >= 8 && lm <= 11) ||
                 lm == 13 || lm == 14;
    if (!lm_ok) loaded.snakey_rain_last_mode = 1;
    loaded.snakey_rain_last_boost = !!loaded.snakey_rain_last_boost;
    loaded.snakey_rain_bar_collapsed = !!loaded.snakey_rain_bar_collapsed;
  }

  loaded.snakey_rain_enabled = !!loaded.snakey_rain_enabled;
  loaded.snakey_rain_username[sizeof loaded.snakey_rain_username - 1] = 0;
  loaded.snakey_rain_password[sizeof loaded.snakey_rain_password - 1] = 0;
  if (!loaded.snakey_rain_username[0])
    strcpy(loaded.snakey_rain_username, "snakeyuser");
  if (!loaded.snakey_rain_password[0])
    strcpy(loaded.snakey_rain_password, "wormfood");
  if (loaded.snakey_rain_max_bots < 1 || loaded.snakey_rain_max_bots > 1000)
    loaded.snakey_rain_max_bots = 1000;
  loaded.snakey_rain_bot_name[sizeof loaded.snakey_rain_bot_name - 1] = 0;
  loaded.snakey_rain_bot_skin[sizeof loaded.snakey_rain_bot_skin - 1] = 0;
  if (!loaded.snakey_rain_bot_name[0])
    strcpy(loaded.snakey_rain_bot_name, "SnakeyRain");
  if (!loaded.snakey_rain_bot_skin[0])
    strcpy(loaded.snakey_rain_bot_skin,
           "uuuuuuuauuuuuuaauuuuuaaauuuuaaaauuuaaaaauuaaaaaauaaaaaaa"
         "uuaaaaaauuuaaaaauuuuaaaauuuuuaaauuuuuuaa");

  {
    hotkey* os = &loaded.hotkey_open_settings;
    bool ok = (os->key >= 48 && os->key < 58) || (os->key >= 65 && os->key < 91);
    if (!ok || os->key == GLFW_KEY_M || os->key == GLFW_KEY_N)
      os->key = GLFW_KEY_O;
    if (os->mode < 0 || os->mode > 1) os->mode = 0;
    os->active = false;
    strcpy(os->description, "Open settings");
  }

  {
    /* Eyes back: same key rules as the other hotkeys (0-9 / A-Z, never M/N,
       which zoom). If the saved/default key is already taken by another
       hotkey (e.g. an older file where the player had mapped U), fall back to
       the first free letter so two hotkeys never share a key. */
    hotkey* eb = &loaded.hotkey_eyes_back;
    bool ok = (eb->key >= 48 && eb->key < 58) || (eb->key >= 65 && eb->key < 91);
    if (!ok || eb->key == GLFW_KEY_M || eb->key == GLFW_KEY_N)
      eb->key = GLFW_KEY_U;
    for (int tries = 0; tries < 36; ++tries) {
      bool taken = false;
      for (int d = 0; d < HOTKEY_EYES_BACK; ++d)
        if (usr_hotkey(&loaded, d)->key == eb->key) taken = true;
      if (!taken && eb->key != GLFW_KEY_M && eb->key != GLFW_KEY_N) break;
      eb->key = (eb->key >= 65 && eb->key < 90) ? eb->key + 1 : 65;
    }
    if (eb->mode < 0 || eb->mode > 1) eb->mode = 0;
    eb->active = false;
    strcpy(eb->description, "Eyes back");
  }

  {
    /* Keyboard layout: same key rules and de-duplication as Eyes back. */
    hotkey* ke = &loaded.hotkey_key_editor;
    bool ok = (ke->key >= 48 && ke->key < 58) || (ke->key >= 65 && ke->key < 91);
    if (!ok || ke->key == GLFW_KEY_M || ke->key == GLFW_KEY_N)
      ke->key = GLFW_KEY_L;
    for (int tries = 0; tries < 36; ++tries) {
      bool taken = false;
      for (int d = 0; d < HOTKEY_KEY_EDITOR; ++d)
        if (usr_hotkey(&loaded, d)->key == ke->key) taken = true;
      if (!taken && ke->key != GLFW_KEY_M && ke->key != GLFW_KEY_N) break;
      ke->key = (ke->key >= 65 && ke->key < 90) ? ke->key + 1 : 65;
    }
    if (ke->mode < 0 || ke->mode > 1) ke->mode = 0;
    ke->active = false;
    strcpy(ke->description, "Keyboard layout");
  }

  {
    /* Team chat: same key rules and de-duplication as Keyboard layout. */
    hotkey* tc = &loaded.hotkey_team_chat;
    bool ok = (tc->key >= 48 && tc->key < 58) || (tc->key >= 65 && tc->key < 91);
    if (!ok || tc->key == GLFW_KEY_M || tc->key == GLFW_KEY_N)
      tc->key = GLFW_KEY_C;
    for (int tries = 0; tries < 36; ++tries) {
      bool taken = false;
      for (int d = 0; d < HOTKEY_TEAM_CHAT; ++d)
        if (usr_hotkey(&loaded, d)->key == tc->key) taken = true;
      if (!taken && tc->key != GLFW_KEY_M && tc->key != GLFW_KEY_N) break;
      tc->key = (tc->key >= 65 && tc->key < 90) ? tc->key + 1 : 65;
    }
    if (tc->mode < 0 || tc->mode > 1) tc->mode = 0;
    tc->active = false;
    strcpy(tc->description, "Team chat");
  }

  if (!(loaded.lobby_bg_index == -1 ||
        (loaded.lobby_bg_index >= 0 &&
         loaded.lobby_bg_index < LOBBY_BG_PRESET_COUNT) ||
        loaded.lobby_bg_index == LOBBY_BG_CUSTOM))
    loaded.lobby_bg_index = -1;
  loaded.game_bg_style = background_clamp(loaded.game_bg_style);
  if (!(loaded.lobby_bg_dim >= 0.0f && loaded.lobby_bg_dim <= 0.85f))
    loaded.lobby_bg_dim = 0.25f;

  for (int m = 0; m < 2; ++m) {
    if (!isfinite(loaded.center_line_width[m]))
      loaded.center_line_width[m] = CENTER_LINE_WIDTH_DEFAULT;
    else if (loaded.center_line_width[m] < CENTER_LINE_WIDTH_MIN)
      loaded.center_line_width[m] = CENTER_LINE_WIDTH_MIN;
    else if (loaded.center_line_width[m] > CENTER_LINE_WIDTH_MAX)
      loaded.center_line_width[m] = CENTER_LINE_WIDTH_MAX;
  }
  {
    float* lb_cols[3] = {loaded.lb_title_color, loaded.lb_names_color,
                         loaded.lb_own_color};
    for (int k = 0; k < 3; ++k)
      for (int c = 0; c < 4; ++c)
        if (!isfinite(lb_cols[k][c]) || lb_cols[k][c] < 0.0f ||
            lb_cols[k][c] > 1.0f)
          lb_cols[k][c] = 1.0f;
  }
  loaded.lb_names_color_enabled = loaded.lb_names_color_enabled ? true : false;
  loaded.lb_own_color_enabled = loaded.lb_own_color_enabled ? true : false;
  loaded.lb_title[sizeof loaded.lb_title - 1] = 0;
  {
    lb_text_fx* fxs[3] = {&loaded.lb_title_fx, &loaded.lb_names_fx,
                          &loaded.lb_own_fx};
    for (int k = 0; k < 3; ++k) {
      lb_text_fx* fx = fxs[k];
      if (fx->mode < 0 || fx->mode >= LB_FX_COUNT) fx->mode = LB_FX_SOLID;
      if (fx->outline < 0 || fx->outline >= LB_OUTLINE_COUNT)
        fx->outline = LB_OUTLINE_NONE;
      fx->shadow = fx->shadow ? true : false;
      if (!isfinite(fx->speed)) fx->speed = 1.0f;
      if (fx->speed < LB_FX_SPEED_MIN) fx->speed = LB_FX_SPEED_MIN;
      if (fx->speed > LB_FX_SPEED_MAX) fx->speed = LB_FX_SPEED_MAX;
      for (int c = 0; c < 4; ++c) {
        if (!isfinite(fx->color2[c]) || fx->color2[c] < 0.0f ||
            fx->color2[c] > 1.0f)
          fx->color2[c] = 1.0f;
        if (!isfinite(fx->outline_color[c]) || fx->outline_color[c] < 0.0f ||
            fx->outline_color[c] > 1.0f)
          fx->outline_color[c] = (c == 3) ? 0.9f : 0.0f;
      }
    }
    loaded.lb_names_fx_down = loaded.lb_names_fx_down ? true : false;
    loaded.lb_own_bg_enabled = loaded.lb_own_bg_enabled ? true : false;
    for (int c = 0; c < 4; ++c)
      if (!isfinite(loaded.lb_own_bg_color[c]) || loaded.lb_own_bg_color[c] < 0.0f ||
          loaded.lb_own_bg_color[c] > 1.0f)
        loaded.lb_own_bg_color[c] = (c == 3) ? 0.14f : 1.0f;
  }

  /* v2.32: HUD theme + leaderboard animation options. */
  if (loaded.hud_theme_id < 0 || loaded.hud_theme_id >= HUD_THEME_COUNT)
    loaded.hud_theme_id = 0;
  {
    float* hc[3] = {loaded.hud_icon_color, loaded.hud_value_color,
                    loaded.hud_team_color};
    for (int k = 0; k < 3; ++k)
      for (int c = 0; c < 4; ++c)
        if (!isfinite(hc[k][c]) || hc[k][c] < 0.0f || hc[k][c] > 1.0f)
          hc[k][c] = 1.0f;
  }
  loaded.lb_anim_enabled = loaded.lb_anim_enabled ? true : false;
  loaded.lb_arrows_enabled = loaded.lb_arrows_enabled ? true : false;
  if (!isfinite(loaded.lb_anim_speed)) loaded.lb_anim_speed = 1.0f;
  if (loaded.lb_anim_speed < LB_ANIM_SPEED_MIN)
    loaded.lb_anim_speed = LB_ANIM_SPEED_MIN;
  if (loaded.lb_anim_speed > LB_ANIM_SPEED_MAX)
    loaded.lb_anim_speed = LB_ANIM_SPEED_MAX;
  if (!isfinite(loaded.lb_arrow_hold)) loaded.lb_arrow_hold = LB_ARROW_HOLD_DEFAULT;
  if (loaded.lb_arrow_hold < LB_ARROW_HOLD_MIN)
    loaded.lb_arrow_hold = LB_ARROW_HOLD_MIN;
  if (loaded.lb_arrow_hold > LB_ARROW_HOLD_MAX)
    loaded.lb_arrow_hold = LB_ARROW_HOLD_MAX;

  if (opacity_upgrade) {
    loaded.transparent_skin_opacity[0] = 0.80f;
    loaded.transparent_skin_opacity[1] = 0.80f;
  }

  *usr_settings = loaded;
}

/* ---- HUD theme presets ---------------------------------------------------
 * Each preset is a small palette (accent A, accent B, text colour) plus which
 * leaderboard text effect to use. hud_theme_apply() turns it into the same
 * settings the player can edit by hand afterwards, so a preset is only a
 * starting point. Index 0 = Default restores the original look. */
typedef struct hud_theme_def {
  const char* name;
  float a[3], b[3], text[3];
  int title_fx, names_fx, own_fx;
  int outline;
  bool shadow;
  float own_bg; /* alpha of the highlight bar behind your own line, 0 = off */
} hud_theme_def;

static const hud_theme_def kHudThemes[HUD_THEME_COUNT] = {
    {"Default (original)", {0}, {0}, {0}, 0, 0, 0, 0, false, 0.0f},
    {"Neon", {0.10f, 1.00f, 0.85f}, {1.00f, 0.20f, 0.80f}, {0.90f, 1.00f, 1.00f},
     LB_FX_GRADIENT, LB_FX_SOLID, LB_FX_WAVE, LB_OUTLINE_THIN, false, 0.16f},
    {"Ice", {0.55f, 0.85f, 1.00f}, {0.85f, 0.95f, 1.00f}, {0.85f, 0.93f, 1.00f},
     LB_FX_GRADIENT, LB_FX_SOLID, LB_FX_SOLID, LB_OUTLINE_NONE, true, 0.14f},
    {"Fire", {1.00f, 0.55f, 0.10f}, {1.00f, 0.15f, 0.10f}, {1.00f, 0.90f, 0.75f},
     LB_FX_GRADIENT, LB_FX_GRADIENT, LB_FX_PULSE, LB_OUTLINE_THIN, false, 0.16f},
    {"Forest", {0.45f, 1.00f, 0.50f}, {0.95f, 0.90f, 0.40f}, {0.88f, 1.00f, 0.88f},
     LB_FX_GRADIENT, LB_FX_SOLID, LB_FX_SOLID, LB_OUTLINE_NONE, true, 0.14f},
    {"Royal", {0.75f, 0.55f, 1.00f}, {1.00f, 0.85f, 0.30f}, {0.93f, 0.90f, 1.00f},
     LB_FX_GRADIENT, LB_FX_GRADIENT, LB_FX_WAVE, LB_OUTLINE_NONE, true, 0.16f},
    {"Rainbow", {1.00f, 1.00f, 1.00f}, {1.00f, 1.00f, 1.00f}, {1.00f, 1.00f, 1.00f},
     LB_FX_RAINBOW_ANIM, LB_FX_RAINBOW, LB_FX_RAINBOW_ANIM, LB_OUTLINE_THIN,
     false, 0.12f},
    {"Mono", {1.00f, 1.00f, 1.00f}, {0.70f, 0.70f, 0.70f}, {0.85f, 0.85f, 0.85f},
     LB_FX_SOLID, LB_FX_SOLID, LB_FX_SOLID, LB_OUTLINE_NONE, true, 0.18f},
};

const char* hud_theme_name(int idx) {
  if (idx < 0 || idx >= HUD_THEME_COUNT) idx = 0;
  return kHudThemes[idx].name;
}

void hud_theme_apply(user_settings* s, int idx) {
  if (idx < 0 || idx >= HUD_THEME_COUNT) idx = 0;

  if (idx == 0) {
    /* Restore the original look from the built-in defaults. */
    user_settings d;
    user_settings_default(&d);
    memcpy(s->lb_title_color, d.lb_title_color, sizeof s->lb_title_color);
    memcpy(s->lb_names_color, d.lb_names_color, sizeof s->lb_names_color);
    memcpy(s->lb_own_color, d.lb_own_color, sizeof s->lb_own_color);
    s->lb_names_color_enabled = d.lb_names_color_enabled;
    s->lb_own_color_enabled = d.lb_own_color_enabled;
    s->lb_title_fx = d.lb_title_fx;
    s->lb_names_fx = d.lb_names_fx;
    s->lb_own_fx = d.lb_own_fx;
    s->lb_names_fx_down = d.lb_names_fx_down;
    s->lb_own_bg_enabled = d.lb_own_bg_enabled;
    memcpy(s->lb_own_bg_color, d.lb_own_bg_color, sizeof s->lb_own_bg_color);
    memcpy(s->hud_icon_color, d.hud_icon_color, sizeof s->hud_icon_color);
    memcpy(s->hud_value_color, d.hud_value_color, sizeof s->hud_value_color);
    memcpy(s->hud_team_color, d.hud_team_color, sizeof s->hud_team_color);
    memcpy(s->center_ring_color, d.center_ring_color,
           sizeof s->center_ring_color);
    memcpy(s->turn_path_color, d.turn_path_color, sizeof s->turn_path_color);
    s->hud_theme_id = 0;
    return;
  }

  const hud_theme_def* t = &kHudThemes[idx];
  lb_text_fx* fxs[3] = {&s->lb_title_fx, &s->lb_names_fx, &s->lb_own_fx};
  const int modes[3] = {t->title_fx, t->names_fx, t->own_fx};
  for (int k = 0; k < 3; ++k) {
    fxs[k]->mode = modes[k];
    fxs[k]->outline = t->outline;
    fxs[k]->shadow = t->shadow;
    fxs[k]->speed = 1.0f;
    for (int c = 0; c < 3; ++c) fxs[k]->color2[c] = t->b[c];
    fxs[k]->color2[3] = 1.0f;
    fxs[k]->outline_color[0] = 0.0f;
    fxs[k]->outline_color[1] = 0.0f;
    fxs[k]->outline_color[2] = 0.0f;
    fxs[k]->outline_color[3] = 0.9f;
  }
  for (int c = 0; c < 3; ++c) {
    s->lb_title_color[c] = t->a[c];
    s->lb_names_color[c] = t->text[c];
    s->lb_own_color[c] = t->a[c];
    s->lb_own_bg_color[c] = t->a[c];
    s->hud_icon_color[c] = t->a[c];
    s->hud_value_color[c] = t->text[c];
    s->hud_team_color[c] = t->b[c];
    s->center_ring_color[c] = t->a[c];
    s->turn_path_color[c] = t->b[c];
  }
  s->lb_title_color[3] = 0.95f;
  s->lb_names_color[3] = 1.0f;
  s->lb_own_color[3] = 1.0f;
  s->hud_icon_color[3] = 1.0f;
  s->hud_value_color[3] = 1.0f;
  s->hud_team_color[3] = 1.0f;
  s->turn_path_color[3] = 1.0f;
  s->lb_names_color_enabled = true;
  s->lb_own_color_enabled = true;
  s->lb_names_fx_down = (t->names_fx != LB_FX_SOLID);
  s->lb_own_bg_enabled = t->own_bg > 0.0f;
  s->lb_own_bg_color[3] = t->own_bg > 0.0f ? t->own_bg : 0.14f;
  s->center_ring_reserved[0] = 1; /* colours are initialised */
  s->hud_theme_id = idx;
}

void save_user_settings(user_settings* usr_settings) {
  store_settings(usr_settings);
}

bool user_settings_add_saved_name(user_settings* usr_settings, const char* name) {
  if (!name || !name[0]) return false;
  char buf[MAX_NICKNAME_LEN + 1];
  strncpy(buf, name, MAX_NICKNAME_LEN);
  buf[MAX_NICKNAME_LEN] = 0;
  for (int i = 0; i < usr_settings->saved_name_count; ++i)
    if (strcmp(usr_settings->saved_names[i], buf) == 0) return false;
  if (usr_settings->saved_name_count >= MAX_SAVED_NAMES) {
    /* Full: drop the oldest entry. */
    for (int i = 1; i < MAX_SAVED_NAMES; ++i)
      memcpy(usr_settings->saved_names[i - 1], usr_settings->saved_names[i],
             sizeof usr_settings->saved_names[i]);
    usr_settings->saved_name_count = MAX_SAVED_NAMES - 1;
  }
  strcpy(usr_settings->saved_names[usr_settings->saved_name_count++], buf);
  return true;
}

void user_settings_remove_saved_name(user_settings* usr_settings, int index) {
  if (index < 0 || index >= usr_settings->saved_name_count) return;
  for (int i = index + 1; i < usr_settings->saved_name_count; ++i)
    memcpy(usr_settings->saved_names[i - 1], usr_settings->saved_names[i],
           sizeof usr_settings->saved_names[i]);
  --usr_settings->saved_name_count;
  usr_settings->saved_names[usr_settings->saved_name_count][0] = 0;
}

/* ---- Player ID ---------------------------------------------------------- */

bool player_id_is_valid(const char* id) {
  if (!id || strlen(id) != PLAYER_ID_LEN) return false;
  for (int i = 0; i < PLAYER_ID_LEN; ++i) {
    char ch = id[i];
    if (!((ch >= '0' && ch <= '9') || (ch >= 'A' && ch <= 'Z') ||
          (ch >= 'a' && ch <= 'z')))
      return false;
  }
  return true;
}

bool player_id_generate(user_settings* s) {
  static const char alphabet[] =
      "0123456789ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz";
  char id[PLAYER_ID_LEN + 1];
  int n = 0;
  /* Rejection sampling (bytes >= 248 are skipped, 248 = 62 * 4) so every
     character is equally likely, same as the NTL mod. */
  for (int tries = 0; n < PLAYER_ID_LEN && tries < 64; ++tries) {
    unsigned char rnd[PLAYER_ID_LEN];
    if (!mg_random(rnd, sizeof rnd)) return false;
    for (int i = 0; i < PLAYER_ID_LEN && n < PLAYER_ID_LEN; ++i)
      if (rnd[i] < 248) id[n++] = alphabet[rnd[i] % 62];
  }
  if (n < PLAYER_ID_LEN) return false;
  id[PLAYER_ID_LEN] = '\0';
  memcpy(s->player_id, id, sizeof id);
  save_user_settings(s);
  return true;
}

bool player_id_ensure(user_settings* s) {
  if (player_id_is_valid(s->player_id)) return true;
  return player_id_generate(s);
}

/* Parses one list line into a normalised lower-case "host:port" (no spaces).
   Returns 1 = ok, 0 = blank line, -1 = not host:port. */
static int pid_parse_line(const char* b, const char* e, char* out,
                          size_t cap) {
  size_t n = 0;
  for (const char* p = b; p < e; ++p) {
    unsigned char ch = (unsigned char)*p;
    if (ch == ' ' || ch == '\t' || ch == '\r') continue;
    if (n + 1 >= cap) return -1;
    out[n++] = (char)tolower(ch);
  }
  out[n] = '\0';
  if (n == 0) return 0;
  char* colon = strrchr(out, ':');
  if (!colon || colon == out || colon[1] == '\0') return -1;
  long port = 0;
  for (const char* p = colon + 1; *p; ++p) {
    if (*p < '0' || *p > '9') return -1;
    port = port * 10 + (*p - '0');
    if (port > 65535) return -1;
  }
  if (port < 1) return -1;
  return 1;
}

int player_id_servers_check(const char* text) {
  char tmp[64];
  int line = 1;
  const char* b = text;
  for (const char* p = text;; ++p) {
    if (*p == '\n' || *p == '\0') {
      if (pid_parse_line(b, p, tmp, sizeof tmp) < 0) return line;
      if (*p == '\0') break;
      b = p + 1;
      ++line;
    }
  }
  return 0;
}

bool player_id_should_send(const user_settings* s, const char* ip_port) {
  if (s->player_id_force) return true;
  char want[64], have[64];
  if (!ip_port || pid_parse_line(ip_port, ip_port + strlen(ip_port), want,
                                 sizeof want) != 1)
    return false;
  const char* b = s->player_id_servers;
  for (const char* p = s->player_id_servers;; ++p) {
    if (*p == '\n' || *p == '\0') {
      if (pid_parse_line(b, p, have, sizeof have) == 1 &&
          strcmp(have, want) == 0)
        return true;
      if (*p == '\0') break;
      b = p + 1;
    }
  }
  return false;
}
