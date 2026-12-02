#ifndef GAME_DATA_H
#define GAME_DATA_H

#include <thermite.h>

#include "../external/mongoose.h"
#include "snake.h"
#include "food.h"
#include "prey.h"
#include "sbot.h"

typedef struct default_skin_data {
  vec3s ec;
  vec3s ppc;
  float pr;
} default_skin_data;

typedef struct leaderboard {
  struct {
    char nickname[MAX_NICKNAME_LEN + 1];
    int score;
    int cv;
  } entries[NUM_LEADERBOARD_ENTRIES];
} leaderboard;

typedef struct accessory_data {
  vec4s uv;
  float sc;
  float of;
} accessory_data;

typedef struct game_data {
  screen curr_screen;
  conn_status conn;

  /* True while a hidden "background preview" snake (bot-controlled) owns
     the connection, e.g. while the Settings or Controls screen is open.
     Used to keep that preview session from touching the player's real,
     persisted stats. See game/bg_preview.h */
  bool preview_active;

  /* True while the Skin editor's full color/accessory grid is open (the
     "Custom" view). Deliberately NOT part of user_settings: it's a
     transient UI state, not a preference, and always starts false so the
     skin editor opens on the "Default skins" / "Saved skins" picker
     rather than resuming mid-edit after a restart. See ui/skin_editor.c */
  bool skin_editing;

  uint8_t default_skins[NUM_DEFAULT_SKINS][64];
  char ntl_cg_map[NUM_COLOR_GROUPS];
  vec4s cg_uvs[NUM_COLOR_GROUPS];
  vec3s cg_colors[NUM_COLOR_GROUPS];
  accessory_data accessories[NUM_ACCESSORIES];
  vec3s cg_glow_colors[NUM_COLOR_GROUPS];
  bool cg_colors_ct[NUM_COLOR_GROUPS];
  float worm_effect[WORM_EFFECT_LEN];
  float fsz[NUM_FOOD_SIZES];
  float psz[NUM_PREY_SIZES];
  default_skin_data dfs[NUM_DEFAULT_SKINS + 1];
  int u_m[7];
  sbot bot;

  vec4s SHADOW_UV;
  vec4s CURSOR_UV;
  vec4s SKIN_LESS_UV;

  struct {
    float joy_anchor_x;
    float joy_anchor_y;
    bool  joy_tracking;
    int   joy_last_xm;
    int   joy_last_ym;

    /* Slither-mobile-style joystick state. The base stays fixed at
       (jcx, jcy) -- it does not drag under the finger -- and steering
       is purely the angle from that fixed base to the current touch. */
    float joy_angle;
    bool  joy_has_direction;

    float tp_cursor_x;
    float tp_cursor_y;
    float tp_anchor_x;
    float tp_anchor_y;
    float tp_vx;
    float tp_vy;
    float tp_last_touch_x;
    float tp_last_touch_y;
    float tp_touch_down_x;
    float tp_touch_down_y;
    float tp_disappear_angle;
    float tp_cursor_angle_deg;
    bool  tp_tracking;
    bool  tp_visible;
  } touch_ctrl;

  struct mg_mgr network_manager;
  struct mg_connection* connection;

  struct {
    bool fetching;
    bool fetched;
    bool fetch_error;
    bool retry_https;
    volatile int pinging;
    volatile int ping_stop;
    volatile int pings_done;
    int pings[MAX_SERVER_LIST];
    int sorted_order[MAX_SERVER_LIST];
    char ips[MAX_SERVER_LIST][MAX_SERVER_IP_LEN + 1];
    /* Per-server info decoded from the official list (same fields NTL's
       picker shows). -1 = unknown / not applicable (custom servers). */
    int slots[MAX_SERVER_LIST]; /* current players ("ac" in the list) */
    int sids[MAX_SERVER_LIST];  /* server id ("sid" in the list) */
    int count;
    int custom_count;
    struct mg_mgr mgr;
  } server_list;

  bool restart_req;
  bool closed;

  /* Why the last attempt to join a server failed (empty = no failure). Set
   * in network/callback.c / game/loop.c, shown at the top of the title
   * screen, cleared when Play is pressed. */
  char conn_fail[128];

  /* Set the instant the player's own death is detected (see the 'v'
   * command in network/callback.c). The connection is deliberately kept
   * open and gameplay keeps rendering normally behind the scenes for a
   * short, fixed delay (see DEATH_ANIM_SECONDS in loop.c) instead of
   * waiting an indeterminate amount of time for the server to close the
   * socket -- that indeterminate wait was the "freeze" players saw
   * before landing back in the lobby with no explanation. Once that
   * delay elapses, the death popup (Final length / kills / time, with
   * Lobby and Restart) is drawn on top of the still-live game view and
   * stays until the player picks one -- only then does the connection
   * actually close and the existing disconnect/reconnect logic run.
   * usrs->score/kills/play_time already hold that run's final values by
   * the time this is set (see the 'v' handler), so the popup doesn't
   * need its own separate copy of them. */
  bool death_pending;

  /* True while the Settings screen is shown as a popup over a live match
   * (opened with the Open settings hotkey, see input_settings_hotkey()). */
  bool settings_popup;
  double death_anim_start;

  /* Set by the death popup's "Kill Shots" button (death_screen.c),
   * alongside the exact same death_pending=false + connection
   * is_closing=true the Lobby button already does -- so the run tears
   * down through the normal disconnect path. The only difference: once
   * that finishes and game_data_reset() would otherwise leave curr_screen
   * at TITLE_SCREEN, loop.c checks this flag and routes to
   * KILL_SHOTS_REVIEW instead. See loop.c's CONNECTED/closed handling. */
  bool kill_review_pending;

  struct {
    float grd;
    float sector_size;
    float ssd256;
    float spangdv;
    float nsp1;
    float nsp2;
    float nsp3;
    float mamu;
    float mamu2;
    float cst;
    float default_msl;
    float ovxx;
    float ovyy;
    float flux_grd;
    float real_flux_grd;
    float view_xx;
    float view_yy;
    float lview_xx;
    float lview_yy;
    float lfsx;
    float lfsy;
    float lfcv;
    float lfvsx;
    float lfvsy;
    float gsc;
    float lag_mult;
    float etm;
    float ltm;
    float ctm;
    float vfr;
    float avfr;
    float last_ping_mtm;
    float last_accel_mtm;
    float last_e_mtm;
    float fps_etm;
    float fps_ltm;
    float fr;
    float fvx;
    float fvy;
    float bpx1;
    float bpy1;
    float bpx2;
    float bpy2;
    float fpx1;
    float fpy1;
    float fpx2;
    float fpy2;
    float ping_follow;
    float ms_zoom;

    bool fake_key_down[512];
    bool fake_key_pressed[512];
    float lkstm;

    double play_etm;

    /* Real-time clock (glfwGetTime()*1000, double ms). The float ctm/ltm
       above are only touched once per frame and lose precision the longer a
       session runs; these are used wherever actual latency matters. */
    double rt_ltm_ms;            /* previous frame's timestamp (frame dt)   */
    double rt_ping_sent_ms;      /* when the in-flight ping really left     */
    double rt_poll_end_ms;       /* when the previous socket read finished  */
    double rt_last_e_ms;         /* last steering packet sent               */
    double rt_last_accel_ms;     /* last boost packet sent                  */
    double steer_pred_until_ms;  /* local steering wins over echoes till now */
    float  owd_ms;               /* smoothed one-way network delay estimate  */
    bool   lat_comp;             /* latency compensation setting, per frame  */
    float  turn_delay_frac;      /* 0..1 share of owd our turns are held back */
    bool   ntl_render;           /* NTL renderer option, mirrored per frame   */
    /* Steering packets already sent but not yet "received" by the server,
       as the local head sees them (latency compensation ON, see input.c). */
    double steer_q_due_ms[16];   /* when the server is expected to get it    */
    int    steer_q_ang[16];      /* the angle byte that was sent             */
    int    steer_q_n;            /* how many are pending (oldest at [0])     */

    int lsxm;
    int lsym;
    int mmsz;
    int fvpos;
    int fvtg;
    int flx_tg;
    int flux_grd_pos;
    int mscps;
    int protocol_version;
    int lfesid;
    int lsang;
    bool  eb_eye_on;   /* Eyes back: own pupils show the sent (backward) angle */
    float eb_eye_ang;
    int vfrb;
    int frames;
    int fps;
    int cping;
    int ping;
    int score;
    /* The snake's current, live length -- computed like the length shown
       on other snakes' name labels (segment count only, no rsc). `score`
       above is the total (sct + rsc). The bottom-left trophy stat shows
       this one. */
    int cur_length;
    int lb_pos;
    int rank;
    int slither_count;
    int kills;
    /* Battledome-type servers send the server's own kill counter inside the
       'k' packet: [id:2][counter:3]. Same as the NTL mod's KK_KILL_COUNTER. */
    int bd_k_counter;
    bool bd_k_valid;
    unsigned bd_k_serial;
    int snake_id;
    int kd_l_frb;
    int kd_r_frb;

    float* fmlts;
    float* fpsls;

    float pings[PING_SAMPLE_COUNT];
    float xfas[GD_EEZ];
    float afas[GD_AFC];
    float vfas[GD_VFC];
    float fvxs[GD_VFC];
    float fvys[GD_VFC];
    float flxas[GD_FLXC];
    float flux_grds[GD_EEZ];
    float smus[GD_SMUC];
    float p12[250];
    float pbx[32767];
    float pby[32767];
    float pba[32767];

    uint8_t pbu[32767];
    uint8_t mm_data[MAX_MINIMAP_SIZE * MAX_MINIMAP_SIZE];
    float mm_data_follow[MAX_MINIMAP_SIZE * MAX_MINIMAP_SIZE];

    snake* snakes;
    food* foods;
    prey* preys;
    body_part** pts_dp;
    gpt** gptz_dp;

    bool wfpr;
    bool lagging;
    bool md;
    bool wmd;
    bool dead;
    bool follow_view;
    bool mmgad;
    bool gotlb;

    leaderboard lb;

    /* Leaderboard rank-change tracking. network/callback.c ('l' packet)
       fills lb_old_idx[i] with the previous 0-based position of the snake now
       in row i (matched by nickname + skin colour, only when that pair is
       unique in both the old and new list), or -1 when unknown / new. It also
       bumps lb_serial so ui_overlay.c knows a fresh list arrived. The overlay
       owns all timing (arrows, slide, fade) -- see ui_overlay.c. */
    int lb_old_idx[NUM_LEADERBOARD_ENTRIES];
    unsigned lb_serial;
  } data;
} game_data;

void display_hotkeys(tuser_data* usr, float offset, font_size sz);

void recalc_sep_mults(game_data* gdata);
void set_mscps(game_data* gdata, int nmscps);

snake* get_snake(game_data* gdata, int id);

int get_cg_id(game_data* gdata, char skin_code_cg_id);

void game_data_init(tenv* env);
void game_data_reset(tenv* env);
void game_data_destroy(tenv* env);

#endif
