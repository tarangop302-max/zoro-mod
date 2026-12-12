#ifdef ANDROID
#include "../android_glfw_shim.h"
#include <android/log.h>
#define DLOG(fmt,...) do{char _b[256];snprintf(_b,sizeof(_b),fmt,##__VA_ARGS__);    __android_log_print(ANDROID_LOG_ERROR,"vlither","%s",_b);}while(0)
#else
#define DLOG(fmt,...) do{}while(0)
#endif
#include "callback.h"

/* Browsers (what NTL runs in) open WebSockets with TCP_NODELAY. Without it the
   OS may hold back our tiny 1-byte steering packets (Nagle) while it waits for
   the ACK of the previous one, which shows up as steering that feels delayed
   even though the ping is fine. Set it on our game socket. */
#if defined(__linux__) || defined(__ANDROID__) || defined(__APPLE__) || defined(_WIN32)
#ifdef _WIN32
#include <winsock2.h>
#include <ws2tcpip.h>
#else
#include <sys/socket.h>
#include <netinet/in.h>
#include <netinet/tcp.h>
#endif
static void set_tcp_nodelay(struct mg_connection* c) {
  if (c == NULL || c->fd == NULL) return;
  int one = 1;
  setsockopt((int)(size_t)c->fd, IPPROTO_TCP, TCP_NODELAY, (const char*)&one,
             sizeof(one));
}
#else
static void set_tcp_nodelay(struct mg_connection* c) { (void)c; }
#endif

#include "../game/food.h"
#include "../game/eyes_back.h"
#include "../game/lag_comp.h"
#include "../game/steer_model.h"
#include "../game/head_ext.h"
#include "../game/snake.h"
#include "../game/snakey_rain.h"
#include "../game/ntl_tags.h"
#include "../game/lifetime_stats.h"
#include "../user.h"

void snl(game_data* gdata, snake* o) {
  float orl = o->tl;
  o->tl = o->sct + fminf(1, o->fam);
  float d = o->tl - orl;
  int k = o->flpos;
  for (int j = 0; j < GD_EEZ; j++) {
    o->fls[k] -= d * gdata->data.xfas[j];
    k++;
    if (k >= GD_EEZ) k = 0;
  }
  o->fl = o->fls[o->flpos];
  o->fltg = GD_EEZ;
}

/* Fold a new round-trip sample into the smoothed one-way delay. A spike sample
   barely moves the estimate, so one bad ping can't make every head lurch. */
static void net_update_owd(game_data* gdata, float rtt) {
  if (rtt <= 0) return;
  float owd = rtt * 0.5f;
  float cur = gdata->data.owd_ms;
  if (cur <= 0)
    cur = owd;
  else if (owd > cur * 2.0f + 15.0f)
    cur += (owd - cur) * 0.03f;
  else
    cur += (owd - cur) * 0.2f;
  gdata->data.owd_ms = cur;
}

/* How far (world units) to push a head forward along its heading so it is drawn
   where the server has it right now instead of one network trip ago. Skipped
   during a real stall, and capped below one segment so the head is never a
   whole body segment ahead of the newest body point. */
static float net_lead_ms(game_data* gdata, snake* o) {
  /* NTL renderer: heads sit at the server position (no latency lead). */
  if (gdata->data.ntl_render) return 0.0f;
  if (NET_LEAD_FACTOR <= 0.0f || gdata->data.lagging || o->dead) return 0.0f;
  if (gdata->data.owd_ms <= 0) return 0.0f; /* no ping measured yet */
  float lead_ms = gdata->data.owd_ms * NET_LEAD_FACTOR;
  if (lead_ms > NET_LEAD_MAX_MS) lead_ms = NET_LEAD_MAX_MS;
  if (gdata->data.lat_comp) lead_ms += NET_LEAD_EXTRA_MS;
  return lead_ms;
}

static float net_lead_units(game_data* gdata, snake* o) {
  float lead_ms = net_lead_ms(gdata, o);
  if (lead_ms <= 0.0f) return 0.0f;
  float units = o->sp * lead_ms / 32.0f; /* sp/4 per 8 ms, same as oef() */
  /* Longer than one segment is fine now: oef.c bridges the gap to the head
     with temporary body points, so the body always reaches the head. */
  float cap = (float)(HEAD_EXT_MAX - 1) * o->msl;
  return units > cap ? cap : units;
}

/* Heading to push the head along. A snake that is mid-turn does not travel
   straight ahead during the lead time, it curves toward wang at the server's
   turn rate; pushing it along its current heading made turning heads slide
   off their real path. This returns the average heading over the lead time
   (the chord of that arc), so the drawn head lands where the server has it. */
static float net_lead_heading(game_data* gdata, snake* o) {
  float lead_ms = net_lead_ms(gdata, o);
  if (lead_ms <= 0.0f || (o->dir != 1 && o->dir != 2)) return o->ang;
  float per_ms = gdata->data.mamu * o->scang * o->spang / 8.0f;
  float turn = per_ms * lead_ms;
  if (turn <= 0.0f) return o->ang;
  float d = fmodf(o->wang - o->ang, PI2);
  if (d < 0) d += PI2;
  if (d > PI) d -= PI2;
  float remain = (o->dir == 1) ? (d < 0 ? -d : 0.0f) : (d > 0 ? d : 0.0f);
  float eff = turn < remain ? turn : remain;
  float avg = eff * (1.0f - (eff / turn) * 0.5f);
  return o->ang + (o->dir == 1 ? -avg : avg);
}

void decode_secret(const uint8_t* packet, size_t packet_len, uint8_t* result) {
  uint8_t string[92] = {0};
  int string_idx = 0;
  int a, b, c = 23, d = 0, e = 0, f = 1;

  while (f < 184 && f < packet_len) {
    b = packet[f];
    f++;

    if (b <= 96) b += 32;
    b = (b - 97 - c) % 26;
    if (b < 0) b += 26;

    d *= 16;
    d += b;
    c += 17;

    if (e == 1) {
      string[string_idx++] = d;
      e = 0;
      d = 0;
    } else {
      e++;
    }
  }

  uint8_t secret_1[27] = {0};
  int idx = 0;
  for (int i = 0; i < 92; i++) {
    if ((i >= 9 && i <= 13) || (i >= 20 && i <= 41)) {
      secret_1[idx++] = string[i];
    }
  }

  int b2 = 0;
  for (int i = 0; i < 27; i++) {
    int d2 = 65;
    a = secret_1[i];

    if (a >= 97) {
      d2 += 32;
      a -= 32;
    }

    a -= 65;

    if (i == 0) {
      b2 = 3 + a;
    }

    int e2 = (a + b2) % 26;
    b2 += 2 + a;

    result[i] = e2 + d2;
  }
}

uint8_t* get_skin_compressed(tuser_data* usr) {
  user_settings* usrs = &usr->usrs;

  int skin_len = strlen(usrs->skin_code);
  uint8_t* reduced = tdarray_create(uint8_t);
  uint8_t sequence_count = 0;

  for (int i = 0; i < skin_len; i++) {
    sequence_count++;

    uint8_t cg_id = get_cg_id(&usr->gdata, usrs->skin_code[i]);

    if (usrs->skin_code[i + 1] != usrs->skin_code[i]) {
      tdarray_push(&reduced, &sequence_count);
      tdarray_push(&reduced, &cg_id);
      sequence_count = 0;
    }
  }
  return reduced;
}

void got_packet(tenv* env, uint8_t* a, int a_len) {
  tuser_data* usr = env->usr;
  tcontext* ctx = env->ctx;
  user_settings* usrs = &usr->usrs;
  game_data* gdata = &usr->gdata;
  struct mg_connection* c = gdata->connection;

  char cmd = (char)a[0];

  int alen = a_len;
  int plen = a_len;
  int dlen = a_len - 1;

  int m = 1;
  if (cmd == '6') {
    uint8_t secret[27] = {0};
    decode_secret(a, a_len, secret);
    mg_ws_send(c, secret, 27, WEBSOCKET_OP_BINARY);

    /* Player ID (event verification), same place and format as the NTL mod:
       right after the handshake reply and before the spawn packet send 'C'
       followed by the 16 ID characters. Only to servers the player listed in
       Settings > Player ID (or when "send to every server" is on), and never
       on the hidden background-preview connection. */
    if (!gdata->preview_active &&
        player_id_should_send(usrs, usrs->ipv4) && player_id_ensure(usrs)) {
      uint8_t idp[1 + PLAYER_ID_LEN];
      idp[0] = 'C'; /* 67 */
      memcpy(idp + 1, usrs->player_id, PLAYER_ID_LEN);
      mg_ws_send(c, idp, sizeof idp, WEBSOCKET_OP_BINARY);
    }

    int nick_len = strlen(usrs->nickname);
    uint8_t* ba = NULL;
    uint8_t* skin_compressed = NULL;
    int skin_compressed_len = 0;

    if (usrs->custom_skin) {
      skin_compressed = get_skin_compressed(usr);
      skin_compressed_len = tdarray_length(skin_compressed);
      ba = malloc(8 + 20 + nick_len + 8 + skin_compressed_len);
    } else {
      /* +8: room for the NTL tag header (see below) */
      ba = malloc(8 + 20 + nick_len + 8);
    }

    ba[0] = 115;
    ba[1] = 30;
    ba[2] = CLIENT_VERSION >> 8 & 255;
    ba[3] = CLIENT_VERSION & 255;
    uint8_t cwa[20] = {54, 206, 204, 169, 97, 178, 74,  136, 124, 117,
                       14, 210, 106, 236, 8,  208, 136, 213, 140, 111};
    for (int i = 0; i < 20; i++) {
      ba[4 + i] = cwa[i];
    }
    ba[24] = usrs->default_skin;
    ba[25] = nick_len;
    int m = 26;
    for (int i = 0; i < nick_len; i++) {
      ba[m] = (uint8_t)usrs->nickname[i];
      m++;
    }
    ba[m] = 0;
    m++;
    ba[m] = usrs->accessory;
    m++;

    if (usrs->custom_skin) {
      ba[m++] = 255;
      ba[m++] = 255;
      ba[m++] = 255;
      ba[m++] = 0;
      ba[m++] = 0;
      ba[m++] = 0;
      ba[m++] = rand() % 256;
      ba[m++] = rand() % 256;

      for (int i = 0; i < skin_compressed_len; i++) {
        ba[m] = skin_compressed[i];
        m++;
      }

      tdarray_destroy(skin_compressed);

      /* NTL tag: bytes 0/1/6 of the 8-byte skin header carry the tag id
         (the NTL mod's format). Skipped when no tag is selected. */
      uint8_t tag_hdr[8] = {0};
      if (ntl_tags_encode_header(tag_hdr)) {
        int hdr_at = m - skin_compressed_len - 8;
        ba[hdr_at + 0] = tag_hdr[0];
        ba[hdr_at + 1] = tag_hdr[1];
        ba[hdr_at + 6] = tag_hdr[6];
      }
    } else {
      /* Default skin: send just the 8-byte header, with the skin id in byte
         2 and the tag in bytes 0/1/6, exactly like the NTL mod. */
      uint8_t tag_hdr[8] = {0};
      if (ntl_tags_encode_header(tag_hdr)) {
        tag_hdr[2] = (uint8_t)usrs->default_skin;
        tag_hdr[3] = (uint8_t)(rand() % 256);
        tag_hdr[4] = (uint8_t)(rand() % 256);
        tag_hdr[5] = (uint8_t)(rand() % 256);
        tag_hdr[7] = (uint8_t)(rand() % 256);
        for (int i = 0; i < 8; i++) ba[m++] = tag_hdr[i];
      }
    }

    mg_ws_send(c, ba, m, WEBSOCKET_OP_BINARY);
    /* Hand the exact spawn packet to Snakey Rain so its bots join with the
       same identity. No-op unless Snakey Rain is enabled. */
    snakey_rain_on_spawn(env, ba, (size_t)m);
    free(ba);
  } else if (cmd == 'a') {
    gdata->data.grd = a[m] << 16 | a[m + 1] << 8 | a[m + 2];
    m += 3;
    int nmscps = a[m] << 8 | a[m + 1];
    m += 2;
    gdata->data.sector_size = a[m] << 8 | a[m + 1];
    gdata->data.ssd256 = gdata->data.sector_size / 256.0f;
    m += 2;
    m += 2;
    gdata->data.spangdv = a[m] / 10.0f;
    m++;
    gdata->data.nsp1 = (a[m] << 8 | a[m + 1]) / 100.0f;
    m += 2;
    gdata->data.nsp2 = (a[m] << 8 | a[m + 1]) / 100.0f;
    m += 2;
    gdata->data.nsp3 = (a[m] << 8 | a[m + 1]) / 100.0f;
    m += 2;
    gdata->data.mamu = (a[m] << 8 | a[m + 1]) / 1e3;
    m += 2;
    gdata->data.mamu2 = (a[m] << 8 | a[m + 1]) / 1e3;
    m += 2;
    gdata->data.cst = (a[m] << 8 | a[m + 1]) / 1e3;
    m += 2;

    if (m < alen) {
      gdata->data.protocol_version = a[m];
      m++;
    }
    if (m < alen) {
      gdata->data.default_msl = a[m];
      m++;
    }

    if (m < alen) {
      m += 2;
    }

    if (m < alen) {
      gdata->data.flux_grd = a[m] << 16 | a[m + 1] << 8 | a[m + 2];
      m += 3;
    } else
      gdata->data.flux_grd = gdata->data.grd * .98;
    gdata->data.real_flux_grd = gdata->data.flux_grd;

    for (int i = 0; i < GD_FLXC; i++)
      gdata->data.flux_grds[i] = gdata->data.flux_grd;

    recalc_sep_mults(gdata);
    set_mscps(gdata, nmscps);
  } else if (cmd == 's') {
    int id = a[m] << 8 | a[m + 1];
    m += 2;

    if (dlen > 6) {
      snake o = {0};
      float ang =
          (a[m] << 16 | a[m + 1] << 8 | a[m + 2]) * 2 * PI / 16777215.0f;
      m += 3;
      int dir = a[m] - 48;
      m++;
      float wang =
          (a[m] << 16 | a[m + 1] << 8 | a[m + 2]) * 2 * PI / 16777215.0f;
      m += 3;
      float speed = (a[m] << 8 | a[m + 1]) / 1E3;
      m += 2;
      float fam = (a[m] << 16 | a[m + 1] << 8 | a[m + 2]) / 16777215.0f;
      m += 3;
      int cv = a[m];
      m++;
      float snx = (a[m] << 16 | a[m + 1] << 8 | a[m + 2]) / 5.0f;
      m += 3;
      float sny = (a[m] << 16 | a[m + 1] << 8 | a[m + 2]) / 5.0f;
      m += 3;
      int nl = a[m];
      m++;
      size_t cp_len = GLM_MIN(nl, MAX_NICKNAME_LEN);
      memcpy(o.nk, a + m, cp_len);
      o.nk[cp_len] = '\0';
      m += nl;
      int skl = a[m];
      m++;
      /* NTL tag (+ "plain default skin" flag) from the skin header */
      int ntl_plain_skin = -1;
      int ntl_tag = NTL_TAG_NONE;
      if (skl >= 8) ntl_tag = ntl_tags_decode_header(a + m, skl, &ntl_plain_skin);
      if (skl > 0) {

        for (int j = 8; j < skl; j += 2) {
          for (int i = 0; i < a[m + j]; i++) {
            if (o.cusk_len < MAX_SKIN_CODE_LEN) {
              o.cusk_data[o.cusk_len++] = a[m + j + 1];
            }
          }
        }
      }
      m += skl;
      uint8_t accessory = a[m++];
      float msl = gdata->data.default_msl;
      float xx = 0;
      float yy = 0;
      float lx = 0;
      float ly = 0;
      bool fp = false;
      int alen_m2 = alen - 2;

      int pts_dp_len = tdarray_length(gdata->data.pts_dp);
      body_part* pts;
      if (pts_dp_len) {
        pts = gdata->data.pts_dp[pts_dp_len - 1];
        tdarray_pop(gdata->data.pts_dp);
        tdarray_clear(pts);
      } else
        pts = tdarray_create(body_part);

      body_part po = {0};

      while (m < alen) {
        lx = xx;
        ly = yy;
        if (!fp) {

          xx = (a[m] << 16 | a[m + 1] << 8 | a[m + 2]) / 5.0f;
          m += 3;
          yy = (a[m] << 16 | a[m + 1] << 8 | a[m + 2]) / 5.0f;
          m += 3;
          lx = xx;
          ly = yy;
          fp = true;
        } else if (m == alen_m2) {

          float iang = a[m] << 8 | a[m + 1];
          po.iang = iang;
          m += 2;
          float ang = iang * GD_K64A;
          xx += cosf(ang) * gdata->data.default_msl;
          yy += sinf(ang) * gdata->data.default_msl;
        } else {

          xx += (a[m] - 127) / 2.0f;
          m++;
          yy += (a[m] - 127) / 2.0f;
          m++;
        }

        po.smu = 1;
        po.xx = xx;
        po.yy = yy;
        po.ltn = 1;
        po.ebx = xx - lx;
        po.eby = yy - ly;

        tdarray_push(&pts, &po);
      }

      int j = 0;
      int pts_len = tdarray_length(pts);
      float k = 1;
      for (int i = pts_len - 1; i >= 0; i--) {
        if (j < GD_SMUC_M3) {
          k = gdata->data.smus[j];
          j++;
        }
        pts[i].smu = k;
      }

      int gptz_dp_len = tdarray_length(gdata->data.gptz_dp);
      if (gptz_dp_len) {
        o.gptz = gdata->data.gptz_dp[gptz_dp_len - 1];
        tdarray_pop(gdata->data.gptz_dp);
        tdarray_clear(o.gptz);
      } else
        o.gptz = tdarray_create(gpt);

      o.pts = pts;
      if (pts) {
        o.pts = pts;
        o.sct = pts_len;
        if (pts[0].dying) o.sct--;
      };

      if (gdata->data.dead) {

        usr->r->global.lview[0] = gdata->data.lview_xx;
        usr->r->global.lview[1] = gdata->data.lview_yy;

        gdata->data.snake_id = id;
        gdata->data.dead = false;
        gdata->data.follow_view = true;

        gdata->data.view_xx = xx;
        gdata->data.view_yy = yy;
        gdata->data.md = false;
        gdata->data.wmd = false;

        gdata->data.lfsx = -1;
        gdata->data.lfsy = -1;
        gdata->data.lfcv = 0;
        gdata->data.lfvsx = -1;
        gdata->data.lfvsy = -1;
        gdata->data.lfesid = -1;

        DLOG("conn: CONNECTED!");
        gdata->conn = CONNECTED;
        if (gdata->data.protocol_version != PROTOCOL_VERSION) {
          printf("Protocol version %d is not supported.\n", gdata->data.protocol_version);
          if (!gdata->preview_active)
            snprintf(gdata->conn_fail, sizeof gdata->conn_fail,
                     "Server uses protocol %d - this mod only supports %d",
                     gdata->data.protocol_version, PROTOCOL_VERSION);
          c->is_closing = true;
        }
        glfwSetTime(0);
      }

      o.accessory = accessory;
      o.tl = o.sct + o.fam;
      o.cfl = o.tl - .6;
      o.id = id;
      o.xx = snx;
      o.yy = sny;
      o.cv = cv % NUM_DEFAULT_SKINS;
      o.cusk = skl != 0;
      if (ntl_plain_skin >= 0) {
        /* NTL spawn header with a default skin: not a custom skin */
        o.cusk = false;
        o.cv = ntl_plain_skin % NUM_DEFAULT_SKINS;
      }
      o.ntlid = id; /* the 'S' packet below refines this */
      o.ntl_tag1 = (int16_t)(ntl_tag >= 0 ? ntl_tag + 1 : 0);
      o.sc = 1;
      o.ssp = gdata->data.nsp1 + gdata->data.nsp2 * o.sc;
      o.fsp = o.ssp + .1;
      o.msp = gdata->data.nsp3;
      o.ehang = ang;
      o.wehang = ang;
      o.msl = msl;
      o.ang = ang;
      o.eang = o.wang = wang;
      o.sp = o.tsp = speed;
      o.spang = o.sp / gdata->data.spangdv;
      if (o.spang > 1) o.spang = 1;
      o.fam = fam;
      o.sc = fminf(6, 1 + (o.sct - 2) / 106.0f);
      o.scang = .13 + .87 * powf((7 - o.sc) / 6.0f, 2);
      o.ssp = gdata->data.nsp1 + gdata->data.nsp2 * o.sc;
      o.fsp = o.ssp + .1;
      o.wsep = 6 * o.sc;
      float mwsep = GD_NSEP / 1;
      if (o.wsep < mwsep) o.wsep = mwsep;
      o.sep = o.wsep;
      snl(gdata, &o);
      tdarray_insert(&gdata->data.snakes, 0, &o);
    } else {
      bool is_kill = a[m] == 1;
      m++;
      int snakes_len = tdarray_length(gdata->data.snakes);
      for (int i = snakes_len - 1; i >= 0; i--) {
        snake* o = gdata->data.snakes + i;
        if (o->id == id) {
          if (o->id == gdata->data.snake_id) {
            o->id = gdata->data.snake_id = -1;
          } else
            o->id = -1234;
          if (is_kill) {
            o->dead = true;
            o->dead_amt = 0;
            o->edir = 0;
          } else {
            tdarray_push(&gdata->data.pts_dp, &o->pts);
            tdarray_push(&gdata->data.gptz_dp, &o->gptz);

            tdarray_remove(gdata->data.snakes, i);
          }
          break;
        }
      }
    }
  } else if (cmd == 'e' || cmd == 'E' || cmd == '3' || cmd == '4' ||
             cmd == '5' || cmd == 'd' || cmd == '7') {
    snake* o = NULL;
    bool is_my_snake = false;
    if (cmd == 'd' || cmd == '7' ||
        dlen <= 2 && (cmd == 'e' || cmd == 'E' || cmd == '3' || cmd == '4' ||
                      cmd == '5')) {
      int snakes_len = tdarray_length(gdata->data.snakes);
      o = gdata->data.snakes + (snakes_len - 1);
      is_my_snake = true;
    } else {
      int id = a[m] << 8 | a[m + 1];
      m += 2;
      o = get_snake(gdata, id);
    }

    if (o) {
      int dir = -1;
      float ang = -1;
      float wang = -1;
      float speed = -1;

      if (plen == 6) {
        if (cmd == 'e')
          dir = 1;
        else
          dir = 2;
        ang = a[m] * 2 * PI / 256.0f;
        m++;
        wang = a[m] * 2 * PI / 256.0f;
        m++;
        speed = a[m] / 18.0f;
        m++;
      } else if (plen == 5 || plen == 3) {
        if (cmd == 'e') {
          ang = a[m] * 2 * PI / 256.0f;
          m++;
          speed = a[m] / 18.0f;
          m++;
        } else if (cmd == 'E') {
          dir = 1;
          wang = a[m] * 2 * PI / 256.0f;
          m++;
          speed = a[m] / 18.0f;
          m++;
        } else if (cmd == '4') {
          dir = 2;
          wang = a[m] * 2 * PI / 256.0f;
          m++;
          speed = a[m] / 18.0f;
          m++;
        } else if (cmd == '3') {
          dir = 1;
          ang = a[m] * 2 * PI / 256.0f;
          m++;
          wang = a[m] * 2 * PI / 256.0f;
          m++;
        } else {
          if (cmd == '5') {
            dir = 2;
            ang = a[m] * 2 * PI / 256.0f;
            m++;
            wang = a[m] * 2 * PI / 256.0f;
            m++;
          }
        }
      } else {
        if (plen == 4 || plen == 2) {
          if (cmd == 'e') {
            ang = a[m] * 2 * PI / 256.0f;
            m++;
          } else if (cmd == 'E') {
            dir = 1;
            wang = a[m] * 2 * PI / 256.0f;
            m++;
          } else if (cmd == '4') {
            dir = 2;
            wang = a[m] * 2 * PI / 256.0f;
            m++;
          } else if (cmd == '3') {
            speed = a[m] / 18.0f;
            m++;
          } else if (cmd == 'd') {
            dir = 1;
            ang = a[m] * 2 * PI / 256.0f;
            m++;
            wang = a[m] * 2 * PI / 256.0f;
            m++;
            speed = a[m] / 18.0f;
            m++;
          } else if (cmd == '7') {
            dir = 2;
            ang = a[m] * 2 * PI / 256.0f;
            m++;
            wang = a[m] * 2 * PI / 256.0f;
            m++;
            speed = a[m] / 18.0f;
            m++;
          }
        }
      }

      /* Eyes back needs the exact moment the server reports our heading. */
      if (is_my_snake && ang != -1)
        eyes_back_on_server_ang(gdata, ang, glfwGetTime() * 1000.0);

      /* My own heading: this echo describes the server one network trip ago
         and does not include the turns still in flight. Re-anchor the
         server-true model (lag_comp.c) on it and replay those turns, instead
         of either dragging the head back to where it was a round trip ago or
         ignoring the server for a while (the old "hold" window, which let the
         screen and the real snake drift apart at high ping and then snapped
         them together). Small errors are smoothed by the usual fas fade. */
      bool model_handled = false;
      if (is_my_snake && steer_model_on(gdata) && (ang != -1 || wang != -1)) {
        double rt_now = glfwGetTime() * 1000.0;
        float up = steer_up_ms(gdata);
        float rate = steer_rate(gdata, o);
        lag_comp_echo(rt_now, ang, wang, o->ang, up, up, rate);
        float da_ang, da_wang;
        lag_comp_display(rt_now, up, steer_hold_ms(gdata), rate, &da_ang,
                         &da_wang);
        float da = fmodf(da_ang - o->ang, PI2);
        if (da < 0) da += PI2;
        if (da > PI) da -= PI2;
        int k = o->fapos;
        for (int j = 0; j < GD_AFC; j++) {
          o->fas[k] -= da * gdata->data.afas[j];
          k++;
          if (k >= GD_AFC) k = 0;
        }
        o->fatg = GD_AFC;
        o->ang = da_ang;
        o->wang = da_wang;
        float vd = fmodf(da_wang - da_ang, PI2);
        if (vd < 0) vd += PI2;
        if (vd > PI) vd -= PI2;
        o->dir = fabsf(vd) < 0.0005f ? 0 : (vd < 0 ? 1 : 2);
        model_handled = true;
      }
      if (!model_handled) {
      if (dir != -1) o->dir = dir;
      if (ang != -1) {
        float da = fmodf(ang - o->ang, PI2);
        if (da < 0) da += PI2;
        if (da > PI) da -= PI2;
        int k = o->fapos;
        for (int j = 0; j < GD_AFC; j++) {
          o->fas[k] -= da * gdata->data.afas[j];
          k++;
          if (k >= GD_AFC) k = 0;
        }
        o->fatg = GD_AFC;
        o->ang = ang;
      }
      if (wang != -1) {
        o->wang = wang;
        if (!is_my_snake) o->eang = wang;
      }
      }
      if (speed != -1) {
        o->sp = speed;
        o->spang = o->sp / gdata->data.spangdv;
        if (o->spang > 1) o->spang = 1;
      }
    }
  } else if (cmd == 'S') {
    /* NTL id of a snake: low 10 bits of its id + 6 bits of the second value */
    if (dlen >= 6) {
      int sid = a[m] << 8 | a[m + 1];
      uint32_t y = (uint32_t)a[m + 2] << 24 | (uint32_t)a[m + 3] << 16 |
                   (uint32_t)a[m + 4] << 8 | (uint32_t)a[m + 5];
      int ntlid = 65535 & ((63 & y) << 10 | (1023 & sid));
      int snakes_len = tdarray_length(gdata->data.snakes);
      for (int i = 0; i < snakes_len; i++) {
        snake* o = gdata->data.snakes + i;
        if (o->id == sid) {
          o->ntlid = ntlid;
          break;
        }
      }
    }
  } else if (cmd == 'h') {
    int id = a[m] << 8 | a[m + 1];
    m += 2;
    float fam = (a[m] << 16 | a[m + 1] << 8 | a[m + 2]) / 16777215.0f;
    m += 3;
    snake* o = get_snake(gdata, id);
    if (o) {
      o->fam = fam;
      snl(gdata, o);
    }
  } else if (cmd == 'r') {
    int id = a[m] << 8 | a[m + 1];
    m += 2;
    snake* o = get_snake(gdata, id);
    if (o) {
      if (dlen >= 4) {
        o->fam = (a[m] << 16 | a[m + 1] << 8 | a[m + 2]) / 16777215.0f;
        m += 3;
      }
      int pts_len = tdarray_length(o->pts);
      for (int j = 0; j < pts_len; j++)
        if (!o->pts[j].dying) {
          o->pts[j].dying = true;
          o->sct--;
          o->sc = fminf(6, 1 + (o->sct - 2) / 106.0f);
          o->scang = .13 + .87 * powf((7 - o->sc) / 6.0f, 2);
          o->ssp = gdata->data.nsp1 + gdata->data.nsp2 * o->sc;
          o->fsp = o->ssp + .1;
          o->wsep = 6 * o->sc;
          float mwsep = GD_NSEP / 1;
          if (o->wsep < mwsep) o->wsep = mwsep;
          break;
        }
      snl(gdata, o);
    }
  } else if (cmd == 'R') {
    int snakes_len = tdarray_length(gdata->data.snakes);
    snake* o = gdata->data.snakes + (snakes_len - 1);
    o->rsc = a[m];
    m++;
  } else if (cmd == 'g' || cmd == 'n' || cmd == 'G' || cmd == 'N' ||
             cmd == '+' || cmd == '=') {
    bool adding_only = cmd == 'n' || cmd == 'N' || cmd == '+';
    snake* o = NULL;
    bool is_my_snake = false;
    if (cmd == 'G' || cmd == 'N' || cmd == '=' && dlen == 6 ||
        cmd == '+' && dlen == 9) {
      int snakes_len = tdarray_length(gdata->data.snakes);
      o = gdata->data.snakes + (snakes_len - 1);
      is_my_snake = true;
    } else {
      int id = a[m] << 8 | a[m + 1];
      m += 2;
      o = get_snake(gdata, id);
    }
    if (o) {
      /* Drop the temporary head-extension points (oef.c) so the new real
         point chains from the last real one. */
      head_ext_drop(o);
      if (adding_only)
        o->sct++;
      else {
        int pts_len = tdarray_length(o->pts);
        for (int j = 0; j < pts_len; j++)
          if (!o->pts[j].dying) {
            o->pts[j].dying = true;
            break;
          }
      }

      int pts_len = tdarray_length(o->pts);
      int lpo_i = pts_len - 1;
      float dx, dy, ox, oy, xx, yy;
      float dltn;
      float dsmu;
      float osmu;
      float d;
      body_part tmppo = {0};
      body_part* po = &tmppo;
      float msl = o->msl;
      if (cmd == '+' || cmd == '=') {
        float iang = a[m] << 8 | a[m + 1];
        po->iang = iang;
        m += 2;
        xx = a[m] << 8 | a[m + 1];
        m += 2;
        yy = a[m] << 8 | a[m + 1];
        m += 2;
      } else {
        float iang;
        if (cmd == 'G' && dlen == 2 || cmd == 'N' && dlen == 5 ||
            cmd == 'g' && dlen == 4 || cmd == 'n' && dlen == 7) {
          iang = a[m] << 8 | a[m + 1];
          m += 2;
        } else
          iang = o->pts[lpo_i].iang;

        po->iang = iang;
        float ang = iang * GD_K64A;
        xx = o->pts[lpo_i].xx + cosf(ang) * msl;
        yy = o->pts[lpo_i].yy + sinf(ang) * msl;
      }

      if (adding_only) {
        o->fam = (a[m] << 16 | a[m + 1] << 8 | a[m + 2]) / 16777215.0f;
        m += 3;
      }

      po->fpos = 0;
      po->ftg = 0;
      po->smu = 1;
      po->fsmu = 0;
      po->xx = xx;
      po->yy = yy;
      po->fx = 0;
      po->fy = 0;
      po->fltn = 0;
      po->da = 0;
      po->ltn = sqrtf(powf(po->xx - o->pts[lpo_i].xx, 2) +
                      powf(po->yy - o->pts[lpo_i].yy, 2)) /
                msl;
      po->ebx = po->xx - o->pts[lpo_i].xx;
      po->eby = po->yy - o->pts[lpo_i].yy;

      tdarray_push(&o->pts, po);
      po = o->pts + (tdarray_length(o->pts) - 1);

      if (o->iiv) {
        float hx = o->xx + o->fx;
        float hy = o->yy + o->fy;
        dx = hx - (o->pts[lpo_i].xx + o->pts[lpo_i].fx);
        dy = hy - (o->pts[lpo_i].yy + o->pts[lpo_i].fy);
        d = sqrtf(dx * dx + dy * dy);

        if (d > 1) {
          dx /= d;
          dy /= d;
        }
        float d2 = po->ltn * msl;
        float d3 = 0;
        if (d < msl)
          d3 = d;
        else
          d3 = d2;
        ox = o->pts[lpo_i].xx + o->pts[lpo_i].fx + dx * d3;
        oy = o->pts[lpo_i].yy + o->pts[lpo_i].fy + dy * d3;
        dltn = 1 - d3 / d2;
        dx = po->xx - ox;
        dy = po->yy - oy;
        int k = po->fpos;
        for (int j = 0; j < GD_EEZ; j++) {
          po->fxs[k] -= dx * gdata->data.xfas[j];
          po->fys[k] -= dy * gdata->data.xfas[j];
          po->fltns[k] -= dltn * gdata->data.xfas[j];
          k++;
          if (k >= GD_EEZ) k = 0;
        }
        po->fx = po->fxs[po->fpos];
        po->fy = po->fys[po->fpos];
        po->fltn = po->fltns[po->fpos];
        po->fsmu = po->fsmus[po->fpos];
        po->ftg = GD_EEZ;
      }
      int n2 = 3;
      pts_len = tdarray_length(o->pts);
      int k = pts_len - 3;
      int lmpo_i;
      int mpo_i;

      if (k >= 1) {
        lmpo_i = k;
        int n = 0;
        float mv = 0;
        dsmu = 0;
        for (int m = k - 1; m >= 0; m--) {
          mpo_i = m;
          n++;
          ox = o->pts[mpo_i].xx;
          oy = o->pts[mpo_i].yy;
          osmu = o->pts[mpo_i].smu;
          if (n <= 4) mv = gdata->data.cst * n / 4.0f;
          o->pts[mpo_i].xx += (o->pts[lmpo_i].xx - o->pts[mpo_i].xx) * mv;
          o->pts[mpo_i].yy += (o->pts[lmpo_i].yy - o->pts[mpo_i].yy) * mv;
          if (o->pts[mpo_i].smu != gdata->data.smus[n2]) {
            osmu = o->pts[mpo_i].smu;
            o->pts[mpo_i].smu = gdata->data.smus[n2];
            dsmu = o->pts[mpo_i].smu - osmu;
          } else
            dsmu = 0;
          if (n2 < GD_SMUC_M3) n2++;
          if (o->iiv) {
            dx = o->pts[mpo_i].xx - ox;
            dy = o->pts[mpo_i].yy - oy;
            k = o->pts[mpo_i].fpos;
            for (int j = 0; j < GD_EEZ; j++) {
              o->pts[mpo_i].fxs[k] -= dx * gdata->data.xfas[j];
              o->pts[mpo_i].fys[k] -= dy * gdata->data.xfas[j];
              o->pts[mpo_i].fsmus[k] -= dsmu * gdata->data.xfas[j];
              k++;
              if (k >= GD_EEZ) k = 0;
            }
            o->pts[mpo_i].fx = o->pts[mpo_i].fxs[o->pts[mpo_i].fpos];
            o->pts[mpo_i].fy = o->pts[mpo_i].fys[o->pts[mpo_i].fpos];
            o->pts[mpo_i].fsmu = o->pts[mpo_i].fsmus[o->pts[mpo_i].fpos];
            o->pts[mpo_i].ftg = GD_EEZ;
          }
          lmpo_i = mpo_i;
        }
      }
      o->sc = fminf(6, 1 + (o->sct - 2) / 106.0f);
      o->scang = .13 + .87 * powf((7 - o->sc) / 6.0f, 2);
      o->ssp = gdata->data.nsp1 + gdata->data.nsp2 * o->sc;
      o->fsp = o->ssp + .1;
      o->wsep = 6 * o->sc;
      float mwsep = GD_NSEP / 1;
      if (o->wsep < mwsep) o->wsep = mwsep;
      if (adding_only) snl(gdata, o);
      if (is_my_snake) {
        gdata->data.ovxx = o->xx + o->fx;
        gdata->data.ovyy = o->yy + o->fy;
      }

      /* The server position in this packet is one network trip old by the
         time we see it. Draw the head where the server has it now: push it
         forward along its heading by (one-way delay * speed), and account for
         that distance in chl exactly like normal per-frame movement would.
         (The body point pushed above stays at the exact server position.)
         The old code here multiplied speed by etm, which nothing ever sets,
         so it always came out as 0. */
      float csp = net_lead_units(gdata, o);
      float lx = xx;
      float ly = yy;
      if (csp > 0 && is_my_snake && steer_model_on(gdata) && lag_comp_ready()) {
        /* My own head: integrate the path the server head really took since
           this packet, replaying the turns that were already in flight to the
           server (lag_comp.c), rather than guessing a chord from the local
           turn state. */
        float lead_ms = net_lead_ms(gdata, o);
        float up = steer_up_ms(gdata);
        float ldx, ldy;
        lag_comp_lead(glfwGetTime() * 1000.0, up, lead_ms,
                      steer_rate(gdata, o), o->sp / 32.0f, &ldx, &ldy);
        float cap = (float)(HEAD_EXT_MAX - 1) * o->msl;
        float dist = sqrtf(ldx * ldx + ldy * ldy);
        if (dist > cap) {
          ldx *= cap / dist;
          ldy *= cap / dist;
          dist = cap;
        }
        lx += ldx;
        ly += ldy;
        csp = dist;
      } else if (csp > 0) {
        float lead_ang = net_lead_heading(gdata, o);
        lx += cosf(lead_ang) * csp;
        ly += sinf(lead_ang) * csp;
      }
      float ochl = o->chl - 1;
      o->chl = csp / o->msl;
      dx = lx - o->xx;
      dy = ly - o->yy;
      float dchl = o->chl - ochl;
      o->xx = lx;
      o->yy = ly;
      k = o->fpos;
      for (int j = 0; j < GD_EEZ; j++) {
        o->fxs[k] -= dx * gdata->data.xfas[j];
        o->fys[k] -= dy * gdata->data.xfas[j];
        o->fchls[k] -= dchl * gdata->data.xfas[j];
        k++;
        if (k >= GD_EEZ) k = 0;
      }
      o->fx = o->fxs[o->fpos];
      o->fy = o->fys[o->fpos];
      o->fchl = o->fchls[o->fpos];
      o->ftg = GD_EEZ;
      if (is_my_snake) {
        float lvx = gdata->data.view_xx;
        float lvy = gdata->data.view_yy;
        if (gdata->data.follow_view) {
          gdata->data.view_xx = o->xx + o->fx;
          gdata->data.view_yy = o->yy + o->fy;
        }
        float dx = gdata->data.view_xx - gdata->data.ovxx;
        float dy = gdata->data.view_yy - gdata->data.ovyy;
        k = gdata->data.fvpos;
        for (int j = 0; j < GD_VFC; j++) {
          gdata->data.fvxs[k] -= dx * gdata->data.vfas[j];
          gdata->data.fvys[k] -= dy * gdata->data.vfas[j];
          k++;
          if (k >= GD_VFC) k = 0;
        }
        gdata->data.fvtg = GD_VFC;
      }
    }
  } else if (cmd == 'p') {
    gdata->data.wfpr = false;
    /* True round trip: real clock at send vs. real clock now. (The old value,
       ctm - last_ping_mtm, used the per-frame timestamps, so it was always
       rounded up to whole frames.) The menu preview path doesn't stamp
       rt_ping_sent_ms, so it keeps the old formula. */
    float rtt;
    double rt_now = glfwGetTime() * 1000.0;
    if (gdata->data.rt_ping_sent_ms > 0 && rt_now >= gdata->data.rt_ping_sent_ms) {
      /* The pong is only SEEN when the socket is read (once per frame), so
         rt_now is an upper bound on the round trip. The previous read ended
         without it, which makes that moment a lower bound. The middle of the
         two removes the frame-sized bias; if our own frame stalled the window
         is wide and says little, so keep the running estimate inside it. */
      double sent = gdata->data.rt_ping_sent_ms;
      double upper = rt_now - sent;
      double lower = gdata->data.rt_poll_end_ms - sent;
      if (lower < 0) lower = 0;
      if (lower > upper) lower = upper;
      double est;
      if (upper - lower <= 34.0) {
        est = (lower + upper) * 0.5;
      } else if (gdata->data.owd_ms > 0) {
        est = gdata->data.owd_ms * 2.0;
        if (est < lower) est = lower;
        if (est > upper) est = upper;
      } else {
        est = lower;
      }
      rtt = (float)est;
    } else
      rtt = gdata->data.ctm - gdata->data.last_ping_mtm;
    gdata->data.rt_ping_sent_ms = 0;
    gdata->data.pings[gdata->data.cping] = rtt;
    gdata->data.cping = (gdata->data.cping + 1) % PING_SAMPLE_COUNT;
    net_update_owd(gdata, rtt);
    if (gdata->data.lagging) {
      gdata->data.etm *= gdata->data.lag_mult;
      gdata->data.lagging = false;
    }
  } else if (cmd == 'z') {
    gdata->data.real_flux_grd = a[m] << 16 | a[m + 1] << 8 | a[m + 2];
    m += 3;
    int k = gdata->data.flux_grd_pos;
    for (int j = 0; j < GD_FLXC; j++) {
      gdata->data.flux_grds[k] =
          gdata->data.flux_grds[k] +
          (gdata->data.real_flux_grd - gdata->data.flux_grds[k]) *
              gdata->data.flxas[j];
      k++;
      if (k >= GD_FLXC) k = 0;
    }
    gdata->data.flx_tg = GD_FLXC;
  } else if (cmd == 'F') {
    int sx = a[m];
    m++;
    int sy = a[m];
    m++;
    float axx = sx * gdata->data.sector_size;
    float ayy = sy * gdata->data.sector_size;
    float xx, yy;
    int rx, ry;
    int cv;
    float rad;
    int id;
    while (m < alen) {
      cv = a[m];
      m++;
      rx = a[m];
      m++;
      ry = a[m];
      m++;
      xx = axx + rx * gdata->data.ssd256;
      yy = ayy + ry * gdata->data.ssd256;
      rad = a[m] / 5.0f;
      m++;
      id = sx << 24 | sy << 16 | rx << 8 | ry;
      tdarray_push(
          &gdata->data.foods,
          (&(food){.id = id,
                   .cv = cv % NUM_COLOR_GROUPS,
                   .cv2 = GLM_MIN(NUM_FOOD_SIZES - 1, GLM_MAX(0, (int)floorf(NUM_FOOD_SIZES * rad / 16.5f))),
                   .xx = xx,
                   .yy = yy,
                   .rsp = 3,
                   .rad = 1e-5,
                   .sz = rad,
                   .lrrad = 1e-5,
                   .gfr = rand() % 64,
                   .gr = 0.65f + 0.1f * rad,
                   .wsp = (2 * ((float)rand() / RAND_MAX) - 1) * 0.0225f,
                   .sx = sx,
                   .sy = sy}));
    }
  } else if (cmd == 'b' || cmd == 'f') {
    int sx, sy;
    if (dlen >= 5) {
      sx = a[m];
      m++;
      sy = a[m];
      m++;
      gdata->data.lfsx = sx;
      gdata->data.lfsy = sy;
    } else {
      sx = gdata->data.lfsx;
      sy = gdata->data.lfsy;
    }
    int rx = a[m];
    m++;
    int ry = a[m];
    m++;
    float xx = sx * gdata->data.sector_size + rx * gdata->data.ssd256;
    float yy = sy * gdata->data.sector_size + ry * gdata->data.ssd256;
    int id = sx << 24 | sy << 16 | rx << 8 | ry;
    int cv;
    if (dlen == 4 || dlen == 6) {
      cv = a[m];
      m++;
      gdata->data.lfcv = cv;
    } else
      cv = gdata->data.lfcv;
    float rad = a[m] / 5.0f;
    m++;
    tdarray_push(&gdata->data.foods,
                 (&(food){.id = id,
                          .cv = cv % NUM_COLOR_GROUPS,
                          .cv2 = GLM_MIN(NUM_FOOD_SIZES - 1, GLM_MAX(0, (int)floorf(NUM_FOOD_SIZES * rad / 16.5f))),
                          .xx = xx,
                          .yy = yy,
                          .rsp = (cmd == 'b') ? 3 : 1,
                          .rad = 1e-5,
                          .sz = rad,
                          .lrrad = 1e-5,
                          .gfr = rand() % 64,
                          .gr = 0.65f + 0.1f * rad,
                          .wsp = (2 * ((float)rand() / RAND_MAX) - 1) * 0.0225f,
                          .sx = sx,
                          .sy = sy}));
  } else if (cmd == 'c' || cmd == 'C' || cmd == '<') {
    int id;
    int ebid = -1;
    int sx, sy, rx, ry;
    if (cmd == 'c' && dlen == 2 || cmd == '<' && dlen == 4 ||
        cmd == 'C' && dlen == 2) {
      sx = gdata->data.lfvsx;
      sy = gdata->data.lfvsy;
    } else {
      sx = a[m];
      m++;
      sy = a[m];
      m++;
      gdata->data.lfvsx = sx;
      gdata->data.lfvsy = sy;
    }
    rx = a[m];
    m++;
    ry = a[m];
    m++;
    id = sx << 24 | sy << 16 | rx << 8 | ry;
    if (cmd == '<') {
      ebid = a[m] << 8 | a[m + 1];
      m += 2;
      gdata->data.lfesid = ebid;
    } else if (cmd == 'C')
      ebid = gdata->data.lfesid;

    int cm1 = (int)tdarray_length(gdata->data.foods) - 1;
    for (int i = cm1; i >= 0; i--) {
      food* fo = gdata->data.foods + i;
      if (fo->id == id) {
        fo->eaten = true;
        if (ebid >= 0) {
          fo->ebid = ebid;
          fo->eaten_fr = 0;
        } else {
          if (i != cm1) {
            gdata->data.foods[i] = gdata->data.foods[cm1];
          }
          tdarray_pop(gdata->data.foods);
          cm1--;
        }
        id = -1;
        break;
      }
    }
  } else if (cmd == 'w') {
    int xx = a[m];
    m++;
    int yy = a[m];
    m++;

    int cm1 = (int)tdarray_length(gdata->data.foods) - 1;
    for (int i = cm1; i >= 0; i--) {
      food* fo = gdata->data.foods + i;
      if (fo->sx == xx)
        if (fo->sy == yy) {
          if (i != cm1) {
            gdata->data.foods[i] = gdata->data.foods[cm1];
          }
          tdarray_pop(gdata->data.foods);
          cm1--;
        }
    }
  } else if (cmd == 'j') {
    int id = a[m] << 8 | a[m + 1];
    m += 2;
    float xx = 1 + (a[m] << 8 | a[m + 1]) * 3;
    m += 2;
    float yy = 1 + (a[m] << 8 | a[m + 1]) * 3;
    m += 2;
    prey* pr = NULL;
    int preys_len = tdarray_length(gdata->data.preys);
    for (int i = preys_len - 1; i >= 0; i--) {
      if (gdata->data.preys[i].id == id) {
        pr = gdata->data.preys + i;
        break;
      }
    }
    if (pr) {
      float csp = pr->sp * (gdata->data.etm / 8) / 4;
      csp *= gdata->data.lag_mult;
      float ox = pr->xx;
      float oy = pr->yy;
      if (dlen == 15) {
        pr->dir = a[m] - 48;
        m++;
        pr->ang =
            (a[m] << 16 | a[m + 1] << 8 | a[m + 2]) * 2 * PI / 16777215.0f;
        m += 3;
        pr->wang =
            (a[m] << 16 | a[m + 1] << 8 | a[m + 2]) * 2 * PI / 16777215.0f;
        m += 3;
        pr->sp = (a[m] << 8 | a[m + 1]) / 1E3;
        m += 2;
      } else if (dlen == 11) {
        pr->ang =
            (a[m] << 16 | a[m + 1] << 8 | a[m + 2]) * 2 * PI / 16777215.0f;
        m += 3;
        pr->sp = (a[m] << 8 | a[m + 1]) / 1E3;
        m += 2;
      } else if (dlen == 12) {
        pr->dir = a[m] - 48;
        m++;
        pr->wang =
            (a[m] << 16 | a[m + 1] << 8 | a[m + 2]) * 2 * PI / 16777215.0f;
        m += 3;
        pr->sp = (a[m] << 8 | a[m + 1]) / 1E3;
        m += 2;
      } else if (dlen == 13) {
        pr->dir = a[m] - 48;
        m++;
        pr->ang =
            (a[m] << 16 | a[m + 1] << 8 | a[m + 2]) * 2 * PI / 16777215.0f;
        m += 3;
        pr->wang =
            (a[m] << 16 | a[m + 1] << 8 | a[m + 2]) * 2 * PI / 16777215.0f;
        m += 3;
      } else if (dlen == 9) {
        pr->ang =
            (a[m] << 16 | a[m + 1] << 8 | a[m + 2]) * 2 * PI / 16777215.0f;
        m += 3;
      } else if (dlen == 10) {
        pr->dir = a[m] - 48;
        m++;
        pr->wang =
            (a[m] << 16 | a[m + 1] << 8 | a[m + 2]) * 2 * PI / 16777215.0f;
        m += 3;
      } else if (dlen == 8) {
        pr->sp = (a[m] << 8 | a[m + 1]) / 1E3;
        m += 2;
      }
      pr->xx = xx + cosf(pr->ang) * csp;
      pr->yy = yy + sinf(pr->ang) * csp;
      float dx = pr->xx - ox;
      float dy = pr->yy - oy;
      int k = pr->fpos;
      for (int j = 0; j < GD_EEZ; j++) {
        pr->fxs[k] -= dx * gdata->data.xfas[j];
        pr->fys[k] -= dy * gdata->data.xfas[j];
        k++;
        if (k >= GD_EEZ) k = 0;
      }
      pr->fx = pr->fxs[pr->fpos];
      pr->fy = pr->fys[pr->fpos];
      pr->ftg = GD_EEZ;
    }
  } else if (cmd == 'y') {
    int id = a[m] << 8 | a[m + 1];
    m += 2;
    if (dlen == 2) {
      int preys_len = tdarray_length(gdata->data.preys);
      for (int i = preys_len - 1; i >= 0; i--) {
        prey* pr = gdata->data.preys + i;
        if (pr->id == id) {
          tdarray_remove(gdata->data.preys, i);
          break;
        }
      }
    }
    else if (dlen == 4) {
      int ebid = a[m] << 8 | a[m + 1];
      m += 2;
      int preys_len = tdarray_length(gdata->data.preys);
      for (int i = preys_len - 1; i >= 0; i--) {
        prey* pr = gdata->data.preys + i;
        if (pr->id == id) {
          pr->eaten = true;
          pr->ebid = ebid;
          if (get_snake(gdata, ebid))
            pr->eaten_fr = 0;
          else {
            tdarray_remove(gdata->data.preys, i);
          }
          break;
        }
      }
    } else {
      int cv = a[m];
      m++;
      float xx = (a[m] << 16 | a[m + 1] << 8 | a[m + 2]) / 5.0f;
      m += 3;
      float yy = (a[m] << 16 | a[m + 1] << 8 | a[m + 2]) / 5.0f;
      m += 3;
      float rad = a[m] / 5.0f;
      m++;
      int dir = a[m] - 48;
      m++;
      float wang =
          (a[m] << 16 | a[m + 1] << 8 | a[m + 2]) * 2 * PI / 16777215.0f;
      m += 3;
      float ang =
          (a[m] << 16 | a[m + 1] << 8 | a[m + 2]) * 2 * PI / 16777215.0f;
      m += 3;
      float speed = (a[m] << 8 | a[m + 1]) / 1E3;
      m += 2;

      tdarray_push(&gdata->data.preys, (&(prey){
        .id = id,
        .xx = xx,
        .yy = yy,
        .rad = 1e-5,
        .sz = rad,
        .cv = cv % NUM_COLOR_GROUPS,
        .dir = dir,
        .wang = wang,
        .ang = ang,
        .sp = speed,
        .gfr = rand() % 64,
        .gr = 0.5f + ((float)rand() / (float)RAND_MAX) * 0.15f + 0.1f * 6,
        .cv2 = GLM_MIN(NUM_PREY_SIZES - 1, GLM_MAX(0, (int)floorf(NUM_PREY_SIZES * rad / 9)))
      }));
    }
  } else if (cmd == 'M') {
    int sz = a[m] << 8 | a[m + 1];
    m += 2;
    if (sz > MAX_MINIMAP_SIZE) sz = MAX_MINIMAP_SIZE;
    if (gdata->data.mmsz != sz) gdata->data.mmsz = sz;

    for (int row = 0; row < gdata->data.mmsz; row++)
      memset(gdata->data.mm_data + row * MAX_MINIMAP_SIZE, 0, gdata->data.mmsz);

    int i;
    int k = 0;
    int xx = gdata->data.mmsz - 1;
    int yy = gdata->data.mmsz - 1;
    while (m < alen) {
      if (yy < 0) break;
      k = a[m++];
      if (k >= 128) {
        if (k == 255)
          k = 126 * a[m++];
        else
          k -= 128;
        for (i = 0; i < k; i++) {
          xx--;
          if (xx < 0) {
            xx = gdata->data.mmsz - 1;
            yy--;
            if (yy < 0) break;
          }
        }
      } else
        for (i = 0; i < 7; i++) {
          if ((k & gdata->u_m[i]) > 0) {
            gdata->data.mm_data[yy * MAX_MINIMAP_SIZE + xx] = 255;
          }
          xx--;
          if (xx < 0) {
            xx = gdata->data.mmsz - 1;
            yy--;
            if (yy < 0) break;
          }
        }
    }
    if (!gdata->data.mmgad) {
      gdata->data.mmgad = true;
    }
  } else if (cmd == 'V') {
    int i;
    int j;
    int k = 0;
    int xx = gdata->data.mmsz - 1;
    int yy = gdata->data.mmsz - 1;
    while (m < alen) {
      if (yy < 0) break;
      k = a[m++];
      if (k >= 128) {
        if (k == 255)
          k = 126 * a[m++];
        else
          k -= 128;
        for (i = 0; i < k; i++) {
          xx--;
          if (xx < 0) {
            xx = gdata->data.mmsz - 1;
            yy--;
            if (yy < 0) break;
          }
        }
      } else
        for (i = 0; i < 7; i++) {
          if ((k & gdata->u_m[i]) > 0) {
            j = yy * MAX_MINIMAP_SIZE + xx;
            if (gdata->data.mm_data[j] == 255) {
              gdata->data.mm_data[j] = 0;
            } else {
              gdata->data.mm_data[j] = 255;
            }
          }
          xx--;
          if (xx < 0) {
            xx = gdata->data.mmsz - 1;
            yy--;
            if (yy < 0) break;
          }
        }
    }
  } else if (cmd == 'l') {
    /* Snapshot of the previous list, used below to work out which snakes
       moved up / down (rank arrows + slide animation in ui_overlay.c). */
    const bool lb_had_prev = gdata->data.gotlb;
    const int lb_old_pos = gdata->data.lb_pos;
    struct {
      char nick[MAX_NICKNAME_LEN + 1];
      int cv;
    } lb_old[NUM_LEADERBOARD_ENTRIES];
    for (int i = 0; i < NUM_LEADERBOARD_ENTRIES; ++i) {
      memcpy(lb_old[i].nick, gdata->data.lb.entries[i].nickname,
             sizeof lb_old[i].nick);
      lb_old[i].cv = gdata->data.lb.entries[i].cv;
    }

    gdata->data.gotlb = true;

    gdata->data.lb_pos = a[m];
    int pos = 0;
    m++;
    gdata->data.rank = a[m] << 8 | a[m + 1];
    m += 2;
    gdata->data.slither_count = a[m] << 8 | a[m + 1];
    m += 2;

    while (m < alen) {
      pos++;
      int sct = a[m] << 8 | a[m + 1];
      m += 2;
      float fam = (a[m] << 16 | a[m + 1] << 8 | a[m + 2]) / 16777215.0f;
      m += 3;
      gdata->data.lb.entries[pos - 1].score = (int) floorf((gdata->data.fpsls[sct] + fam / gdata->data.fmlts[sct] - 1) * 15 - 5) / 1;
      gdata->data.lb.entries[pos - 1].cv = a[m] % 9;
      m++;
      int nl = a[m];
      m++;
      if (gdata->data.lb_pos == pos) {
        memcpy(gdata->data.lb.entries[pos - 1].nickname, usrs->nickname, MAX_NICKNAME_LEN + 1);
      } else {
        char nk[MAX_NICKNAME_LEN + 1] = {0};
        size_t cp_len = GLM_MIN(nl, MAX_NICKNAME_LEN);
        memcpy(gdata->data.lb.entries[pos - 1].nickname, a + m, cp_len);
        gdata->data.lb.entries[pos - 1].nickname[cp_len] = '\0';
      }
      m += nl;
    }

    /* Rank-change tracking. A snake is matched between the old and new list
       by nickname + skin colour, but only when that pair is unique in both
       (empty / duplicate names would give wrong arrows, so those rows are
       left as "unknown"). Our own row is matched by our rank instead. */
    for (int i = 0; i < NUM_LEADERBOARD_ENTRIES; ++i)
      gdata->data.lb_old_idx[i] = -1;
    if (lb_had_prev) {
      const int cnt = pos < NUM_LEADERBOARD_ENTRIES ? pos : NUM_LEADERBOARD_ENTRIES;
      for (int i = 0; i < cnt; ++i) {
        if (gdata->data.lb_pos == i + 1) {
          if (lb_old_pos > 0 && lb_old_pos <= NUM_LEADERBOARD_ENTRIES)
            gdata->data.lb_old_idx[i] = lb_old_pos - 1;
          continue;
        }
        const char* nk = gdata->data.lb.entries[i].nickname;
        const int cv = gdata->data.lb.entries[i].cv;
        if (!nk[0]) continue;
        int new_cnt = 0, old_cnt = 0, old_j = -1;
        for (int k = 0; k < cnt; ++k)
          if (gdata->data.lb.entries[k].cv == cv &&
              strcmp(gdata->data.lb.entries[k].nickname, nk) == 0)
            new_cnt++;
        for (int k = 0; k < NUM_LEADERBOARD_ENTRIES; ++k)
          if (lb_old[k].cv == cv && strcmp(lb_old[k].nick, nk) == 0) {
            old_cnt++;
            old_j = k;
          }
        if (new_cnt == 1 && old_cnt == 1) gdata->data.lb_old_idx[i] = old_j;
      }
    }
    gdata->data.lb_serial++;
  } else if (cmd == 'k') {
    /* Battledome-type servers append our snake id (2 bytes) and the
       server's kill counter (3 bytes) -- the number NTL shows. Plain
       servers send a bare 'k'. */
    if (dlen >= 5 && ((a[1] << 8) | a[2]) == gdata->data.snake_id) {
      gdata->data.bd_k_counter = (a[3] << 16) | (a[4] << 8) | a[5];
      gdata->data.bd_k_valid = true;
      gdata->data.bd_k_serial++;
    }
    gdata->data.kills++;
    if (!gdata->preview_active) {
      lifetime_stats_add_kill();
      lifetime_stats_note_match_kills(gdata->data.kills);
    }
  } else if (cmd == 'v') {
    gdata->data.follow_view = false;
    gdata->data.lview_xx = gdata->data.view_xx;
    gdata->data.lview_yy = gdata->data.view_yy;

    /* Don't let a hidden background-preview snake (Settings / Controls
       screen) bump the player's real lifetime stats. */
    if (!gdata->preview_active) {
      usrs->kills = gdata->data.kills;
      usrs->score = gdata->data.score;
      usrs->play_time = gdata->data.play_etm;
      if (gdata->data.score > usrs->best_length)
        usrs->best_length = gdata->data.score;

      save_user_settings(usrs);
      lifetime_stats_save_if_dirty();
    }

    if (usrs->instant_restart) {
      gdata->restart_req = true;
      c->is_closing = true;
    } else if (!gdata->preview_active && !gdata->death_pending) {
      /* Start the short, fixed death delay instead of immediately closing
         the connection (see the field comment in game_data.h) -- the
         death popup itself appears once that delay elapses (loop.c) and
         is what actually closes the connection, once the player picks
         Lobby or Restart. */
      gdata->death_pending = true;
      gdata->death_anim_start = glfwGetTime();
    }
  }
}

/* How far the current join attempt got: 0 = TCP only, 1 = WebSocket open,
   2 = server has sent us data. Used only to explain a failed join. */
static int s_join_stage = 0;

void server_callback(struct mg_connection* c, int ev, void* ev_data) {
  tenv* env = c->fn_data;
  tuser_data* usr = env->usr;
  tcontext* ctx = env->ctx;
  game_data* gdata = &usr->gdata;

  /* Guards against a rare handover race: the background-preview system
     (see game/bg_preview.c) can be in the middle of closing its own
     hidden connection at the exact moment the player hits "Play" and a
     brand new real connection takes over gdata->connection. Events from
     any connection that isn't the one currently tracked are stale —
     let mongoose finish closing them without touching shared game
     state that now belongs to the real session. */
  if (gdata->connection != NULL && c != gdata->connection) {
    if (ev == MG_EV_ERROR || ev == MG_EV_CLOSE) c->is_closing = true;
    return;
  }

  if (ev == MG_EV_CONNECT) {
    set_tcp_nodelay(c);
  } else if (ev == MG_EV_OPEN) {
    s_join_stage = 0;
    DLOG("conn: TCP connected");
    printf("Connection opened\n");
  } else if (ev == MG_EV_WS_OPEN) {
    s_join_stage = 1;
    DLOG("conn: WebSocket opened!");
    printf("Connection established\n");
    set_tcp_nodelay(c);

    mg_ws_send(c, (uint8_t[]){1}, 1, WEBSOCKET_OP_BINARY);
    mg_ws_send(c, (uint8_t[]){'c', 0}, 2, WEBSOCKET_OP_BINARY);
  } else if (ev == MG_EV_WS_MSG) {
    struct mg_ws_message* msg = (struct mg_ws_message*)ev_data;
    uint8_t* a = (uint8_t*)msg->data.buf;
    int m = 0;
    if (s_join_stage < 2) s_join_stage = 2;
    if (a[m] < 32) {
      int l = msg->data.len;
      while (m < l) {
        int len;
        if (a[m] < 32) {
          len = a[m] << 8 | a[m + 1];
          m += 2;
        } else {
          len = a[m] - 32;
          m++;
        }
        uint8_t* a2 = a + m;
        got_packet(env, a2, len);
        m += len;
      }
    } else {
      uint8_t* a2 = a + m;
      int len = msg->data.len - m;
      got_packet(env, a2, len);
    }
  } else if (ev == MG_EV_ERROR) {
    DLOG("conn error: %s", (char*)ev_data);
    printf("Connection error: %s, closing connection...\n", (char*)ev_data);
    if (!gdata->preview_active && !gdata->conn_fail[0])
      snprintf(gdata->conn_fail, sizeof gdata->conn_fail,
               "Connection error: %s", (char*)ev_data);
    c->is_closing = true;
  } else if (ev == MG_EV_CLOSE) {
    DLOG("conn closed");
    printf("Connection closed\n");
    if (!gdata->preview_active && gdata->conn != CONNECTED &&
        !gdata->conn_fail[0])
      snprintf(gdata->conn_fail, sizeof gdata->conn_fail,
               s_join_stage == 0
                   ? "Server refused the connection (no WebSocket handshake)"
               : s_join_stage == 1
                   ? "Server closed right after connecting (sent nothing)"
                   : "Server dropped you after the handshake (spawn rejected)");
    gdata->closed = true;
  }
}
