#include "ntl_team.h"
#include "../user.h"
#include "../external/mongoose.h"
#include "global_chat.h"
#include "ntl_tags.h"
#include "target_mark.h"
#include "ntl_emoji.h"
#include "ntl_fonts.h"
#ifdef ANDROID
#include "../android_jni.h"
#endif
#include "ui_overlay.h"
#include "thermite/jsr_network.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <ctype.h>
#include <strings.h>
#include <math.h>
#ifdef ANDROID
#include "../android_glfw_shim.h"
#endif

#include "../ui/crystal_theme.h"
#include "../ui/lobby_bg.h"
#include "../ui/settings.h"
#include <time.h>

#ifndef IM_COL32
#define IM_COL32(R,G,B,A) crystal_tint_u32((((ImU32)(A)<<24)|((ImU32)(B)<<16)|((ImU32)(G)<<8)|((ImU32)(R))))
#endif
#ifndef M_PI
#define M_PI 3.14159265358979323846
#endif
#define NTL_MAX_TEAM 64
#define NTL_URL_MAX 2048
#define NTL_POLL_SECONDS 1.0
#define NTL_RETRY_BASE_SECONDS 1.0
#define NTL_RETRY_MAX_SECONDS 6.0
#define NTL_REQUEST_TIMEOUT_SECONDS 7.0
#define NTL_CONNECTED_GRACE_SECONDS 35.0
#define NTL_CHAT_HISTORY_MAX 80
#define NTL_CHAT_SNAPSHOT_MAX 1024

typedef struct {
  char nick[64], msg[NTL_CHAT_SNAPSHOT_MAX], srv[64], dt[128];
  float x, y;
  int sid, score, rank;
  bool sos;       /* teammate has SOS on (if the feed reports it)  */
  int ping, fps;  /* -1 = not reported by the feed                 */
} ntl_member;
typedef struct {
  struct mg_mgr mgr;
  struct mg_connection *request_conn;
  bool ready, request_active;
  double next_poll, request_started, last_success;
  ntl_member members[NTL_MAX_TEAM]; int count;
  char pending_msg[256];
  char inflight_msg[256];
  char input[256]; bool chat_open; bool players_open;
  char request_path[NTL_URL_MAX]; int last_http_status; bool last_request_ok;
  bool invalid_keys; /* server refused this auth key: stop asking */
  int consecutive_failures;
  struct { char nick[64], text[256]; double time; unsigned long seq; bool own; } history[NTL_CHAT_HISTORY_MAX];
  int history_count, history_start;
  char profile_name[MAX_NTL_TEAM_NAME + 1];
  bool chat_restore_size;
  float chat_x, chat_y, chat_w, chat_h;
  float players_x, players_y, players_w, players_h;
  bool layout_dirty;
  struct {
    char key[96];
    char msg[NTL_CHAT_SNAPSHOT_MAX];
  } seen[NTL_MAX_TEAM];
  int seen_count; bool scroll_chat_bottom;
  bool feed_baselined;
  bool select_chat_tab;
  char active_team_id[96];
  char active_auth_key[96];
  char request_team_id[96];
  char request_auth_key[96];
  char request_client_id[9];
  char last_sent_text[256];
  double last_sent_time;
  char last_nickname[MAX_NICKNAME_LEN + 1];
  char last_presence_server[MAX_IPV4_LEN + 1];
  bool last_presence_playing;
  /* Team dot UI: "already taken" notice, custom emoji box. */
  char dup_name[40];
  double dup_until;
  char emoji_input[24];
  int emoji_status; /* 0 none, 1 applied, 2 not in list */
  long total_msgs, seen_total; /* unread badge on the collapsed chat pill */
  int adjust; /* ntl_chat_adjust_mode (any non-NONE = edit layout) */

  /* ---- chat box UI state (v2.39) ---- */
  unsigned long msg_seq;       /* sequence number of the newest message      */
  unsigned long last_seen_seq; /* newest message the player has been shown   */
  bool viewing;                /* chat list was on screen last frame         */
  bool div_active, div_scroll; /* NEW MESSAGES line                          */
  unsigned long div_after;     /* line sits before the first seq > div_after */
  int box_view;                /* 0 = chat, 1 = options                      */
  bool players_edit;           /* move / resize the players box in-game      */
  int drag_kind;               /* 1 chat move, 2 chat resize, 3 players move,
                                  4 players resize, 5 pill move              */
  bool drag_moved;
  ImVec2 drag_pos0, drag_size0;
  /* SOS */
  /* previous feed snapshot, to spot who just turned SOS on / who just joined */
  char prev_nick[NTL_MAX_TEAM][64];
  bool prev_sos[NTL_MAX_TEAM];
  int prev_n;
  bool beep_sos, beep_player, beep_chat; /* copied from settings each frame */
  double chat_beep_t;
  double sos_msg_until;        /* banner for an "SOS" chat message           */
  char sos_msg_name[64];
  double sos_beep_t;
  bool jump_show;              /* "N new messages" bar was showing          */
  int open_grace;              /* frames to wait before trusting at_bottom   */
} ntl_state;
static ntl_state S;

static float ntl_clampf(float v, float lo, float hi) {
  if (hi < lo) hi = lo;
  return v < lo ? lo : (v > hi ? hi : v);
}
static bool ntl_feed_is_fresh(void);
static void ntl_sos_alert_beep(void);
static void ntl_play_sound(int id);
static bool ntl_msg_is_sos(const char *t);
static void ntl_queue_message(const user_settings *us);
static const char *ntl_clean_name(const char *name);
static void ntl_reset_feed(bool clear_history);
static void ntl_ensure_client_id(user_settings *us);
static void ntl_schedule_retry(double now);
static size_t ntl_append_utf8(char *out, size_t cap, size_t n,
                              unsigned int cp);

static void urlenc(char *out,size_t cap,const char *in){size_t n=0;for(;*in&&n+4<cap;in++){unsigned char c=*in;if(isalnum(c)||c=='-'||c=='_'||c=='.'||c=='~')out[n++]=c;else{snprintf(out+n,cap-n,"%%%02X",c);n+=3;}}out[n]=0;}
static int ntl_hex_value(char c) {
  if (c >= '0' && c <= '9') return c - '0';
  if (c >= 'a' && c <= 'f') return 10 + c - 'a';
  if (c >= 'A' && c <= 'F') return 10 + c - 'A';
  return -1;
}

static bool field_str(const char *a, const char *b, const char *key,
                      char *out, size_t cap) {
  if (!out || cap == 0) return false;
  out[0] = 0;

  char pattern[64];
  snprintf(pattern, sizeof pattern, "\"%s\"", key);
  const char *q = strstr(a, pattern);
  if (!q || q >= b) return false;

  q = strchr(q, ':');
  if (!q || q >= b) return false;
  q++;
  while (q < b && isspace((unsigned char)*q)) q++;
  if (q >= b || *q != '"') return false;
  q++;

  size_t n = 0;
  while (q < b && *q != '"') {
    if (*q != '\\') {
      if (n + 1 >= cap) break;
      out[n++] = *q++;
      continue;
    }

    q++;
    if (q >= b) break;
    char esc = *q++;

    if (esc == 'u') {
      if (q + 4 > b) continue;
      int h0 = ntl_hex_value(q[0]);
      int h1 = ntl_hex_value(q[1]);
      int h2 = ntl_hex_value(q[2]);
      int h3 = ntl_hex_value(q[3]);
      if (h0 < 0 || h1 < 0 || h2 < 0 || h3 < 0) continue;

      unsigned int cp =
          (unsigned int)((h0 << 12) | (h1 << 8) | (h2 << 4) | h3);
      q += 4;

      if (cp >= 0xd800 && cp <= 0xdbff && q + 6 <= b &&
          q[0] == '\\' && q[1] == 'u') {
        int l0 = ntl_hex_value(q[2]);
        int l1 = ntl_hex_value(q[3]);
        int l2 = ntl_hex_value(q[4]);
        int l3 = ntl_hex_value(q[5]);
        if (l0 >= 0 && l1 >= 0 && l2 >= 0 && l3 >= 0) {
          unsigned int low =
              (unsigned int)((l0 << 12) | (l1 << 8) | (l2 << 4) | l3);
          if (low >= 0xdc00 && low <= 0xdfff) {
            cp = 0x10000u + ((cp - 0xd800u) << 10) + (low - 0xdc00u);
            q += 6;
          }
        }
      }

      size_t next = ntl_append_utf8(out, cap, n, cp);
      if (next == n) break;
      n = next;
      continue;
    }

    char decoded = esc;
    switch (esc) {
      case '"': decoded = '"'; break;
      case '\\': decoded = '\\'; break;
      case '/': decoded = '/'; break;
      case 'b': decoded = '\b'; break;
      case 'f': decoded = '\f'; break;
      case 'n': decoded = '\n'; break;
      case 'r': decoded = '\r'; break;
      case 't': decoded = '\t'; break;
      default: break;
    }
    if (n + 1 >= cap) break;
    out[n++] = decoded;
  }

  out[n] = 0;
  return true;
}
/* "key": true / false / "true" / 1 -> 1, anything else present -> 0,
 * absent -> -1. */
static int field_bool(const char *a, const char *b, const char *key) {
  char pattern[64];
  snprintf(pattern, sizeof pattern, "\"%s\"", key);
  const char *q = strstr(a, pattern);
  if (!q || q >= b) return -1;
  q = strchr(q, ':');
  if (!q || q >= b) return -1;
  q++;
  while (q < b && (isspace((unsigned char)*q) || *q == '"')) q++;
  if (q >= b) return -1;
  return (*q == 't' || *q == 'T' || *q == '1') ? 1 : 0;
}
static double field_num(const char *a, const char *b, const char *key, double fallback) {
  char pattern[64];
  snprintf(pattern, sizeof pattern, "\"%s\"", key);

  const char *q = strstr(a, pattern);
  if (!q || q >= b) return fallback;

  q = strchr(q, ':');
  if (!q || q >= b) return fallback;
  q++;

  while (q < b && isspace((unsigned char)*q)) q++;
  if (q >= b) return fallback;

  /* The endpoint can serialize numeric fields as JSON strings. Accept both
     normal JSON numbers and quoted numeric strings. */
  if (*q == '\"') {
    q++;
    while (q < b && isspace((unsigned char)*q)) q++;
  }

  char *endptr = NULL;
  double value = strtod(q, &endptr);
  if (endptr == q || endptr > b) return fallback;
  return value;
}
static size_t ntl_append_utf8(char *out, size_t cap, size_t n,
                              unsigned int cp) {
  if (cp <= 0x7f) {
    if (n + 1 < cap) out[n++] = (char)cp;
  } else if (cp <= 0x7ff) {
    if (n + 2 < cap) {
      out[n++] = (char)(0xc0 | (cp >> 6));
      out[n++] = (char)(0x80 | (cp & 0x3f));
    }
  } else if (cp <= 0xffff && !(cp >= 0xd800 && cp <= 0xdfff)) {
    if (n + 3 < cap) {
      out[n++] = (char)(0xe0 | (cp >> 12));
      out[n++] = (char)(0x80 | ((cp >> 6) & 0x3f));
      out[n++] = (char)(0x80 | (cp & 0x3f));
    }
  } else if (cp <= 0x10ffff) {
    if (n + 4 < cap) {
      out[n++] = (char)(0xf0 | (cp >> 18));
      out[n++] = (char)(0x80 | ((cp >> 12) & 0x3f));
      out[n++] = (char)(0x80 | ((cp >> 6) & 0x3f));
      out[n++] = (char)(0x80 | (cp & 0x3f));
    }
  }
  return n;
}

/* NTL stores a browser-style message snapshot per client. Keep line breaks
   while decoding so a snapshot containing several queued messages can be
   compared with the previous snapshot without losing any intermediate text. */
static void ntl_decode_chat_snapshot(char *text, size_t cap) {
  if (!text || cap == 0) return;

  char out[NTL_CHAT_SNAPSHOT_MAX];
  size_t n = 0;
  bool last_space = true;
  const char *p = text;

  while (*p && n + 1 < sizeof out) {
    unsigned int cp = 0;
    size_t consumed = 0;
    bool line_break = false;

    if (!strncmp(p, "&nbsp;", 6)) { cp = ' '; consumed = 6; }
    else if (!strncmp(p, "&nbsp", 5)) { cp = ' '; consumed = 5; }
    else if (!strncmp(p, "&#160;", 6)) { cp = ' '; consumed = 6; }
    else if (!strncmp(p, "&amp;", 5)) { cp = '&'; consumed = 5; }
    else if (!strncmp(p, "&lt;", 4)) { cp = '<'; consumed = 4; }
    else if (!strncmp(p, "&gt;", 4)) { cp = '>'; consumed = 4; }
    else if (!strncmp(p, "&quot;", 6)) { cp = '"'; consumed = 6; }
    else if (!strncmp(p, "&#39;", 5) || !strncmp(p, "&apos;", 6)) {
      cp = '\'';
      consumed = p[1] == '#' ? 5 : 6;
    } else if (!strncmp(p, "<br>", 4) || !strncmp(p, "<BR>", 4)) {
      consumed = 4;
      line_break = true;
    } else if (!strncmp(p, "<br/>", 5) || !strncmp(p, "<BR/>", 5)) {
      consumed = 5;
      line_break = true;
    } else if (!strncmp(p, "<br />", 6) || !strncmp(p, "<BR />", 6)) {
      consumed = 6;
      line_break = true;
    } else if (p[0] == '&' && p[1] == '#') {
      const char *q = p + 2;
      int base = 10;
      if (*q == 'x' || *q == 'X') { base = 16; q++; }
      char *endptr = NULL;
      unsigned long value = strtoul(q, &endptr, base);
      if (endptr != q && *endptr == ';' && value <= 0x10ffffUL) {
        cp = (unsigned int)value;
        consumed = (size_t)(endptr - p) + 1;
      }
    }

    if (consumed) {
      p += consumed;
      if (line_break) {
        while (n > 0 && out[n - 1] == ' ') n--;
        if (n > 0 && out[n - 1] != '\n' && n + 1 < sizeof out)
          out[n++] = '\n';
        last_space = true;
        continue;
      }
      if (cp == 0xa0 || cp == '\r' || cp == '\t') cp = ' ';
      if (cp == '\n') {
        while (n > 0 && out[n - 1] == ' ') n--;
        if (n > 0 && out[n - 1] != '\n' && n + 1 < sizeof out)
          out[n++] = '\n';
        last_space = true;
      } else if (cp == ' ') {
        if (!last_space && n + 1 < sizeof out) out[n++] = ' ';
        last_space = true;
      } else {
        size_t next = ntl_append_utf8(out, sizeof out, n, cp);
        if (next == n) break;
        n = next;
        last_space = false;
      }
      continue;
    }

    unsigned char c = (unsigned char)*p++;
    if (c == '\n') {
      while (n > 0 && out[n - 1] == ' ') n--;
      if (n > 0 && out[n - 1] != '\n' && n + 1 < sizeof out)
        out[n++] = '\n';
      last_space = true;
    } else if (c == '\r' || c == '\t' || c == ' ') {
      if (!last_space && n + 1 < sizeof out) out[n++] = ' ';
      last_space = true;
    } else {
      out[n++] = (char)c;
      last_space = false;
    }
  }

  while (n > 0 && (out[n - 1] == ' ' || out[n - 1] == '\n')) n--;
  out[n] = 0;
  strncpy(text, out, cap - 1);
  text[cap - 1] = 0;
}

static void ntl_normalize_chat_text(char *text, size_t cap) {
  if (!text || cap == 0) return;

  char decoded[NTL_CHAT_SNAPSHOT_MAX];
  strncpy(decoded, text, sizeof decoded - 1);
  decoded[sizeof decoded - 1] = 0;
  ntl_decode_chat_snapshot(decoded, sizeof decoded);

  size_t n = 0;
  bool last_space = true;
  for (const unsigned char *p = (const unsigned char *)decoded;
       *p && n + 1 < cap; ++p) {
    if (*p == '\n' || *p == '\r' || *p == '\t' || *p == ' ') {
      if (!last_space) text[n++] = ' ';
      last_space = true;
    } else {
      text[n++] = (char)*p;
      last_space = false;
    }
  }
  while (n > 0 && text[n - 1] == ' ') n--;
  text[n] = 0;
}

static void add_history(const char *nick, const char *text) {
  if (!text || !text[0]) return;

  char clean_text[256];
  strncpy(clean_text, text, sizeof clean_text - 1);
  clean_text[sizeof clean_text - 1] = 0;
  ntl_normalize_chat_text(clean_text, sizeof clean_text);
  if (!clean_text[0]) return;

  char clean_nick[64];
  const char *display_name = ntl_clean_name(nick);
  strncpy(clean_nick, display_name && display_name[0] ? display_name : "Player",
          sizeof clean_nick - 1);
  clean_nick[sizeof clean_nick - 1] = 0;
  ntl_normalize_chat_text(clean_nick, sizeof clean_nick);
  if (!clean_nick[0]) strcpy(clean_nick, "Player");

  int idx;
  if (S.history_count < NTL_CHAT_HISTORY_MAX) {
    idx = (S.history_start + S.history_count) % NTL_CHAT_HISTORY_MAX;
    S.history_count++;
  } else {
    idx = S.history_start;
    S.history_start = (S.history_start + 1) % NTL_CHAT_HISTORY_MAX;
  }
  strncpy(S.history[idx].nick, clean_nick, sizeof S.history[idx].nick - 1);
  S.history[idx].nick[sizeof S.history[idx].nick - 1] = 0;
  strncpy(S.history[idx].text, clean_text, sizeof S.history[idx].text - 1);
  S.history[idx].text[sizeof S.history[idx].text - 1] = 0;
  S.history[idx].time = mg_millis() / 1000.0;
  S.history[idx].seq = ++S.msg_seq;
  S.history[idx].own = S.last_nickname[0] && !strcmp(clean_nick, S.last_nickname);
  S.total_msgs++;
  if (!S.history[idx].own) {
    if (ntl_msg_is_sos(clean_text)) {
      S.sos_msg_until = mg_millis() / 1000.0 + 30.0;
      snprintf(S.sos_msg_name, sizeof S.sos_msg_name, "%s", clean_nick);
      ntl_sos_alert_beep();
    } else if (S.beep_chat) {
      double t = mg_millis() / 1000.0;
      if (t - S.chat_beep_t > 0.25) {
        S.chat_beep_t = t;
        ntl_play_sound(2);
      }
    }
  }
}

static void ntl_message_key(const char *nick, char *out, size_t cap) {
  if (!out || cap == 0) return;
  out[0] = 0;
  if (!nick) return;

  bool has_client_id = strlen(nick) >= 8;
  for (int i = 0; has_client_id && i < 8; ++i)
    has_client_id = isxdigit((unsigned char)nick[i]) != 0;

  if (has_client_id) {
    size_t n = cap > 9 ? 8 : cap - 1;
    for (size_t i = 0; i < n; ++i)
      out[i] = (char)tolower((unsigned char)nick[i]);
    out[n] = 0;
  } else {
    strncpy(out, nick, cap - 1);
    out[cap - 1] = 0;
  }
}

static int seen_index_for(const char *nick) {
  char key[96];
  ntl_message_key(nick, key, sizeof key);
  for (int i = 0; i < S.seen_count; ++i)
    if (!strcmp(S.seen[i].key, key)) return i;
  return -1;
}

static const char *seen_message_for(const char *nick) {
  int index = seen_index_for(nick);
  return index >= 0 ? S.seen[index].msg : NULL;
}

static void remember_message(const char *nick, const char *msg) {
  char key[96];
  ntl_message_key(nick, key, sizeof key);
  int index = seen_index_for(nick);

  if (index < 0) {
    if (S.seen_count >= NTL_MAX_TEAM) return;
    index = S.seen_count++;
    strncpy(S.seen[index].key, key, sizeof S.seen[index].key - 1);
    S.seen[index].key[sizeof S.seen[index].key - 1] = 0;
  }

  strncpy(S.seen[index].msg, msg ? msg : "", sizeof S.seen[index].msg - 1);
  S.seen[index].msg[sizeof S.seen[index].msg - 1] = 0;
}

static size_t ntl_snapshot_overlap(const char *old_msg, const char *new_msg) {
  if (!old_msg || !new_msg) return 0;
  size_t old_len = strlen(old_msg);
  size_t new_len = strlen(new_msg);
  size_t best = 0;

  /* Match complete message records only. A raw character suffix match could
     turn "hello" followed by "okay" into "kay" because both touch on "o". */
  for (size_t start = 0; start < old_len; ++start) {
    if (start > 0 && old_msg[start - 1] != '\n') continue;
    size_t overlap = old_len - start;
    if (overlap <= best || overlap > new_len) continue;
    if (new_msg[overlap] != 0 && new_msg[overlap] != '\n') continue;
    if (!memcmp(old_msg + start, new_msg, overlap)) best = overlap;
  }
  return best;
}

static void ntl_add_snapshot_delta(const char *nick, const char *delta) {
  if (!delta) return;
  while (*delta == '\n' || *delta == ' ') delta++;

  const char *p = delta;
  while (*p) {
    const char *end = strchr(p, '\n');
    size_t len = end ? (size_t)(end - p) : strlen(p);

    /* The desktop Vlither reference joins a burst using " | ". Accept that
       separator too, while the official extension normally uses <br>. */
    const char *segment = p;
    const char *segment_end = p + len;
    while (segment < segment_end) {
      const char *pipe = NULL;
      for (const char *q = segment; q + 2 < segment_end; ++q) {
        if (q[0] == ' ' && q[1] == '|' && q[2] == ' ') {
          pipe = q;
          break;
        }
      }

      const char *part_end = pipe ? pipe : segment_end;
      while (segment < part_end && isspace((unsigned char)*segment)) segment++;
      while (part_end > segment &&
             isspace((unsigned char)part_end[-1])) part_end--;

      if (part_end > segment) {
        char message[256];
        size_t part_len = (size_t)(part_end - segment);
        if (part_len >= sizeof message) part_len = sizeof message - 1;
        memcpy(message, segment, part_len);
        message[part_len] = 0;
        add_history(nick, message);
      }

      if (!pipe) break;
      segment = pipe + 3;
    }

    if (!end) break;
    p = end + 1;
  }
}

static bool ntl_snapshot_contains_message(const char *snapshot,
                                          const char *message) {
  if (!snapshot || !message || !message[0]) return false;

  char target[256];
  strncpy(target, message, sizeof target - 1);
  target[sizeof target - 1] = 0;
  ntl_normalize_chat_text(target, sizeof target);

  const char *p = snapshot;
  while (*p) {
    const char *end = strchr(p, '\n');
    size_t len = end ? (size_t)(end - p) : strlen(p);
    char part[256];
    if (len >= sizeof part) len = sizeof part - 1;
    memcpy(part, p, len);
    part[len] = 0;
    ntl_normalize_chat_text(part, sizeof part);
    if (!strcmp(part, target)) return true;
    if (!end) break;
    p = end + 1;
  }
  return false;
}

static bool ntl_client_id_is_valid(const char *id) {
  if (!id || strlen(id) != 8) return false;
  for (int i = 0; i < 8; ++i) {
    char c = id[i];
    if (!((c >= '0' && c <= '9') || (c >= 'a' && c <= 'f'))) return false;
  }
  return true;
}

static void ntl_ensure_client_id(user_settings *us) {
  if (!us || ntl_client_id_is_valid(us->ntl_client_id)) return;

  unsigned char random_bytes[4] = {0};
  if (!mg_random(random_bytes, sizeof random_bytes)) {
    uint64_t fallback = mg_millis() ^ (uintptr_t)us;
    for (int i = 0; i < 4; ++i)
      random_bytes[i] = (unsigned char)(fallback >> (i * 8));
  }
  snprintf(us->ntl_client_id, sizeof us->ntl_client_id, "%02x%02x%02x%02x",
           random_bytes[0], random_bytes[1], random_bytes[2], random_bytes[3]);
  save_user_settings(us);
}

static double ntl_retry_delay(void) {
  int step = S.consecutive_failures > 0 ? S.consecutive_failures - 1 : 0;
  if (step > 3) step = 3;
  double delay = NTL_RETRY_BASE_SECONDS * (double)(1 << step);
  return delay > NTL_RETRY_MAX_SECONDS ? NTL_RETRY_MAX_SECONDS : delay;
}

static void ntl_schedule_retry(double now) {
  if (S.consecutive_failures < 1000) S.consecutive_failures++;
  S.last_request_ok = false;
  S.next_poll = now + ntl_retry_delay();
}

static void ntl_reset_feed(bool clear_history) {
  S.invalid_keys = false;
  memset(S.members, 0, sizeof S.members);
  S.count = 0;
  memset(S.seen, 0, sizeof S.seen);
  S.seen_count = 0;
  S.feed_baselined = false;
  S.last_success = 0.0;
  S.last_request_ok = false;
  S.last_http_status = 0;
  S.select_chat_tab = true;
  S.pending_msg[0] = 0;
  S.inflight_msg[0] = 0;
  S.consecutive_failures = 0;
  S.last_sent_text[0] = 0;
  S.last_sent_time = 0.0;
  S.prev_n = 0;
  if (clear_history) {
    memset(S.history, 0, sizeof S.history);
    S.history_count = 0;
    S.history_start = 0;
    S.scroll_chat_bottom = false;
    S.total_msgs = 0;
    S.seen_total = 0;
    S.msg_seq = 0;
    S.last_seen_seq = 0;
    S.div_active = false;
    S.div_scroll = false;
    S.viewing = false;
    S.jump_show = false;
  }
}

static void ntl_sync_active_credentials(const user_settings *us) {
  if (!us) return;
  if (!strcmp(S.active_team_id, us->ntl_team_id) &&
      !strcmp(S.active_auth_key, us->ntl_auth_key))
    return;

  ntl_reset_feed(true);
  strncpy(S.active_team_id, us->ntl_team_id, sizeof S.active_team_id - 1);
  S.active_team_id[sizeof S.active_team_id - 1] = 0;
  strncpy(S.active_auth_key, us->ntl_auth_key, sizeof S.active_auth_key - 1);
  S.active_auth_key[sizeof S.active_auth_key - 1] = 0;
}

static const char *ntl_find_object_end(const char *start,
                                       const char *document_end) {
  int depth = 0;
  bool in_string = false;
  bool escaped = false;

  for (const char *p = start; p < document_end; ++p) {
    char c = *p;
    if (in_string) {
      if (escaped) {
        escaped = false;
      } else if (c == '\\') {
        escaped = true;
      } else if (c == '"') {
        in_string = false;
      }
      continue;
    }

    if (c == '"') {
      in_string = true;
    } else if (c == '{') {
      depth++;
    } else if (c == '}') {
      depth--;
      if (depth == 0) return p;
    }
  }
  return NULL;
}

static bool parse_members(const char *s, size_t len) {
  ntl_member next[NTL_MAX_TEAM];
  int next_count = 0;
  bool baseline_only = !S.feed_baselined;
  bool own_message_echoed = !S.inflight_msg[0];
  memset(next, 0, sizeof next);

  const char *end = s + len;
  const char *p = s;
  while (next_count < NTL_MAX_TEAM && (p = strchr(p, '{')) && p < end) {
    const char *e = ntl_find_object_end(p, end);
    if (!e || e >= end) break;

    ntl_member *m = &next[next_count];
    memset(m, 0, sizeof *m);
    m->sid = -1;
    if (field_str(p, e, "nick", m->nick, sizeof m->nick)) {
      field_str(p, e, "msg", m->msg, sizeof m->msg);
      field_str(p, e, "srv", m->srv, sizeof m->srv);
      field_str(p, e, "dt", m->dt, sizeof m->dt);
      ntl_normalize_chat_text(m->nick, sizeof m->nick);
      ntl_decode_chat_snapshot(m->msg, sizeof m->msg);
      ntl_normalize_chat_text(m->dt, sizeof m->dt);
      char tar[48];
      if (field_str(p, e, "tar", tar, sizeof tar)) target_mark_receive(tar);
      m->x = (float)field_num(p, e, "valx", 0);
      m->y = (float)field_num(p, e, "valy", 0);
      m->sid = (int)field_num(p, e, "sid", -1);
      m->score = (int)field_num(p, e, "score", 0);
      m->rank = (int)field_num(p, e, "rank", 0);
      m->sos = field_bool(p, e, "sos") == 1;
      m->ping = (int)field_num(p, e, "ping", -1);
      m->fps = (int)field_num(p, e, "fps", -1);

      if (S.inflight_msg[0] && strlen(m->nick) >= 8 &&
          !strncmp(m->nick, S.request_client_id, 8) &&
          ntl_snapshot_contains_message(m->msg, S.inflight_msg))
        own_message_echoed = true;

      const char *old = seen_message_for(m->nick);
      if (!baseline_only && m->msg[0]) {
        if (!old || !old[0]) {
          /* A player first appearing after the initial baseline may already
             carry a real message. The extension displays it immediately. */
          ntl_add_snapshot_delta(m->nick, m->msg);
        } else if (strcmp(old, m->msg) != 0) {
          /* NTL can return an accumulated browser message buffer. Match the
             official extension by removing the previous snapshot prefix. The
             suffix/prefix overlap also handles a bounded server-side buffer
             that rotates older text out. */
          size_t overlap = ntl_snapshot_overlap(old, m->msg);
          ntl_add_snapshot_delta(m->nick, m->msg + overlap);
        }
      }
      remember_message(m->nick, m->msg);
      next_count++;
    }
    p = e + 1;
  }

  memcpy(S.members, next, sizeof next);
  S.count = next_count;
  S.feed_baselined = true;
  return own_message_echoed;
}

/* The reply ntlplay-mt.php sends (with HTTP 200) for bad auth keys, as checked
   by the NTL extension. */
static const char NTL_INVALID_REPLY[] =
    "bClBzw7tTJPV6GQ6gqmVsk5MR5oEclR3T1HcUDJR5FXisgl8L8IYXdTX01ZeF3k9"
    "Jor0UpxHavkxb73DEDM0SNRf23v0WHKtgJDHv40lWfhIxipG3LOIX0ZEUOtvVSeH";

static void cb(struct mg_connection *c, int ev, void *ev_data) {
  /* Ignore final events from a request that has already timed out or has been
     superseded. This prevents an old close/error event from breaking a newer
     poll. */
  if (c != S.request_conn) return;

  if (ev == MG_EV_CONNECT) {
    /* .name = the server name sent in the TLS handshake (SNI). Without it
     ntl-slither.com closes the connection before answering. Certificate
     checks stay skipped. */
    struct mg_tls_opts tls = {.name = mg_str("ntl-slither.com"), .skip_verification = 1};
    mg_tls_init(c, &tls);
    mg_printf(c,
              "GET %s HTTP/1.1\r\nHost: ntl-slither.com\r\n"
              "User-Agent: Vlither/4.1\r\n"
              "Accept: application/json,text/plain,*/*\r\n"
              "Connection: close\r\n\r\n",
              S.request_path);
  } else if (ev == MG_EV_HTTP_MSG) {
    struct mg_http_message *hm = ev_data;
    double now = mg_millis() / 1000.0;
    S.last_http_status = mg_http_status(hm);
    bool request_matches_active =
        !strcmp(S.request_team_id, S.active_team_id) &&
        !strcmp(S.request_auth_key, S.active_auth_key);
    S.last_request_ok = S.last_http_status == 200 && request_matches_active;

    if (S.last_request_ok) {
      size_t body_len = hm->body.len;
      char *body = malloc(body_len + 1);
      if (body) {
        memcpy(body, hm->body.buf, body_len);
        body[body_len] = 0;
        const char *start = body;
        while (*start && isspace((unsigned char)*start)) start++;
        if (!strncmp(start, NTL_INVALID_REPLY, sizeof NTL_INVALID_REPLY - 1)) {
          free(body);
          ntl_reset_feed(true);
          S.invalid_keys = true;
          S.request_active = false;
          S.request_conn = NULL;
          c->is_draining = 1;
          return;
        }
        if (*start != '[') { /* not a member list: not connected */
          free(body);
          S.last_request_ok = false;
          ntl_schedule_retry(now);
          S.request_active = false;
          S.request_conn = NULL;
          c->is_draining = 1;
          return;
        }
        bool message_echoed = parse_members(body, body_len);
        free(body);
        S.last_success = now;
        S.consecutive_failures = 0;
        /* Match the extension protocol: keep publishing a chat message until
           this same eight-character client ID is returned with that message.
           This prevents a short connection interruption from producing only a
           local echo that other NTL clients never see. */
        if (message_echoed) S.inflight_msg[0] = 0;
        S.next_poll = now + NTL_POLL_SECONDS;
      } else {
        ntl_schedule_retry(now);
      }
    } else {
      ntl_schedule_retry(now);
    }

    S.request_active = false;
    S.request_conn = NULL;
    c->is_draining = 1;
  } else if (ev == MG_EV_ERROR) {
    double now = mg_millis() / 1000.0;
    S.request_active = false;
    S.request_conn = NULL;
    ntl_schedule_retry(now);
  } else if (ev == MG_EV_CLOSE) {
    /* A close before an HTTP message is a failed heartbeat. Normal closes are
       ignored because MG_EV_HTTP_MSG already clears request_conn. */
    double now = mg_millis() / 1000.0;
    S.request_active = false;
    S.request_conn = NULL;
    ntl_schedule_retry(now);
  }
}
static snake *local_snake(game_data *g) {
  int count = tdarray_length(g->data.snakes);
  for (int i = 0; i < count; i++) {
    if (g->data.snakes[i].id == g->data.snake_id) return &g->data.snakes[i];
  }
  return NULL;
}

static void ntl_poll_request(tenv *env) {
  tuser_data *u = env->usr;
  user_settings *us = &u->usrs;
  game_data *g = &u->gdata;

  if (S.request_active) return;
  ntl_sync_active_credentials(us);
  if (S.invalid_keys) return;
  if (!us->ntl_enabled || strlen(us->ntl_auth_key) < 16 ||
      strlen(us->ntl_team_id) < 16) {
    return;
  }

  ntl_ensure_client_id(us);

  char raw_nick[sizeof us->ntl_client_id + MAX_NICKNAME_LEN + 2];
  const char *visible_nick = us->nickname[0] ? us->nickname : "Vlither";
  snprintf(raw_nick, sizeof raw_nick, "%s%s", us->ntl_client_id, visible_nick);

  bool in_game = g->conn == CONNECTED && g->curr_screen == PLAYING;
  snake *local = in_game ? local_snake(g) : NULL;
  const char *presence_server = local ? us->ipv4 : "_GAME_MENU_";
  float x = local ? local->xx + local->fx : 0.0f;
  float y = local ? local->yy + local->fy : 0.0f;
  int sid = local ? local->id : -1;
  int score = local ? g->data.score : 0;
  int rank = local ? g->data.rank : 0;

  /* Keep one message in flight until a successful response. A newly typed
     message can wait in pending_msg without overwriting the retrying one. */
  if (!S.inflight_msg[0] && S.pending_msg[0]) {
    strncpy(S.inflight_msg, S.pending_msg, sizeof S.inflight_msg - 1);
    S.inflight_msg[sizeof S.inflight_msg - 1] = 0;
    S.pending_msg[0] = 0;
  }

  char nick[192];
  char msg[768];
  char srv[192];
  urlenc(nick, sizeof nick, raw_nick);
  urlenc(msg, sizeof msg, S.inflight_msg);
  urlenc(srv, sizeof srv, presence_server);

  strncpy(S.request_team_id, us->ntl_team_id, sizeof S.request_team_id - 1);
  S.request_team_id[sizeof S.request_team_id - 1] = 0;
  strncpy(S.request_auth_key, us->ntl_auth_key, sizeof S.request_auth_key - 1);
  S.request_auth_key[sizeof S.request_auth_key - 1] = 0;
  strncpy(S.request_client_id, us->ntl_client_id, sizeof S.request_client_id - 1);
  S.request_client_id[sizeof S.request_client_id - 1] = 0;

  char tar[48] = "";
  if (local) target_mark_next_outgoing(tar, sizeof tar);

  snprintf(
      S.request_path, sizeof S.request_path,
      "/slither/ntlplay-mt.php?auth=%s&tid=%s&nick=%s&score=%d"
      "&valx=%.0f&valy=%.0f&bot=false&sos=%s&food=false&srv=%s"
      "&sid=%d&msg=%s&rank=%d&dt=Vlither&cs=%d&tg=%d&ver=4.1&tlm=&di=1000&tar=%s",
      us->ntl_auth_key, us->ntl_team_id, nick, score, x, y,
      global_chat_is_sos_active() ? "true" : "false", srv, sid,
      msg, rank, local ? local->accessory : 0,
      ntl_tags_selected(), /* NTL teammates read our tag from "tg" */
      tar);

  S.request_conn =
      mg_http_connect(&S.mgr, "https://ntl-slither.com", cb, NULL);
  S.request_active = S.request_conn != NULL;
  S.request_started = mg_millis() / 1000.0;
  if (!S.request_active) ntl_schedule_retry(S.request_started);
}
/* Beep for an SOS from a teammate; at most once every 3 s so the feed flag and
 * "SOS" / "Help me!" chat message that go out together only sound once. */
static void ntl_sos_alert_beep(void) {
  if (!S.beep_sos) return;
  double now = mg_millis() / 1000.0;
  if (now - S.sos_beep_t < 3.0) return;
  S.sos_beep_t = now;
  ntl_play_sound(0);
}

/* 0 = incoming SOS, 1 = new player, 2 = chat message (bundled NTL mp3s). */
static void ntl_play_sound(int id) {
#ifdef ANDROID
  android_jni_play_ntl_sound(id);
#else
  (void)id;
#endif
}

void ntl_team_init(tenv *env) {
  memset(&S, 0, sizeof S);
  mg_mgr_init(&S.mgr);
  S.ready = true;
  if (env && env->usr) {
    user_settings *us = &env->usr->usrs;
    ntl_ensure_client_id(us);
    strncpy(S.last_nickname, us->nickname, sizeof S.last_nickname - 1);
    S.last_nickname[sizeof S.last_nickname - 1] = 0;
    strncpy(S.last_presence_server, "_GAME_MENU_",
            sizeof S.last_presence_server - 1);
  }
  S.chat_open = true;
  S.select_chat_tab = true;
  tuser_data *u = env ? env->usr : NULL;
  if (u && u->usrs.ntl_active_team_profile >= 0 &&
      u->usrs.ntl_active_team_profile < u->usrs.ntl_team_profile_count) {
    ntl_team_profile *profile =
        &u->usrs.ntl_team_profiles[u->usrs.ntl_active_team_profile];
    strncpy(S.profile_name, profile->name, sizeof S.profile_name - 1);
    S.profile_name[sizeof S.profile_name - 1] = 0;
  }
#ifdef ANDROID
  S.players_open = false;
#else
  S.players_open = true;
#endif
}
void ntl_team_update(tenv *env) {
  if (!S.ready || !env || !env->usr) return;

  user_settings *us = &env->usr->usrs;
  game_data *g = &env->usr->gdata;
  ntl_sync_active_credentials(us);
  ntl_ensure_client_id(us);

  /* Publish nickname/server transitions immediately. The stable eight-character
     client prefix lets NTL replace this player's old name instead of creating a
     second entry. */
  bool playing = g->conn == CONNECTED && g->curr_screen == PLAYING;
  const char *presence_server = playing ? us->ipv4 : "_GAME_MENU_";
  if (strcmp(S.last_nickname, us->nickname) != 0 ||
      strcmp(S.last_presence_server, presence_server) != 0 ||
      S.last_presence_playing != playing) {
    strncpy(S.last_nickname, us->nickname, sizeof S.last_nickname - 1);
    S.last_nickname[sizeof S.last_nickname - 1] = 0;
    strncpy(S.last_presence_server, presence_server,
            sizeof S.last_presence_server - 1);
    S.last_presence_server[sizeof S.last_presence_server - 1] = 0;
    S.last_presence_playing = playing;
    S.next_poll = 0.0;
  }

  mg_mgr_poll(&S.mgr, 0);
  double now = mg_millis() / 1000.0;

  if (S.request_active &&
      now - S.request_started > NTL_REQUEST_TIMEOUT_SECONDS) {
    struct mg_connection *timed_out = S.request_conn;
    S.request_active = false;
    S.request_conn = NULL;
    if (timed_out) timed_out->is_closing = true;
    ntl_schedule_retry(now);
  }

  if (!S.request_active && now >= S.next_poll) {
    ntl_poll_request(env);
    if (S.request_active && S.next_poll < now + NTL_POLL_SECONDS)
      S.next_poll = now + NTL_POLL_SECONDS;
  }
  /* Sounds, like the NTL extension: a teammate whose SOS flag just went from
     off to on beeps once (never for yourself), and so does someone who just
     joined the team. Both compare against the previous feed snapshot, so the
     first load after connecting stays silent. */
  S.beep_sos = us->ntl_beep_sos;
  S.beep_player = us->ntl_beep_new_player;
  S.beep_chat = us->ntl_beep_chat;
  bool sos_started = false, player_joined = false;
  for (int i = 0; i < S.count; ++i) {
    const char *nm = ntl_clean_name(S.members[i].nick);
    if (us->nickname[0] && !strcmp(nm, us->nickname)) continue;
    int j = -1;
    for (int k = 0; k < S.prev_n; ++k)
      if (!strcmp(S.prev_nick[k], S.members[i].nick)) { j = k; break; }
    if (S.prev_n > 0) {
      if (j < 0) {
        player_joined = true;
        if (S.members[i].sos) sos_started = true;
      } else if (S.members[i].sos && !S.prev_sos[j]) {
        sos_started = true;
      }
    }
  }
  S.prev_n = S.count < NTL_MAX_TEAM ? S.count : NTL_MAX_TEAM;
  for (int i = 0; i < S.prev_n; ++i) {
    snprintf(S.prev_nick[i], sizeof S.prev_nick[i], "%s", S.members[i].nick);
    S.prev_sos[i] = S.members[i].sos;
  }
  if (sos_started) ntl_sos_alert_beep();
  else if (player_joined && S.beep_player) ntl_play_sound(1);
}
static void normalize_server(char *out, size_t cap, const char *in) {
  if (!out || cap == 0) return;
  out[0] = 0;
  if (!in) return;

  while (isspace((unsigned char)*in)) in++;
  if (!strncmp(in, "ws://", 5)) in += 5;
  else if (!strncmp(in, "wss://", 6)) in += 6;
  else if (!strncmp(in, "http://", 7)) in += 7;
  else if (!strncmp(in, "https://", 8)) in += 8;

  size_t n = 0;
  while (*in && n + 1 < cap) {
    unsigned char c = (unsigned char)*in++;
    if (c == '/' || c == '?' || c == '#' || isspace(c)) break;
    out[n++] = (char)tolower(c);
  }
  while (n > 0 && (out[n - 1] == '/' || isspace((unsigned char)out[n - 1]))) n--;
  out[n] = 0;
}

static bool same_server(const char *a, const char *b) {
  char na[96], nb[96];
  normalize_server(na, sizeof na, a);
  normalize_server(nb, sizeof nb, b);
  return na[0] && nb[0] && !strcmp(na, nb);
}

static const char *ntl_clean_name(const char *name) {
  if (!name) return "Player";
  if (strlen(name) > 8) {
    bool prefix_is_hex = true;
    for (int i = 0; i < 8; ++i) {
      if (!isxdigit((unsigned char)name[i])) {
        prefix_is_hex = false;
        break;
      }
    }
    if (prefix_is_hex) return name + 8;
  }
  return name[0] ? name : "Player";
}

static void ntl_draw_shape(ImDrawList *dl, ImVec2 p, float radius,
                           int shape, ImU32 fill, ImU32 border) {
  float border_radius = radius + 1.4f;
  if (shape == 1) {
    /* Diamond */
    ImVec2 outer[4] = {{p.x, p.y - border_radius},
                       {p.x + border_radius, p.y},
                       {p.x, p.y + border_radius},
                       {p.x - border_radius, p.y}};
    ImVec2 inner[4] = {{p.x, p.y - radius}, {p.x + radius, p.y},
                       {p.x, p.y + radius}, {p.x - radius, p.y}};
    ImDrawList_AddConvexPolyFilled(dl, outer, 4, border);
    ImDrawList_AddConvexPolyFilled(dl, inner, 4, fill);
  } else if (shape == 2) {
    /* Triangle (legacy -- kept so old saved settings still render) */
    ImVec2 o1 = {p.x, p.y - border_radius};
    ImVec2 o2 = {p.x + border_radius * 0.92f, p.y + border_radius * 0.80f};
    ImVec2 o3 = {p.x - border_radius * 0.92f, p.y + border_radius * 0.80f};
    ImVec2 i1 = {p.x, p.y - radius};
    ImVec2 i2 = {p.x + radius * 0.92f, p.y + radius * 0.80f};
    ImVec2 i3 = {p.x - radius * 0.92f, p.y + radius * 0.80f};
    ImDrawList_AddTriangleFilled(dl, o1, o2, o3, border);
    ImDrawList_AddTriangleFilled(dl, i1, i2, i3, fill);
  } else if (shape == 3) {
    /* Square */
    float bo = border_radius * 0.82f;
    float bi = radius * 0.82f;
    ImDrawList_AddRectFilled(
        dl, (ImVec2){p.x - bo, p.y - bo}, (ImVec2){p.x + bo, p.y + bo},
        border, 0, ImDrawFlags_None);
    ImDrawList_AddRectFilled(
        dl, (ImVec2){p.x - bi, p.y - bi}, (ImVec2){p.x + bi, p.y + bi},
        fill, 0, ImDrawFlags_None);
  } else if (shape == 4) {
    /* Cross */
    float bo_len = border_radius * 1.05f, bo_th = border_radius * 0.42f;
    float bi_len = radius * 1.05f, bi_th = radius * 0.42f;
    ImDrawList_AddRectFilled(
        dl, (ImVec2){p.x - bo_len, p.y - bo_th}, (ImVec2){p.x + bo_len, p.y + bo_th},
        border, 0, ImDrawFlags_None);
    ImDrawList_AddRectFilled(
        dl, (ImVec2){p.x - bo_th, p.y - bo_len}, (ImVec2){p.x + bo_th, p.y + bo_len},
        border, 0, ImDrawFlags_None);
    ImDrawList_AddRectFilled(
        dl, (ImVec2){p.x - bi_len, p.y - bi_th}, (ImVec2){p.x + bi_len, p.y + bi_th},
        fill, 0, ImDrawFlags_None);
    ImDrawList_AddRectFilled(
        dl, (ImVec2){p.x - bi_th, p.y - bi_len}, (ImVec2){p.x + bi_th, p.y + bi_len},
        fill, 0, ImDrawFlags_None);
  } else if (shape == 5) {
    /* 5-point star */
    ImVec2 outer_pts[10], inner_pts[10];
    for (int i = 0; i < 10; i++) {
      float ang = (float)M_PI / 2.0f + i * (float)M_PI / 5.0f;
      float r_o = (i % 2 == 0) ? border_radius * 1.15f : border_radius * 0.45f;
      float r_i = (i % 2 == 0) ? radius * 1.15f : radius * 0.45f;
      outer_pts[i] = (ImVec2){p.x + cosf(ang) * r_o, p.y - sinf(ang) * r_o};
      inner_pts[i] = (ImVec2){p.x + cosf(ang) * r_i, p.y - sinf(ang) * r_i};
    }
    ImDrawList_AddConvexPolyFilled(dl, outer_pts, 10, border);
    ImDrawList_AddConvexPolyFilled(dl, inner_pts, 10, fill);
  } else {
    /* Circle */
    ImDrawList_AddCircleFilled(dl, p, border_radius, border, 16);
    ImDrawList_AddCircleFilled(dl, p, radius, fill, 16);
  }
}

/* ---- colour emoji dots ------------------------------------------------ */

static const unsigned int ntl_emoji_cps[NTL_EMOJI_COUNT] = {0x1F600,0x1F603,0x1F604,0x1F601,0x1F606,0x1F605,0x1F602,0x1F923,0x1F60A,0x1F607,0x1F642,0x1F643,0x1F609,0x1F60C,0x1F60D,0x1F970,0x1F618,0x1F61C,0x1F61D,0x1F911,0x1F917,0x1F914,0x1F928,0x1F610,0x1F611,0x1F636,0x1F644,0x1F60F,0x1F623,0x1F625,0x1F62E,0x1F910,0x1F62F,0x1F62A,0x1F62B,0x1F634,0x1F60E,0x1F913,0x1F9D0,0x1F615,0x1F61F,0x1F641,0x1F632,0x1F633,0x1F97A,0x1F626,0x1F627,0x1F628,0x1F630,0x1F622,0x1F62D,0x1F631,0x1F616,0x1F61E,0x1F613,0x1F629,0x1F624,0x1F621,0x1F620,0x1F92C,0x1F608,0x1F47F,0x1F480,0x2620,0x1F4A9,0x1F921,0x1F47B,0x1F47D,0x1F916,0x1F63A,0x1F638,0x1F63B,0x1F63C,0x1F640,0x1F648,0x1F649,0x1F64A,0x1F4AF,0x1F4A5,0x1F525,0x2728,0x2B50,0x1F31F,0x26A1,0x1F4A2,0x1F4A4,0x1F4A8,0x1F4A3,0x1F389,0x1F3AF,0x1F3C6,0x1F451,0x1F48E,0x1F340,0x1F337,0x1F339,0x1F33A,0x1F335,0x1F30A,0x2764,0x1F9E1,0x1F49B,0x1F49A,0x1F499,0x1F49C,0x1F5A4,0x1F90D,0x1F494,0x1F495,0x1F44D,0x1F44E,0x1F44A,0x270C,0x1F918,0x1F44C,0x1F44B,0x1F4AA,0x1F64F,0x1F440,0x1F40D,0x1F409,0x1F432,0x1F985,0x1F981,0x1F42F,0x1F43A,0x1F98A,0x1F43C,0x1F438,0x1F422,0x1F419,0x1F988,0x1F40A,0x1F577,0x1F982,0x1F47E,0x1F3AE,0x1F680,0x1F6F8,0x2600,0x1F319,0x2744,0x2601,0x1F308,0x1F34E,0x1F355,0x1F354,0x1F366,0x1F37A,0x26BD,0x1F3C0,0x1F3B5,0x1F52B,0x1F5E1,0x1F6E1,0x1F9E8,0x1F3F4,0x1F6A9,0x1F9FF};

static unsigned long long g_emoji_tex = 0;

void ntl_emoji_set_texture(unsigned long long texture_id) {
  g_emoji_tex = texture_id;
}

static void ntl_draw_emoji_image(ImDrawList *dl, ImVec2 a, ImVec2 b, int idx,
                                 ImU32 tint) {
  if (!g_emoji_tex || idx < 0 || idx >= NTL_EMOJI_COUNT) return;
  int col = idx % NTL_EMOJI_COLS;
  int row = idx / NTL_EMOJI_COLS;
  ImVec2 uv0 = {(float)col / NTL_EMOJI_COLS, (float)row / NTL_EMOJI_ROWS};
  ImVec2 uv1 = {(float)(col + 1) / NTL_EMOJI_COLS,
                (float)(row + 1) / NTL_EMOJI_ROWS};
  ImTextureRef tex = {NULL, (ImTextureID)g_emoji_tex};
  ImDrawList_AddImage(dl, tex, a, b, uv0, uv1, tint);
}

/* ---- colour emoji helpers shared with the TEAM CHAT (global_chat.c) ---- */

bool ntl_emoji_ready(void) { return g_emoji_tex != 0; }

int ntl_emoji_index_for_cp(unsigned int cp) {
  for (int i = 0; i < NTL_EMOJI_COUNT; ++i)
    if (ntl_emoji_cps[i] == cp) return i;
  return -1;
}

unsigned int ntl_emoji_cp_for_index(int idx) {
  if (idx < 0 || idx >= NTL_EMOJI_COUNT) return 0;
  return ntl_emoji_cps[idx];
}

void ntl_emoji_draw(ImDrawList *dl, ImVec2 a, ImVec2 b, int idx, ImU32 tint) {
  ntl_draw_emoji_image(dl, a, b, idx, tint);
}

static ImU32 ntl_scale_alpha(ImU32 c, float a) {
  unsigned int al = (c >> 24) & 0xFFu;
  al = (unsigned int)((float)al * a + 0.5f);
  if (al > 255u) al = 255u;
  return (c & 0x00FFFFFFu) | (al << 24);
}

void ntl_draw_marker_pulse(ImDrawList *dl, ImVec2 p, float radius, int shape,
                           ImU32 fill, float pulse_interval) {
  float alpha = 1.0f;
  if (pulse_interval > 0.05f) {
    double t = igGetTime();
    float phase = (float)fmod(t, (double)pulse_interval) / pulse_interval;
    float w = 0.5f - 0.5f * cosf(phase * 2.0f * (float)M_PI);
    radius *= 0.85f + 0.40f * w;
    alpha = 0.55f + 0.45f * w;
  }
  ImU32 border = ntl_scale_alpha(IM_COL32(0, 0, 0, 210), alpha);
  fill = ntl_scale_alpha(fill, alpha);

  if (shape >= NTL_SHAPE_EMOJI_BASE) {
    int idx = shape - NTL_SHAPE_EMOJI_BASE;
    if (idx < NTL_EMOJI_COUNT && g_emoji_tex) {
      /* Emoji are drawn on their own -- no disc or border behind them. */
      float e = radius * 1.6f;
      ntl_draw_emoji_image(dl, (ImVec2){p.x - e, p.y - e},
                           (ImVec2){p.x + e, p.y + e}, idx,
                           IM_COL32(255, 255, 255, (int)(255.0f * alpha)));
      return;
    }
    shape = 0; /* unknown emoji (or sheet missing): plain circle */
  }
  ntl_draw_shape(dl, p, radius, shape, fill, border);
}

void ntl_draw_marker(ImDrawList *dl, ImVec2 p, float radius, int shape,
                     ImU32 fill) {
  ntl_draw_marker_pulse(dl, p, radius, shape, fill, 0.0f);
}

/* ---- one colour + shape/emoji per teammate ------------------------------ */

/* True if another teammate on our server already uses this exact
 * shape/emoji AND colour. A different shape OR a different colour is fine. */
static bool ntl_combo_taken(tenv *env, int shape, const float rgb[3],
                            char *who, size_t who_cap) {
  if (!env || !env->usr) return false;
  global_chat_teammate tm[16];
  int n = global_chat_get_teammates(env, tm, 16);
  const char *own = env->usr->usrs.nickname;
  for (int i = 0; i < n; ++i) {
    const char *clean = ntl_clean_name(tm[i].nickname);
    if (own[0] && (!strcmp(tm[i].nickname, own) || !strcmp(clean, own)))
      continue; /* that's me */
    if (tm[i].shape != shape) continue;
    /* An emoji looks the same whatever colour is picked, so for emoji the
       emoji alone has to be unique. */
    if (shape >= NTL_SHAPE_EMOJI_BASE) {
      if (who && who_cap) {
        strncpy(who, clean, who_cap - 1);
        who[who_cap - 1] = 0;
      }
      return true;
    }
    if (fabsf(tm[i].color[0] - rgb[0]) < 0.025f &&
        fabsf(tm[i].color[1] - rgb[1]) < 0.025f &&
        fabsf(tm[i].color[2] - rgb[2]) < 0.025f) {
      if (who && who_cap) {
        strncpy(who, clean, who_cap - 1);
        who[who_cap - 1] = 0;
      }
      return true;
    }
  }
  return false;
}

static void ntl_flag_taken(const char *who) {
  strncpy(S.dup_name, who && who[0] ? who : "a teammate", sizeof S.dup_name - 1);
  S.dup_name[sizeof S.dup_name - 1] = 0;
  S.dup_until = mg_millis() / 1000.0 + 3.5;
}

/* Apply a new shape + colour unless a teammate already has that exact pair. */
static bool ntl_try_set_marker(tenv *env, user_settings *us, int shape,
                               const float rgb[3]) {
  bool same = us->own_marker_shape == shape &&
              fabsf(us->own_marker_color[0] - rgb[0]) < 0.001f &&
              fabsf(us->own_marker_color[1] - rgb[1]) < 0.001f &&
              fabsf(us->own_marker_color[2] - rgb[2]) < 0.001f;
  if (same) return true;
  char who[40] = {0};
  if (ntl_combo_taken(env, shape, rgb, who, sizeof who)) {
    ntl_flag_taken(who);
    return false;
  }
  us->own_marker_shape = shape;
  us->own_marker_color[0] = rgb[0];
  us->own_marker_color[1] = rgb[1];
  us->own_marker_color[2] = rgb[2];
  return true;
}

/* First codepoint of a UTF-8 string, skipping variation selectors / joiners. */
static unsigned int ntl_first_codepoint(const char *str) {
  const unsigned char *u = (const unsigned char *)str;
  while (*u) {
    unsigned int cp;
    int len;
    if (u[0] < 0x80) { cp = u[0]; len = 1; }
    else if ((u[0] & 0xE0) == 0xC0) { cp = u[0] & 0x1F; len = 2; }
    else if ((u[0] & 0xF0) == 0xE0) { cp = u[0] & 0x0F; len = 3; }
    else if ((u[0] & 0xF8) == 0xF0) { cp = u[0] & 0x07; len = 4; }
    else { u++; continue; }
    for (int i = 1; i < len; ++i) {
      if ((u[i] & 0xC0) != 0x80) return 0;
      cp = (cp << 6) | (u[i] & 0x3F);
    }
    if (cp == 0xFE0F || cp == 0x200D || cp == 0x20E3 || cp == ' ') {
      u += len;
      continue;
    }
    return cp;
  }
  return 0;
}

static int ntl_emoji_lookup(const char *str) {
  unsigned int cp = ntl_first_codepoint(str);
  if (!cp) return -1;
  for (int i = 0; i < NTL_EMOJI_COUNT; ++i)
    if (ntl_emoji_cps[i] == cp) return i;
  return -1;
}


static void ntl_load_profile(user_settings *us, int index) {
  if (!us || index < 0 || index >= us->ntl_team_profile_count) return;
  ntl_team_profile *profile = &us->ntl_team_profiles[index];
  strncpy(us->ntl_team_id, profile->team_id, sizeof us->ntl_team_id - 1);
  us->ntl_team_id[sizeof us->ntl_team_id - 1] = 0;
  strncpy(us->ntl_auth_key, profile->auth_key, sizeof us->ntl_auth_key - 1);
  us->ntl_auth_key[sizeof us->ntl_auth_key - 1] = 0;
  strncpy(S.profile_name, profile->name, sizeof S.profile_name - 1);
  S.profile_name[sizeof S.profile_name - 1] = 0;
  us->ntl_active_team_profile = index;
  ntl_sync_active_credentials(us);
  S.next_poll = 0.0;
}

static void ntl_leave_team(user_settings *us) {
  us->ntl_team_id[0] = 0;
  us->ntl_auth_key[0] = 0;
  us->ntl_active_team_profile = -1;
  S.profile_name[0] = 0;
  ntl_sync_active_credentials(us); /* clears members and chat */
}

/* Drop the spaces and line breaks that come along with a pasted key. */
static void ntl_clean_key(char *k) {
  char *out = k;
  for (; *k; ++k)
    if (!isspace((unsigned char)*k)) *out++ = *k;
  *out = 0;
}

static int ntl_find_profile(const user_settings *us, const char *name) {
  if (!us || !name || !name[0]) return -1;
  for (int i = 0; i < us->ntl_team_profile_count; ++i)
    if (!strcmp(us->ntl_team_profiles[i].name, name)) return i;
  return -1;
}

static bool ntl_normalize_profile_name(char *name) {
  if (!name) return false;
  char *start = name;
  while (*start && isspace((unsigned char)*start)) start++;
  if (start != name) memmove(name, start, strlen(start) + 1);
  size_t len = strlen(name);
  while (len > 0 && isspace((unsigned char)name[len - 1])) name[--len] = 0;
  return len > 0;
}

static bool ntl_feed_is_fresh(void) {
  double now = mg_millis() / 1000.0;
  return S.last_success > 0.0 &&
         now - S.last_success <= NTL_CONNECTED_GRACE_SECONDS;
}

void ntl_team_draw_minimap(tenv *env, float x, float y, float size) {
  if (!env || !env->usr || size <= 0.0f) return;
  tuser_data *u = env->usr;
  user_settings *us = &u->usrs;
  game_data *g = &u->gdata;
  if (g->conn != CONNECTED || g->data.grd <= 0.0f) return;

  ImDrawList *dl = igGetWindowDrawList();
  if (!dl) return;
  float radius = size * 0.5f;
  float map_radius = radius * 0.90f;
  ImVec2 center = {x + radius, y + radius};

  /* Cover the shader's fixed local marker with the player's chosen marker.
     Normalize against the *current* (possibly shrunk) arena radius,
     flux_grd, not the original static grd -- flux_grd tracks the safe-zone
     shrinking over the course of a match, and using the static grd here
     made the dot drift toward the center relative to the real boundary as
     the match went on. */
  snake *local = local_snake(g);
  if (local) {
    float lx = local->xx + local->fx;
    float ly = local->yy + local->fy;
    float rx = (lx - g->data.grd) / g->data.flux_grd;
    float ry = (ly - g->data.grd) / g->data.flux_grd;
    float dist = sqrtf(rx * rx + ry * ry);
    if (dist > 1.0f) { rx /= dist; ry /= dist; }
    ImVec2 p = {center.x + rx * map_radius, center.y + ry * map_radius};
    ImU32 col = igColorConvertFloat4ToU32((ImVec4){
        us->own_marker_color[0], us->own_marker_color[1],
        us->own_marker_color[2], us->own_marker_color[3]});
    ntl_draw_marker_pulse(dl, p, us->own_marker_size, us->own_marker_shape,
                          col,
                          us->ntl_pulse_enabled ? us->ntl_pulse_interval : 0.0f);
  }
}

void ntl_team_consume_ui_touch(tenv *env) {
  (void)env;
  /* Android input ownership now prevents NTL-window touches from entering
     gameplay at ACTION_DOWN. Preserve any separate trackpad finger. */
}

/* ======================================================================
 * NTL TEAM CHAT - floating chat box + players box (crystal-purple look).
 * Replaces the retired JSR "{ J S R } TEAM CHAT" window. The data side
 * (polling ntl-slither.com, history, members) is unchanged; this is only
 * the on-screen UI.
 * ==================================================================== */
static void ntl_queue_message(const user_settings *us);

static float ntl_ui_scale(tenv *env) {
  tcontext *ctx = env->ctx;
  float se = ctx->size[0] < ctx->size[1] ? ctx->size[0] : ctx->size[1];
  return ntl_clampf(se / 720.0f, 0.75f, 1.30f);
}

static bool ntl_creds_ok(const user_settings *us) {
  return us->ntl_enabled && strlen(us->ntl_auth_key) >= 16 &&
         strlen(us->ntl_team_id) >= 16;
}

/* 0 = connected (green), 1 = connecting / waiting (amber), 2 = no login (red) */
static int ntl_status_level(const user_settings *us) {
  if (!ntl_creds_ok(us) || S.invalid_keys) return 2;
  return ntl_feed_is_fresh() ? 0 : 1;
}

static ImU32 ntl_status_u32(int level) {
  return level == 0 ? IM_COL32(90, 235, 130, 255)
       : level == 1 ? IM_COL32(255, 200, 70, 255)
                    : IM_COL32(255, 90, 90, 255);
}

/* Stable pastel colour per player name. */
static ImU32 ntl_name_u32(const char *name) {
  unsigned h = 2166136261u;
  for (const char *p = name; p && *p; ++p) h = (h ^ (unsigned char)*p) * 16777619u;
  ImVec4 c = {0, 0, 0, 1};
  igColorConvertHSVtoRGB((float)(h % 360u) / 360.0f, 0.42f, 1.0f, &c.x, &c.y, &c.z);
  return igColorConvertFloat4ToU32(c);
}

/* ---------------------------------------------------------------------
 * Drawing helpers. Everything in the two boxes is sized from one font size
 * (fs, in pixels) so the whole box -- text, buttons, padding -- scales as one
 * piece when the box is resized. Dear ImGui 1.92 renders any font at any
 * size, so fs can be any float.
 * ------------------------------------------------------------------- */
#define NTL_RGBA(r, g, b, a) \
  ((((ImU32)(a)) << 24) | (((ImU32)(b)) << 16) | (((ImU32)(g)) << 8) | ((ImU32)(r)))

static ImU32 ntl_a(int r, int g, int b, float a) { /* tinted, alpha 0..1 */
  if (a < 0.0f) a = 0.0f;
  if (a > 1.0f) a = 1.0f;
  return IM_COL32(r, g, b, (int)(a * 255.0f + 0.5f));
}

static ImFont *ntl_pick_font(tenv *env, int idx, bool bold) {
  tuser_data *u = env->usr;
  if (idx < 0 || idx >= NTL_FONT_COUNT) idx = NTL_FONT_DEFAULT;
  ImFont *f = bold ? u->imgui_data.ntl_font_bold[idx] : u->imgui_data.ntl_font[idx];
  if (!f) f = bold ? u->imgui_data.regular_font_bold[0] : u->imgui_data.regular_font[0];
  return f;
}

/* Whole-pixel text sizes only: a box being dragged to a new size changes fs
 * continuously, and every distinct size would otherwise be baked into the
 * font atlas separately. */
static float ntl_px(float px) {
  px = floorf(px + 0.5f);
  return px < 6.0f ? 6.0f : px;
}

static ImVec2 ntl_measure(ImFont *f, float px, const char *t, float wrap) {
  ImVec2 sz;
  px = ntl_px(px);
  igPushFont(f, px);
  igCalcTextSize(&sz, t, NULL, false, wrap > 0.0f ? wrap : -1.0f);
  igPopFont();
  return sz;
}

/* Text with a soft drop shadow, so it stays readable over the game when the
 * box background is nearly transparent. wrap <= 0 = no wrapping. */
static void ntl_text(ImDrawList *dl, ImFont *f, float px, ImVec2 p, ImU32 col,
                     const char *t, float wrap, bool shadow) {
  float w = wrap > 0.0f ? wrap : 0.0f;
  px = ntl_px(px);
  if (shadow) {
    float o = fmaxf(1.0f, px * 0.065f);
    unsigned al = (unsigned)(((col >> 24) & 0xFFu) * 0.85f);
    ImDrawList_AddText_FontPtr(dl, f, px, (ImVec2){p.x + o, p.y + o},
                               NTL_RGBA(0, 0, 0, al), t, NULL, w, NULL);
  }
  ImDrawList_AddText_FontPtr(dl, f, px, p, col, t, NULL, w, NULL);
}

static void ntl_text_c(ImDrawList *dl, ImFont *f, float px, ImVec2 a, ImVec2 b,
                       ImU32 col, const char *t, bool shadow) {
  ImVec2 ts = ntl_measure(f, px, t, 0.0f);
  ntl_text(dl, f, px, (ImVec2){a.x + (b.x - a.x - ts.x) * 0.5f,
                               a.y + (b.y - a.y - ts.y) * 0.5f},
           col, t, 0.0f, shadow);
}

/* Panel background. Only the backgrounds follow the opacity slider; text and
 * controls stay readable. */
static void ntl_frame(ImDrawList *dl, ImVec2 a, ImVec2 b, float fs,
                      float header_h, float op, bool glow) {
  float rnd = 0.85f * fs;
  ImDrawList_AddRectFilled(dl, a, b, ntl_a(15, 10, 30, 0.91f * op), rnd, 0);
  ImDrawList_AddRectFilled(dl, a, (ImVec2){b.x, a.y + header_h},
                           ntl_a(70, 42, 130, 0.84f * op), rnd,
                           ImDrawFlags_RoundCornersTop);
  ImDrawList_AddRect(dl, a, b,
                     glow ? ntl_a(120, 230, 160, 0.9f)
                          : ntl_a(176, 148, 245, 0.18f + 0.30f * op),
                     rnd, 0, fmaxf(1.0f, fs * (glow ? 0.12f : 0.075f)));
}

/* Rounded button with a centred label. ca = control alpha (controls fade
 * less than the panel so they stay usable). */
static bool ntl_chip(ImDrawList *dl, ImFont *f, float px, const char *id,
                     const char *label, ImVec2 pos, ImVec2 size, ImU32 bg,
                     ImU32 hot, ImU32 fg, float rnd) {
  igSetCursorScreenPos(pos);
  bool clicked = igInvisibleButton(id, size, 0);
  bool is_hot = igIsItemHovered(0) || igIsItemActive();
  ImDrawList_AddRectFilled(dl, pos, (ImVec2){pos.x + size.x, pos.y + size.y},
                           is_hot ? hot : bg, rnd, 0);
  ntl_text_c(dl, f, px, pos, (ImVec2){pos.x + size.x, pos.y + size.y}, fg,
             label, false);
  return clicked;
}

typedef struct {
  float x0, x1, x, y, rowh, gap;
} ntl_flow;
static ImVec2 ntl_flow_next(ntl_flow *fl, float w) {
  if (fl->x > fl->x0 && fl->x + w > fl->x1) {
    fl->x = fl->x0;
    fl->y += fl->rowh + fl->gap;
  }
  ImVec2 p = {fl->x, fl->y};
  fl->x += w + fl->gap;
  return p;
}

static void ntl_win_rect(ImGuiViewport *vp, float rx, float ry, float rw,
                         float rh, float minw, float minh, ImVec2 *pos,
                         ImVec2 *size) {
  float maxw = vp->WorkSize.x - 12.0f, maxh = vp->WorkSize.y - 12.0f;
  size->x = ntl_clampf(rw * vp->WorkSize.x, fminf(minw, maxw), maxw);
  size->y = ntl_clampf(rh * vp->WorkSize.y, fminf(minh, maxh), maxh);
  pos->x = ntl_clampf(vp->WorkPos.x + rx * vp->WorkSize.x, vp->WorkPos.x,
                      vp->WorkPos.x + vp->WorkSize.x - size->x);
  pos->y = ntl_clampf(vp->WorkPos.y + ry * vp->WorkSize.y, vp->WorkPos.y,
                      vp->WorkPos.y + vp->WorkSize.y - size->y);
}

/* Drag handle. Call right after the InvisibleButton that is the handle.
 * `kind` identifies the handle (S.drag_kind). While the finger / mouse is
 * dragging, out_dx/out_dy are the offset from where it went down. Returns
 * true while dragging. *released is set on the frame a real drag ends. */
static bool ntl_drag(int kind, ImVec2 cur_pos, ImVec2 cur_size, float *out_dx,
                     float *out_dy, bool *released) {
  ImGuiIO *io = igGetIO_Nil();
  if (released) *released = false;
  if (igIsItemActivated()) {
    S.drag_kind = kind;
    S.drag_moved = false;
    S.drag_pos0 = cur_pos;
    S.drag_size0 = cur_size;
  }
  bool dragging = false;
  if (igIsItemActive() && S.drag_kind == kind) {
    float dx = io->MousePos.x - io->MouseClickedPos[0].x;
    float dy = io->MousePos.y - io->MouseClickedPos[0].y;
    if (!S.drag_moved && (fabsf(dx) > io->MouseDragThreshold ||
                          fabsf(dy) > io->MouseDragThreshold))
      S.drag_moved = true;
    if (S.drag_moved) {
      *out_dx = dx;
      *out_dy = dy;
      dragging = true;
    }
  }
  if (igIsItemDeactivated() && S.drag_kind == kind) {
    if (released) *released = S.drag_moved;
    S.drag_kind = 0;
  }
  return dragging;
}

static void ntl_store_rect(ImGuiViewport *vp, ImVec2 pos, ImVec2 size,
                           float *rx, float *ry, float *rw, float *rh) {
  if (vp->WorkSize.x <= 0 || vp->WorkSize.y <= 0) return;
  if (rx) *rx = (pos.x - vp->WorkPos.x) / vp->WorkSize.x;
  if (ry) *ry = (pos.y - vp->WorkPos.y) / vp->WorkSize.y;
  if (rw) *rw = size.x / vp->WorkSize.x;
  if (rh) *rh = size.y / vp->WorkSize.y;
}

/* ------------------------- messages / unread ------------------------ */
static int ntl_unread_count(void) {
  int n = 0;
  for (int i = 0; i < S.history_count; ++i) {
    int idx = (S.history_start + i) % NTL_CHAT_HISTORY_MAX;
    if (!S.history[idx].own && S.history[idx].seq > S.last_seen_seq) n++;
  }
  return n;
}

static void ntl_mark_read(void) {
  S.last_seen_seq = S.msg_seq;
  S.div_active = false;
  S.div_scroll = false;
  S.viewing = false;
}

/* Send a ready-made text (quick message, SOS) through the normal chat queue
 * without disturbing whatever is half-typed in the input box. */
static void ntl_send_text(const user_settings *us, const char *text) {
  char keep[sizeof S.input];
  memcpy(keep, S.input, sizeof keep);
  snprintf(S.input, sizeof S.input, "%s", text);
  ntl_queue_message(us);
  memcpy(S.input, keep, sizeof S.input);
  S.scroll_chat_bottom = true;
}

static void ntl_sos_press(const user_settings *us) {
  if (global_chat_sos_toggle()) {
    /* The NTL feed carries sos=true from the next poll; the chat line makes
       sure teammates see it even if their client ignores the flag. */
    if (us->ntl_sos_send_help) ntl_send_text(us, "Help me!");
    S.next_poll = 0.0;
  } else {
    S.next_poll = 0.0;
  }
}

/* Who needs help right now (feed flag, JSR relay, or an "SOS" chat line). */
static bool ntl_sos_banner_name(tenv *env, char *out, size_t cap) {
  user_settings *us = &env->usr->usrs;
  for (int i = 0; i < S.count; ++i) {
    if (!S.members[i].sos) continue;
    const char *nm = ntl_clean_name(S.members[i].nick);
    if (us->nickname[0] && !strcmp(nm, us->nickname)) continue;
    snprintf(out, cap, "%s", nm);
    return true;
  }
  global_chat_teammate tm[16];
  int n = global_chat_get_teammates(env, tm, 16);
  for (int i = 0; i < n; ++i) {
    if (!tm[i].sos) continue;
    if (us->nickname[0] && !strcmp(tm[i].nickname, us->nickname)) continue;
    snprintf(out, cap, "%s", tm[i].nickname);
    return true;
  }
  if (mg_millis() / 1000.0 < S.sos_msg_until) {
    snprintf(out, cap, "%s", S.sos_msg_name);
    return true;
  }
  return false;
}

static bool ntl_msg_is_sos(const char *t) {
  /* "SOS ..." or the NTL extension's own "Help me!" */
  return (!strncasecmp(t, "sos", 3) && !isalnum((unsigned char)t[3])) ||
         (!strncasecmp(t, "help me", 7) && !isalnum((unsigned char)t[7]));
}

/* ---------------------------- chat box ------------------------------ */
static void ntl_draw_chat_box(tenv *env, ImGuiViewport *vp, float u) {
  user_settings *us = &env->usr->usrs;
  bool adjusting = S.adjust != NTL_CHAT_ADJUST_NONE;
  bool collapsed = us->ntl_chat_minimized && !adjusting;
  int level = ntl_status_level(us);
  float op = ntl_clampf(us->ntl_chat_opacity, 0.0f, 1.0f);
  float ca = 0.45f + 0.55f * op; /* control alpha */
  float bub = 0.30f + 0.70f * op; /* bubble alpha */
  float usr_scale = ntl_clampf(us->ntl_chat_text_scale, 0.5f, 2.0f);
  ImFont *font = ntl_pick_font(env, us->ntl_chat_font, false);
  ImFont *bold = ntl_pick_font(env, us->ntl_chat_font, true);

  ImVec2 pos, size;
  ntl_win_rect(vp, us->ntl_chat_rel_x, us->ntl_chat_rel_y, us->ntl_chat_rel_w,
               us->ntl_chat_rel_h, 280.0f * u, 220.0f * u, &pos, &size);

  /* The text size follows the box: scale by how much bigger/smaller the box is
     than the default one (geometric mean of width and height). */
  float ref_w = 0.22f * vp->WorkSize.x, ref_h = 0.40f * vp->WorkSize.y;
  float box_scale = collapsed ? 1.0f
                              : ntl_clampf(sqrtf((size.x / ref_w) * (size.y / ref_h)),
                                           0.75f, 2.4f);
  float fs = ntl_px(ntl_clampf(19.0f * u * box_scale * usr_scale, 12.0f, 72.0f));

  long unread = ntl_unread_count();
  char sos_who[64] = "";
  bool sos_alert = ntl_sos_banner_name(env, sos_who, sizeof sos_who);
  bool my_sos = global_chat_is_sos_active();

  if (collapsed) {
    ImVec2 tsz = ntl_measure(bold, fs * 0.95f, "TEAM CHAT", 0.0f);
    size = (ImVec2){tsz.x + fs * (unread > 0 || sos_alert ? 6.2f : 3.2f),
                    fs * 2.5f};
    pos.x = ntl_clampf(pos.x, vp->WorkPos.x,
                       vp->WorkPos.x + vp->WorkSize.x - size.x);
    pos.y = ntl_clampf(pos.y, vp->WorkPos.y,
                       vp->WorkPos.y + vp->WorkSize.y - size.y);
  }

  igSetNextWindowPos(pos, ImGuiCond_Always, (ImVec2){0, 0});
  igSetNextWindowSize(size, ImGuiCond_Always);

  ImGuiWindowFlags wf = ImGuiWindowFlags_NoTitleBar |
                        ImGuiWindowFlags_NoCollapse |
                        ImGuiWindowFlags_NoSavedSettings |
                        ImGuiWindowFlags_NoScrollbar |
                        ImGuiWindowFlags_NoScrollWithMouse |
                        ImGuiWindowFlags_NoBackground |
                        ImGuiWindowFlags_NoMove | ImGuiWindowFlags_NoResize;

  igPushStyleVar_Vec2(ImGuiStyleVar_WindowPadding, (ImVec2){0, 0});
  igPushStyleVar_Float(ImGuiStyleVar_WindowBorderSize, 0.0f);
  igPushStyleVar_Float(ImGuiStyleVar_WindowRounding, 0.0f);
  igPushFont(font, fs);

  if (igBegin("##ntl_chat_box", NULL, wf)) {
    ImVec2 wp, ws;
    igGetWindowPos(&wp);
    igGetWindowSize(&ws);
#ifdef ANDROID
    android_ui_capture_rect(wp.x, wp.y, wp.x + ws.x, wp.y + ws.y);
#endif
    ImDrawList *dl = igGetWindowDrawList();
    ImVec2 br = {wp.x + ws.x, wp.y + ws.y};
    float lh = igGetTextLineHeight();
    float pulse = 0.5f + 0.5f * sinf((float)igGetTime() * 5.0f);

    if (collapsed) {
      /* ---------------- collapsed pill ---------------- */
      if (S.viewing) ntl_mark_read();
      bool hot = unread > 0 || sos_alert;
      ImU32 bg = sos_alert ? ntl_a(120, 24, 34, 0.55f + 0.4f * pulse)
                           : ntl_a(40, 26, 80, 0.55f + 0.4f * op);
      ImU32 edge = hot ? ntl_a(255, 85, 100, 0.9f) : ntl_a(176, 148, 245, 0.55f);
      ImDrawList_AddRectFilled(dl, wp, br, bg, ws.y * 0.5f, 0);
      ImDrawList_AddRect(dl, wp, br, edge, ws.y * 0.5f, 0, fmaxf(1.0f, fs * 0.1f));
      ImDrawList_AddCircleFilled(dl, (ImVec2){wp.x + fs * 1.1f, wp.y + ws.y * 0.5f},
                                 fs * 0.28f, ntl_status_u32(level), 14);
      ntl_text(dl, bold, fs * 0.95f,
               (ImVec2){wp.x + fs * 1.8f, wp.y + (ws.y - lh) * 0.5f},
               IM_COL32(244, 238, 255, 255), "TEAM CHAT", 0.0f, true);
      if (hot) {
        /* Notification: pulsing red dot (+ count) at the right end. */
        ImVec2 c = {br.x - fs * 2.2f, wp.y + ws.y * 0.5f};
        float r = fs * 0.46f;
        ImDrawList_AddCircleFilled(dl, c, r + fs * 0.35f * pulse,
                                   ntl_a(255, 60, 80, 0.28f * (1.0f - pulse)), 24);
        ImDrawList_AddCircleFilled(dl, c, r, IM_COL32(240, 50, 70, 255), 20);
        ImDrawList_AddCircle(dl, c, r, IM_COL32(255, 200, 205, 230), 20,
                             fmaxf(1.0f, fs * 0.06f));
        char b[16];
        if (sos_alert) snprintf(b, sizeof b, "SOS");
        else snprintf(b, sizeof b, "%ld", unread > 99 ? 99L : unread);
        ntl_text(dl, bold, fs * 0.9f,
                 (ImVec2){c.x + r + fs * 0.35f, wp.y + (ws.y - lh * 0.9f) * 0.5f},
                 IM_COL32(255, 235, 238, 255), b, 0.0f, true);
      }
      igSetCursorScreenPos(wp);
      bool clicked = igInvisibleButton("##ntl_open", ws, 0);
      float dx = 0, dy = 0;
      bool rel = false;
      if (ntl_drag(5, pos, size, &dx, &dy, &rel)) {
        ImVec2 np = {ntl_clampf(S.drag_pos0.x + dx, vp->WorkPos.x,
                                vp->WorkPos.x + vp->WorkSize.x - size.x),
                     ntl_clampf(S.drag_pos0.y + dy, vp->WorkPos.y,
                                vp->WorkPos.y + vp->WorkSize.y - size.y)};
        ntl_store_rect(vp, np, size, &us->ntl_chat_rel_x, &us->ntl_chat_rel_y,
                       NULL, NULL);
      }
      if (rel) save_user_settings(us);
      if (clicked && !S.drag_moved && !rel) {
        us->ntl_chat_minimized = false;
        S.box_view = 0;
        save_user_settings(us);
      }
    } else {
      /* ---------------- expanded box ---------------- */
      float pad = 0.55f * fs;
      float hh = 2.2f * fs;
      float bh = 1.5f * fs;
      float gap = 0.4f * fs;
      ntl_frame(dl, wp, br, fs, hh, op, adjusting);
      ImDrawList_AddCircleFilled(dl, (ImVec2){wp.x + fs * 1.0f, wp.y + hh * 0.5f},
                                 fs * 0.28f, ntl_status_u32(level), 14);

      /* header buttons, right to left */
      float by = wp.y + (hh - bh) * 0.5f;
      float x = br.x - pad - bh * 1.25f;
      float left_limit; /* leftmost x used by buttons */
      /* The drag handle is submitted first so the buttons sit on top of it. */
      float pl_w;
      char pl_label[24];
      snprintf(pl_label, sizeof pl_label, "Team %d", S.count);
      ImVec2 pls = ntl_measure(bold, fs * 0.85f, pl_label, 0.0f);
      pl_w = pls.x + fs * 1.2f;
      left_limit = x - gap - bh * 1.25f - gap - pl_w;
      igSetCursorScreenPos(wp);
      igInvisibleButton("##ntl_hdr", (ImVec2){fmaxf(left_limit - wp.x - gap, 10.0f), hh}, 0);
      {
        float dx = 0, dy = 0;
        bool rel = false;
        if (ntl_drag(1, pos, size, &dx, &dy, &rel)) {
          ImVec2 np = {ntl_clampf(S.drag_pos0.x + dx, vp->WorkPos.x,
                                  vp->WorkPos.x + vp->WorkSize.x - size.x),
                       ntl_clampf(S.drag_pos0.y + dy, vp->WorkPos.y,
                                  vp->WorkPos.y + vp->WorkSize.y - size.y)};
          ntl_store_rect(vp, np, size, &us->ntl_chat_rel_x, &us->ntl_chat_rel_y,
                         NULL, NULL);
        }
        if (rel) save_user_settings(us);
      }
      /* title (only if it fits next to the buttons) */
      {
        ImVec2 tsz = ntl_measure(bold, fs * 0.95f, "TEAM CHAT", 0.0f);
        if (wp.x + fs * 1.8f + tsz.x < left_limit - gap)
          ntl_text(dl, bold, fs * 0.95f,
                   (ImVec2){wp.x + fs * 1.8f, wp.y + (hh - tsz.y) * 0.5f},
                   IM_COL32(255, 255, 255, 255), "TEAM CHAT", 0.0f, true);
      }

      ImU32 c_bg = ntl_a(48, 36, 82, 0.9f * ca);
      ImU32 c_hot = ntl_a(100, 72, 170, 0.95f);
      ImU32 c_fg = IM_COL32(244, 238, 255, 255);
      float cr = 0.5f * fs;

      /* minimize */
      if (ntl_chip(dl, bold, fs * 0.85f, "##ntl_min", "", (ImVec2){x, by},
                   (ImVec2){bh * 1.25f, bh}, c_bg, c_hot, c_fg, cr) &&
          !adjusting) {
        us->ntl_chat_minimized = true;
        ntl_mark_read();
        save_user_settings(us);
      }
      ImDrawList_AddLine(dl, (ImVec2){x + bh * 0.4f, by + bh * 0.5f},
                         (ImVec2){x + bh * 0.85f, by + bh * 0.5f}, c_fg,
                         fmaxf(1.5f, fs * 0.11f));
      x -= gap + bh * 1.25f;
      /* options (three slider lines) */
      bool opt_on = S.box_view == 1;
      if (ntl_chip(dl, bold, fs * 0.85f, "##ntl_opt", "", (ImVec2){x, by},
                   (ImVec2){bh * 1.25f, bh},
                   opt_on ? ntl_a(135, 78, 235, 0.95f) : c_bg, c_hot, c_fg, cr))
        S.box_view = opt_on ? 0 : 1;
      for (int i = 0; i < 3; ++i) {
        float ly = by + bh * (0.28f + 0.22f * i);
        ImDrawList_AddLine(dl, (ImVec2){x + bh * 0.28f, ly},
                           (ImVec2){x + bh * 0.97f, ly}, c_fg, fmaxf(1.2f, fs * 0.08f));
        float kx = x + bh * (0.45f + 0.28f * ((i * 2 + 1) % 3) * 0.5f);
        ImDrawList_AddCircleFilled(dl, (ImVec2){kx, ly}, fs * 0.15f, c_fg, 10);
      }
      x -= gap + pl_w;
      if (ntl_chip(dl, bold, fs * 0.85f, "##ntl_pl", pl_label, (ImVec2){x, by},
                   (ImVec2){pl_w, bh},
                   us->ntl_players_visible ? ntl_a(135, 78, 235, 0.95f) : c_bg,
                   c_hot, c_fg, cr)) {
        us->ntl_players_visible = !us->ntl_players_visible;
        save_user_settings(us);
      }

      float y = wp.y + hh + 0.3f * fs;

      /* ---- opacity slider ---- */
      {
        float rh = 1.7f * fs;
        ImFont *sf = font;
        float spx = fs * 0.8f;
        ImVec2 ls = ntl_measure(sf, spx, "Opacity", 0.0f);
        char pct[8];
        snprintf(pct, sizeof pct, "%d%%", (int)(op * 100.0f + 0.5f));
        ImVec2 ps = ntl_measure(sf, spx, "100%", 0.0f);
        ntl_text(dl, sf, spx, (ImVec2){wp.x + pad, y + (rh - ls.y) * 0.5f},
                 ntl_a(205, 195, 240, 0.95f), "Opacity", 0.0f, true);
        float tx0 = wp.x + pad + ls.x + 0.7f * fs;
        float tx1 = br.x - pad - ps.x - 0.7f * fs;
        float tw = fmaxf(tx1 - tx0, 20.0f);
        float ty = y + rh * 0.5f;
        float th = fmaxf(3.0f, fs * 0.30f);
        float t = ntl_clampf((op - 0.0f) / 1.0f, 0.0f, 1.0f);
        igSetCursorScreenPos((ImVec2){tx0 - fs * 0.5f, y});
        igInvisibleButton("##ntl_op", (ImVec2){tw + fs, rh}, 0);
        if (igIsItemActive()) {
          float nt = ntl_clampf((igGetIO_Nil()->MousePos.x - tx0) / tw, 0.0f, 1.0f);
          us->ntl_chat_opacity = nt < 0.02f ? 0.02f : nt;
          op = us->ntl_chat_opacity;
          t = nt;
        }
        if (igIsItemDeactivated()) save_user_settings(us);
        ImDrawList_AddRectFilled(dl, (ImVec2){tx0, ty - th * 0.5f},
                                 (ImVec2){tx0 + tw, ty + th * 0.5f},
                                 ntl_a(255, 255, 255, 0.22f), th * 0.5f, 0);
        ImDrawList_AddRectFilled(dl, (ImVec2){tx0, ty - th * 0.5f},
                                 (ImVec2){tx0 + tw * t, ty + th * 0.5f},
                                 ntl_a(160, 120, 255, 0.95f), th * 0.5f, 0);
        ImDrawList_AddCircleFilled(dl, (ImVec2){tx0 + tw * t, ty}, fs * 0.5f,
                                   IM_COL32(240, 232, 255, 255), 18);
        ImDrawList_AddCircle(dl, (ImVec2){tx0 + tw * t, ty}, fs * 0.5f,
                             ntl_a(120, 80, 220, 1.0f), 18, fmaxf(1.0f, fs * 0.07f));
        ntl_text(dl, sf, spx, (ImVec2){br.x - pad - ps.x, y + (rh - ps.y) * 0.5f},
                 ntl_a(205, 195, 240, 0.95f), pct, 0.0f, true);
        y += rh;
      }

      /* ---- SOS + quick messages ---- */
      {
        float ch = 1.65f * fs, cpx = fs * 0.85f;
        ntl_flow fl = {wp.x + pad, br.x - pad, wp.x + pad, y, ch, 0.4f * fs};
        /* SOS */
        char sl[24];
        if (my_sos) {
          long long rem = global_chat_sos_remaining_ms() / 1000;
          snprintf(sl, sizeof sl, "SOS %d:%02d", (int)(rem / 60), (int)(rem % 60));
        } else {
          snprintf(sl, sizeof sl, "SOS");
        }
        ImVec2 sz0 = ntl_measure(bold, cpx, sl, 0.0f);
        float sw = fmaxf(sz0.x + 1.4f * fs, 3.4f * fs);
        ImVec2 sp = ntl_flow_next(&fl, sw);
        ImU32 sbg = my_sos ? ntl_a(225, 40, 52, 0.65f + 0.35f * pulse)
                           : ntl_a(150, 30, 40, 0.9f * ca);
        if (ntl_chip(dl, bold, cpx, "##ntl_sos", sl, sp, (ImVec2){sw, ch}, sbg,
                     ntl_a(235, 60, 70, 0.98f), IM_COL32(255, 240, 240, 255),
                     0.55f * fs) && !adjusting)
          ntl_sos_press(us);
        if (my_sos)
          ImDrawList_AddRect(dl, sp, (ImVec2){sp.x + sw, sp.y + ch},
                             ntl_a(255, 190, 190, 0.9f), 0.55f * fs, 0,
                             fmaxf(1.0f, fs * 0.09f));
        /* quick messages */
        for (int i = 0; i < GLOBAL_CHAT_QM_SLOTS; ++i) {
          char ql[16], qt[96];
          global_chat_qm_get(i, ql, sizeof ql, qt, sizeof qt);
          if (!ql[0] || !qt[0]) continue;
          ImVec2 qs = ntl_measure(bold, cpx, ql, 0.0f);
          float qw = fmaxf(qs.x + 1.4f * fs, 3.0f * fs);
          ImVec2 qp = ntl_flow_next(&fl, qw);
          if (qp.y + ch > y + 2.0f * ch + fl.gap + 1.0f) continue; /* max 2 rows */
          char qid[24];
          snprintf(qid, sizeof qid, "##ntl_qm%d", i);
          if (ntl_chip(dl, bold, cpx, qid, ql, qp, (ImVec2){qw, ch},
                       ntl_a(70, 52, 120, 0.9f * ca), ntl_a(125, 90, 210, 0.98f),
                       IM_COL32(244, 238, 255, 255), 0.55f * fs) && !adjusting &&
              ntl_creds_ok(us))
            ntl_send_text(us, qt);
        }
        y = fl.y + ch + 0.35f * fs;
      }

      /* ---- SOS banner ---- */
      if (sos_alert) {
        float bhh = 1.75f * fs;
        ImVec2 a = {wp.x + pad, y}, b = {br.x - pad, y + bhh};
        ImDrawList_AddRectFilled(dl, a, b, ntl_a(190, 30, 44, 0.62f + 0.3f * pulse),
                                 0.55f * fs, 0);
        ImDrawList_AddRect(dl, a, b, ntl_a(255, 170, 175, 0.95f), 0.55f * fs, 0,
                           fmaxf(1.0f, fs * 0.09f));
        char bt[112];
        snprintf(bt, sizeof bt, "SOS  -  %s needs help!", sos_who);
        ntl_text_c(dl, bold, fs * 0.9f, a, b, IM_COL32(255, 244, 244, 255), bt, true);
        igSetCursorScreenPos(a);
        if (igInvisibleButton("##ntl_sos_banner", (ImVec2){b.x - a.x, bhh}, 0))
          S.sos_msg_until = 0.0; /* dismiss the chat-based alert */
        y += bhh + 0.35f * fs;
      }

      /* ---- main area ---- */
      float grip = 1.3f * fs;
      float in_h = 2.0f * fs;
      bool chat_view = S.box_view == 0;
      float area_bottom = br.y - grip - (chat_view ? in_h + 0.4f * fs : 0.0f);
      ImVec2 area_pos = {wp.x + pad, y};
      ImVec2 area_size = {ws.x - pad * 2.0f, area_bottom - y};
      if (area_size.y < 30.0f) area_size.y = 30.0f;

      bool jump_show = false;
      if (chat_view) {
        /* ================= messages ================= */
        if (!S.viewing) {
          S.viewing = true;
          if (unread > 0) {
            S.div_active = true;
            S.div_scroll = true;
            S.div_after = S.last_seen_seq;
            S.open_grace = 3; /* the list is not laid out yet */
          } else {
            S.div_active = false;
            S.scroll_chat_bottom = true;
          }
        }
        float jump_h = 1.8f * fs;
        bool reserve_jump = S.jump_show;
        ImVec2 msg_size = area_size;
        if (reserve_jump) msg_size.y -= jump_h + 0.3f * fs;
        if (msg_size.y < 30.0f) msg_size.y = 30.0f;

        igSetCursorScreenPos(area_pos);
        igPushStyleVar_Float(ImGuiStyleVar_ScrollbarSize, 0.3f * fs);
        igPushStyleColor_Vec4(ImGuiCol_ScrollbarBg, (ImVec4){0, 0, 0, 0});
        igBeginChild_Str("##ntl_msgs", msg_size, 0, ImGuiWindowFlags_NoBackground);
        ImDrawList *cdl = igGetWindowDrawList();
        ImVec2 avail;
        igGetContentRegionAvail(&avail);
        float cw = avail.x;
        bool at_bottom = igGetScrollY() >= igGetScrollMaxY() - 2.0f;

        if (S.history_count == 0) {
          const char *hint = !ntl_creds_ok(us)
              ? "Add your Team ID and Auth key in TEAM CHAT settings."
              : level == 0 ? "No messages yet. Say hi to your team!"
                           : "Connecting to your team...";
          ImVec2 cp;
          igGetCursorScreenPos(&cp);
          ntl_text(cdl, font, fs * 0.9f, (ImVec2){cp.x + 0.3f * fs, cp.y + 0.6f * fs},
                   ntl_a(205, 195, 240, 0.85f), hint, cw - 0.6f * fs, true);
          igDummy((ImVec2){cw, 3.0f * fs});
        }

        float bpad = 0.55f * fs, gap_y = 0.4f * fs;
        float max_bub = cw * 0.9f;
        float wrap_w = max_bub - bpad * 2.0f;
        bool divider_scrolled = false;
        bool divider_drawn = false;
        for (int i = 0; i < S.history_count; ++i) {
          int idx = (S.history_start + i) % NTL_CHAT_HISTORY_MAX;
          const char *nm = S.history[idx].nick;
          const char *tx = S.history[idx].text;
          bool own = S.history[idx].own || (us->nickname[0] && !strcmp(nm, us->nickname));
          bool is_sos = !own && ntl_msg_is_sos(tx);

          if (S.div_active && !divider_drawn && S.history[idx].seq > S.div_after &&
              !own) {
            divider_drawn = true;
            ImVec2 dp;
            igGetCursorScreenPos(&dp);
            const char *dtxt = "NEW MESSAGES";
            ImVec2 dts = ntl_measure(bold, fs * 0.8f, dtxt, 0.0f);
            float dh = dts.y + 0.5f * fs;
            float mid = dp.y + dh * 0.5f;
            float cx = dp.x + cw * 0.5f;
            float g = 0.6f * fs;
            ImU32 lc = ntl_a(245, 100, 110, 0.75f);
            ImDrawList_AddLine(cdl, (ImVec2){dp.x + 2.0f, mid},
                               (ImVec2){cx - dts.x * 0.5f - g, mid}, lc,
                               fmaxf(1.0f, fs * 0.07f));
            ImDrawList_AddLine(cdl, (ImVec2){cx + dts.x * 0.5f + g, mid},
                               (ImVec2){dp.x + cw - 2.0f, mid}, lc,
                               fmaxf(1.0f, fs * 0.07f));
            ntl_text(cdl, bold, fs * 0.8f,
                     (ImVec2){cx - dts.x * 0.5f, dp.y + (dh - dts.y) * 0.5f},
                     ntl_a(250, 120, 128, 1.0f), dtxt, 0.0f, true);
            igDummy((ImVec2){cw, dh + 0.2f * fs});
            if (S.div_scroll) {
              igSetScrollHereY(0.08f);
              S.div_scroll = false;
              divider_scrolled = true;
            }
          }

          ImVec2 nsz = {0, 0};
          if (!own) nsz = ntl_measure(bold, fs * 0.88f, nm, 0.0f);
          ImVec2 tsz = ntl_measure(font, fs, tx, wrap_w);
          float bw = fmaxf(nsz.x, tsz.x) + bpad * 2.0f;
          float bhh = tsz.y + (own ? 0.0f : nsz.y + 0.1f * fs) + bpad * 1.4f;
          ImVec2 row;
          igGetCursorScreenPos(&row);
          float bx = own ? row.x + cw - bw : row.x;
          ImU32 bcol = is_sos  ? ntl_a(170, 36, 48, bub)
                     : own     ? ntl_a(118, 70, 215, bub)
                               : ntl_a(44, 34, 78, bub);
          ImDrawList_AddRectFilled(cdl, (ImVec2){bx, row.y},
                                   (ImVec2){bx + bw, row.y + bhh}, bcol,
                                   0.7f * fs, 0);
          float ty = row.y + bpad * 0.7f;
          if (!own) {
            ntl_text(cdl, bold, fs * 0.88f, (ImVec2){bx + bpad, ty},
                     ntl_name_u32(nm), nm, 0.0f, true);
            ty += nsz.y + 0.1f * fs;
          }
          ntl_text(cdl, font, fs, (ImVec2){bx + bpad, ty},
                   IM_COL32(245, 241, 255, 255), tx, wrap_w, true);
          igDummy((ImVec2){cw, bhh + gap_y});
        }

        if (!divider_drawn) S.div_scroll = false;
        if (!divider_scrolled && (S.scroll_chat_bottom || at_bottom)) {
          igSetScrollHereY(1.0f);
          S.scroll_chat_bottom = false;
          at_bottom = true;
        }
        if (igIsWindowHovered(0) && !igIsAnyItemActive() &&
            igIsMouseDragging(0, 6.0f))
          igSetScrollY_Float(igGetScrollY() - igGetIO_Nil()->MouseDelta.y);
        igEndChild();
        igPopStyleColor(1);
        igPopStyleVar(1);

        /* Read tracking (Discord style): everything counts as seen once the
           player is at the bottom; if new messages arrive while scrolled up,
           the NEW MESSAGES line is drawn at the first unseen one. */
        if (S.open_grace > 0) {
          S.open_grace--;
        } else if (at_bottom) {
          S.last_seen_seq = S.msg_seq;
        } else if (S.msg_seq > S.last_seen_seq && !S.div_active) {
          bool others_new = false;
          for (int i = 0; i < S.history_count; ++i) {
            int idx = (S.history_start + i) % NTL_CHAT_HISTORY_MAX;
            if (!S.history[idx].own && S.history[idx].seq > S.last_seen_seq)
              others_new = true;
          }
          if (others_new) {
            S.div_active = true;
            S.div_after = S.last_seen_seq;
          }
        }
        long still_unread = ntl_unread_count();
        jump_show = !at_bottom && still_unread > 0;
        if (jump_show) {
          char jt[40];
          snprintf(jt, sizeof jt, "v  %ld new message%s", still_unread,
                   still_unread == 1 ? "" : "s");
          ImVec2 js = ntl_measure(bold, fs * 0.88f, jt, 0.0f);
          float jw = js.x + 2.0f * fs;
          ImVec2 jp = {wp.x + (ws.x - jw) * 0.5f,
                       area_pos.y + msg_size.y + 0.3f * fs};
          if (ntl_chip(dl, bold, fs * 0.88f, "##ntl_jump", jt, jp,
                       (ImVec2){jw, jump_h}, ntl_a(205, 55, 75, 0.95f),
                       ntl_a(235, 80, 100, 1.0f), IM_COL32(255, 240, 242, 255),
                       0.9f * fs))
            S.scroll_chat_bottom = true;
        }

        /* ---- input row ---- */
        float iy = br.y - grip - in_h;
        float send_w = 4.4f * fs;
        igSetCursorScreenPos((ImVec2){wp.x + pad, iy});
        igPushStyleVar_Float(ImGuiStyleVar_FrameRounding, 0.7f * fs);
        igPushStyleVar_Vec2(ImGuiStyleVar_FramePadding,
                            (ImVec2){0.7f * fs, (in_h - lh) * 0.5f});
        igPushStyleColor_Vec4(ImGuiCol_FrameBg, (ImVec4){1, 1, 1, 0.07f + 0.10f * ca});
        igSetNextItemWidth(ws.x - pad * 2.0f - send_w - 0.4f * fs);
        bool submitted = igInputTextWithHint(
            "##ntl_chat_in", "Message your team...", S.input, sizeof S.input,
            ImGuiInputTextFlags_EnterReturnsTrue, NULL, NULL);
        igPopStyleColor(1);
        igPopStyleVar(2);
        bool sent = ntl_chip(dl, bold, fs * 0.9f, "##ntl_send", "Send",
                             (ImVec2){br.x - pad - send_w, iy},
                             (ImVec2){send_w, in_h},
                             S.input[0] ? ntl_a(135, 78, 235, 0.98f)
                                        : ntl_a(48, 36, 82, 0.9f * ca),
                             ntl_a(160, 110, 250, 1.0f), IM_COL32(244, 238, 255, 255),
                             0.7f * fs);
        if ((submitted || sent) && ntl_creds_ok(us)) {
          ntl_queue_message(us);
          S.scroll_chat_bottom = true;
        }
        if (submitted) igSetKeyboardFocusHere(-1);
      } else {
        /* ================= options ================= */
        if (S.viewing) ntl_mark_read();
        igSetCursorScreenPos(area_pos);
        igPushStyleVar_Float(ImGuiStyleVar_ScrollbarSize, 0.3f * fs);
        igPushStyleColor_Vec4(ImGuiCol_ScrollbarBg, (ImVec4){0, 0, 0, 0});
        igBeginChild_Str("##ntl_opts", area_size, 0, ImGuiWindowFlags_NoBackground);
        ImDrawList *cdl = igGetWindowDrawList();
        ImVec2 start;
        igGetCursorScreenPos(&start);
        ImVec2 av;
        igGetContentRegionAvail(&av);
        float cw = av.x;
        float oy = start.y;
        float ch = 1.7f * fs, cpx = fs * 0.88f, og = 0.4f * fs;
        ImU32 off_bg = ntl_a(48, 36, 82, 0.9f * ca);
        ImU32 on_bg = ntl_a(135, 78, 235, 0.98f);
        ImU32 hot = ntl_a(110, 80, 190, 0.98f);
        ImU32 fg = IM_COL32(244, 238, 255, 255);
        ImU32 lab = ntl_a(190, 178, 230, 0.95f);

        ntl_text(cdl, bold, fs * 0.78f, (ImVec2){start.x, oy}, lab, "FONT", 0.0f, true);
        oy += fs * 1.3f;
        ntl_flow fl = {start.x, start.x + cw, start.x, oy, ch, og};
        for (int i = 0; i < NTL_FONT_COUNT; ++i) {
          ImFont *pf = ntl_pick_font(env, i, i == us->ntl_chat_font);
          ImVec2 ts = ntl_measure(pf, cpx, ntl_font_defs[i].label, 0.0f);
          float w = ts.x + 1.5f * fs;
          ImVec2 p = ntl_flow_next(&fl, w);
          char id[24];
          snprintf(id, sizeof id, "##ntl_font%d", i);
          if (ntl_chip(cdl, pf, cpx, id, ntl_font_defs[i].label, p, (ImVec2){w, ch},
                       i == us->ntl_chat_font ? on_bg : off_bg, hot, fg, 0.55f * fs)) {
            us->ntl_chat_font = i;
            save_user_settings(us);
          }
        }
        oy = fl.y + ch + 0.7f * fs;

        ntl_text(cdl, bold, fs * 0.78f, (ImVec2){start.x, oy}, lab, "TEXT SIZE",
                 0.0f, true);
        oy += fs * 1.3f;
        igSetCursorScreenPos((ImVec2){start.x, oy});
        igPushStyleVar_Float(ImGuiStyleVar_FrameRounding, 0.6f * fs);
        igPushStyleVar_Float(ImGuiStyleVar_GrabRounding, 0.6f * fs);
        igPushStyleVar_Vec2(ImGuiStyleVar_FramePadding, (ImVec2){0.5f * fs, 0.3f * fs});
        igPushStyleColor_Vec4(ImGuiCol_FrameBg, (ImVec4){1, 1, 1, 0.12f});
        igSetNextItemWidth(cw);
        igSliderFloat("##ntl_tscale", &us->ntl_chat_text_scale, 0.6f, 1.8f,
                      "%.2fx", ImGuiSliderFlags_AlwaysClamp);
        if (igIsItemDeactivatedAfterEdit()) save_user_settings(us);
        igPopStyleColor(1);
        igPopStyleVar(3);
        oy += igGetFrameHeight() + 0.2f * fs + 0.7f * fs;
        ntl_text(cdl, font, fs * 0.8f, (ImVec2){start.x, oy - 0.55f * fs}, lab,
                 "(also follows the box size)", 0.0f, false);
        oy += 0.4f * fs;

        ntl_text(cdl, bold, fs * 0.78f, (ImVec2){start.x, oy}, lab, "PLAYERS BOX",
                 0.0f, true);
        oy += fs * 1.3f;
        fl = (ntl_flow){start.x, start.x + cw, start.x, oy, ch, og};
        {
          const char *l1 = us->ntl_players_visible ? "Players: ON" : "Players: OFF";
          ImVec2 p = ntl_flow_next(&fl, ntl_measure(bold, cpx, l1, 0.0f).x + 1.6f * fs);
          if (ntl_chip(cdl, bold, cpx, "##ntl_o_pv", l1, p,
                       (ImVec2){ntl_measure(bold, cpx, l1, 0.0f).x + 1.6f * fs, ch},
                       us->ntl_players_visible ? on_bg : off_bg, hot, fg, 0.55f * fs)) {
            us->ntl_players_visible = !us->ntl_players_visible;
            save_user_settings(us);
          }
          const char *l2 = us->ntl_players_stats ? "Stats: FPS / MS / score"
                                                 : "Stats: OFF (names)";
          float w2 = ntl_measure(bold, cpx, l2, 0.0f).x + 1.6f * fs;
          p = ntl_flow_next(&fl, w2);
          if (ntl_chip(cdl, bold, cpx, "##ntl_o_ps", l2, p, (ImVec2){w2, ch},
                       us->ntl_players_stats ? on_bg : off_bg, hot, fg, 0.55f * fs)) {
            us->ntl_players_stats = !us->ntl_players_stats;
            save_user_settings(us);
          }
          const char *l3 = "Move / resize players";
          float w3 = ntl_measure(bold, cpx, l3, 0.0f).x + 1.6f * fs;
          p = ntl_flow_next(&fl, w3);
          if (ntl_chip(cdl, bold, cpx, "##ntl_o_pe", l3, p, (ImVec2){w3, ch}, off_bg,
                       hot, fg, 0.55f * fs)) {
            S.players_edit = true;
            us->ntl_players_visible = true;
            S.box_view = 0;
          }
          const char *l4 = "Reset layout";
          float w4 = ntl_measure(bold, cpx, l4, 0.0f).x + 1.6f * fs;
          p = ntl_flow_next(&fl, w4);
          if (ntl_chip(cdl, bold, cpx, "##ntl_o_rs", l4, p, (ImVec2){w4, ch},
                       ntl_a(150, 30, 40, 0.9f * ca), ntl_a(220, 60, 70, 0.98f), fg,
                       0.55f * fs)) {
            us->ntl_chat_rel_x = 0.012f; us->ntl_chat_rel_y = 0.020f;
            us->ntl_chat_rel_w = 0.36f;  us->ntl_chat_rel_h = 0.44f;
            us->ntl_players_pos_custom = false;
            us->ntl_players_size_custom = false;
            us->ntl_chat_text_scale = 1.0f;
            us->ntl_players_text_scale = 1.0f;
            save_user_settings(us);
          }
        }
        oy = fl.y + ch + 0.6f * fs;
        ntl_text(cdl, font, fs * 0.8f, (ImVec2){start.x, oy}, lab,
                 "Stats shows score, rank and ping for teammates;", cw, false);
        oy += fs * 1.2f;
        ntl_text(cdl, font, fs * 0.8f, (ImVec2){start.x, oy}, lab,
                 "FPS is shown for you.", cw, false);
        oy += fs * 1.6f;

        ntl_text(cdl, bold, fs * 0.78f, (ImVec2){start.x, oy}, lab, "SOUNDS", 0.0f, true);
        oy += fs * 1.3f;
        fl = (ntl_flow){start.x, start.x + cw, start.x, oy, ch, og};
        {
          struct { const char *name; bool *flag; int snd; } snd[4] = {
              {"SOS beep", &us->ntl_beep_sos, 0},
              {"New player beep", &us->ntl_beep_new_player, 1},
              {"Chat beep", &us->ntl_beep_chat, 2},
              {"SOS posts \"Help me!\"", &us->ntl_sos_send_help, -1}};
          for (int i = 0; i < 4; ++i) {
            char lb[48];
            snprintf(lb, sizeof lb, "%s: %s", snd[i].name, *snd[i].flag ? "ON" : "OFF");
            float w = ntl_measure(bold, cpx, lb, 0.0f).x + 1.6f * fs;
            ImVec2 p = ntl_flow_next(&fl, w);
            char id[24];
            snprintf(id, sizeof id, "##ntl_o_snd%d", i);
            if (ntl_chip(cdl, bold, cpx, id, lb, p, (ImVec2){w, ch},
                         *snd[i].flag ? on_bg : off_bg, hot, fg, 0.55f * fs)) {
              *snd[i].flag = !*snd[i].flag;
              if (*snd[i].flag && snd[i].snd >= 0) ntl_play_sound(snd[i].snd);
              save_user_settings(us);
            }
          }
        }
        oy = fl.y + ch + 0.7f * fs;

        float bw = fminf(cw, 9.0f * fs);
        if (ntl_chip(cdl, bold, cpx, "##ntl_o_back", "Back to chat",
                     (ImVec2){start.x, oy}, (ImVec2){bw, ch * 1.1f}, on_bg,
                     ntl_a(160, 110, 250, 1.0f), fg, 0.6f * fs)) {
          S.box_view = 0;
          S.scroll_chat_bottom = true;
        }
        oy += ch * 1.1f + 0.5f * fs;

        igSetCursorScreenPos(start);
        igDummy((ImVec2){cw, oy - start.y});
        if (igIsWindowHovered(0) && !igIsAnyItemActive() &&
            igIsMouseDragging(0, 6.0f))
          igSetScrollY_Float(igGetScrollY() - igGetIO_Nil()->MouseDelta.y);
        igEndChild();
        igPopStyleColor(1);
        igPopStyleVar(1);
      }
      S.jump_show = jump_show;

      /* ---- bottom strip: status + resize grip ---- */
      {
        char st[48];
        snprintf(st, sizeof st, level == 0 ? "%d online" : level == 1
                 ? "connecting..." : "no team login", S.count);
        ntl_text(dl, font, fs * 0.72f,
                 (ImVec2){wp.x + pad + 0.2f * fs, br.y - grip + (grip - fs * 0.72f) * 0.4f},
                 ntl_a(190, 178, 230, 0.75f), st, 0.0f, true);
        ImVec2 gp = {br.x - grip, br.y - grip};
        igSetCursorScreenPos(gp);
        igInvisibleButton("##ntl_grip", (ImVec2){grip, grip}, 0);
        bool hotg = igIsItemHovered(0) || igIsItemActive();
        float dx = 0, dy = 0;
        bool rel = false;
        if (ntl_drag(2, pos, size, &dx, &dy, &rel)) {
          ImVec2 ns = {
              ntl_clampf(S.drag_size0.x + dx, fminf(280.0f * u, vp->WorkSize.x - 12.0f),
                         vp->WorkPos.x + vp->WorkSize.x - pos.x),
              ntl_clampf(S.drag_size0.y + dy, fminf(220.0f * u, vp->WorkSize.y - 12.0f),
                         vp->WorkPos.y + vp->WorkSize.y - pos.y)};
          ntl_store_rect(vp, pos, ns, NULL, NULL, &us->ntl_chat_rel_w,
                         &us->ntl_chat_rel_h);
        }
        if (rel) save_user_settings(us);
        ImU32 gc = hotg ? IM_COL32(255, 255, 255, 235) : ntl_a(205, 195, 245, 0.7f);
        for (int i = 0; i < 3; ++i) {
          float o = grip * (0.30f + 0.22f * i);
          ImDrawList_AddLine(dl, (ImVec2){br.x - o - 2.0f, br.y - 4.0f},
                             (ImVec2){br.x - 4.0f, br.y - o - 2.0f}, gc,
                             fmaxf(1.2f, fs * 0.08f));
        }
      }
    }
  }
  igEnd();
  igPopFont();
  igPopStyleVar(3);
}

/* --------------------------- players box ---------------------------- */
static int ntl_member_cmp(const void *a, const void *b) {
  const ntl_member *x = a, *y = b;
  return y->score - x->score;
}

static void ntl_fmt_score(char *out, size_t cap, int score) {
  if (score >= 100000) snprintf(out, cap, "%dk", score / 1000);
  else if (score >= 10000) snprintf(out, cap, "%.1fk", (double)score / 1000.0);
  else snprintf(out, cap, "%d", score);
}

static ImU32 ntl_ping_u32(int ping) {
  return ping < 80    ? IM_COL32(90, 245, 120, 255)
       : ping < 150   ? IM_COL32(255, 245, 90, 255)
       : ping < 300   ? IM_COL32(255, 170, 60, 255)
                      : IM_COL32(255, 105, 105, 255);
}

typedef struct {
  char t[16];
  ImU32 col;
} ntl_tok;

/* One row's stat tokens (score, rank, ms, fps), left to right. */
static int ntl_row_tokens(tenv *env, const ntl_member *m, bool me, bool in_game,
                          ntl_tok *tk, const global_chat_teammate *jsr, int jn) {
  game_data *g = &env->usr->gdata;
  int n = 0;
  if (!in_game) {
    snprintf(tk[n].t, sizeof tk[n].t, "menu");
    tk[n++].col = IM_COL32(170, 160, 200, 255);
    return n;
  }
  char sc[16];
  ntl_fmt_score(sc, sizeof sc, m->score);
  snprintf(tk[n].t, sizeof tk[n].t, "%s", sc);
  tk[n++].col = IM_COL32(215, 205, 245, 255);
  if (m->rank > 0) {
    snprintf(tk[n].t, sizeof tk[n].t, "#%d", m->rank);
    tk[n++].col = IM_COL32(180, 170, 215, 255);
  }
  int ping = -1, fps = -1;
  if (me) {
    if (g->conn == CONNECTED && g->curr_screen == PLAYING) {
      ping = g->data.ping;
      fps = g->data.fps;
    }
  } else {
    ping = m->ping;
    fps = m->fps;
    if (ping < 0) {
      const char *nm = ntl_clean_name(m->nick);
      for (int i = 0; i < jn; ++i)
        if (!strcmp(jsr[i].nickname, nm) && jsr[i].ping >= 0) ping = jsr[i].ping;
    }
  }
  if (ping >= 0) {
    snprintf(tk[n].t, sizeof tk[n].t, "%dms", ping);
    tk[n++].col = ntl_ping_u32(ping);
  } else {
    snprintf(tk[n].t, sizeof tk[n].t, "--ms");
    tk[n++].col = IM_COL32(150, 142, 175, 255);
  }
  if (fps >= 0 && (me || fps > 0)) {
    snprintf(tk[n].t, sizeof tk[n].t, "%dfps", fps);
    tk[n++].col = fps >= 50 ? IM_COL32(90, 245, 120, 255)
                : fps >= 30 ? IM_COL32(255, 245, 90, 255)
                            : IM_COL32(255, 105, 105, 255);
  }
  return n;
}

static bool ntl_player_in_game(const ntl_member *m) {
  return m->srv[0] && strcmp(m->srv, "_GAME_MENU_") != 0;
}

bool ntl_team_players_box_active(tenv *env) {
  if (!S.ready || !env || !env->usr) return false;
  user_settings *us = &env->usr->usrs;
  return us->ntl_players_visible && ntl_creds_ok(us) && S.count > 0;
}

static void ntl_draw_players_box(tenv *env, ImGuiViewport *vp, float u) {
  user_settings *us = &env->usr->usrs;
  game_data *g = &env->usr->gdata;
  bool editing = S.adjust != NTL_CHAT_ADJUST_NONE || S.players_edit;
  if (S.count == 0 && !editing) return;

  ImFont *font = ntl_pick_font(env, us->ntl_chat_font, false);
  ImFont *bold = ntl_pick_font(env, us->ntl_chat_font, true);
  float W = vp->WorkSize.x, H = vp->WorkSize.y;
  ui_leaderboard_rect lb;
  ui_overlay_get_leaderboard_rect(&lb);
  bool stats = us->ntl_players_stats;

  /* Default size comes from the leaderboard: same width, same text size. */
  float auto_w = lb.valid ? lb.w : ntl_clampf(0.16f * W, 170.0f * u, 300.0f * u);
  float auto_px = lb.valid ? lb.text_px : 14.0f * u;
  float tscale = ntl_clampf(us->ntl_players_text_scale, 0.5f, 2.0f);

  ntl_member sorted[NTL_MAX_TEAM];
  int n = S.count;
  memcpy(sorted, S.members, sizeof(ntl_member) * (size_t)n);
  qsort(sorted, (size_t)n, sizeof(ntl_member), ntl_member_cmp);
  global_chat_teammate jsr[16];
  int jn = stats ? global_chat_get_teammates(env, jsr, 16) : 0;

  /* text size: follows the box width when the player resized it */
  float w, px;
  if (us->ntl_players_size_custom) {
    w = ntl_clampf(us->ntl_players_rel_w * W, 90.0f * u, W - 12.0f);
    px = auto_px * ntl_clampf(w / auto_w, 0.5f, 3.5f) * tscale;
  } else {
    px = auto_px * tscale;
    w = auto_w;
  }
  px = ntl_px(ntl_clampf(px, 8.0f, 72.0f));
  float rowh = px * 1.4f;

  /* Stats mode: widen (auto size only) so name + numbers fit. */
  ntl_tok toks[NTL_MAX_TEAM][5];
  int ntoks[NTL_MAX_TEAM];
  float gap_tok = px * 0.7f;
  if (stats) {
    float need = 0.0f;
    for (int i = 0; i < n; ++i) {
      const char *nm = ntl_clean_name(sorted[i].nick);
      bool me = us->nickname[0] && !strcmp(nm, us->nickname);
      ntoks[i] = ntl_row_tokens(env, &sorted[i], me, ntl_player_in_game(&sorted[i]),
                                toks[i], jsr, jn);
      float sw = 0.0f;
      for (int k = 0; k < ntoks[i]; ++k)
        sw += ntl_measure(font, px * 0.88f, toks[i][k].t, 0.0f).x +
              (k ? gap_tok : 0.0f);
      (void)sw;
      float nw = ntl_measure(me ? bold : font, px, nm, 0.0f).x;
      float row_need = nw + sw + px * 1.2f;
      if (row_need > need) need = row_need;
    }
    if (!us->ntl_players_size_custom && need > w) w = fminf(need, W - 12.0f);
  }

  float edit_h = editing ? px * 2.3f : 0.0f;
  float content_h = (n > 0 ? n : 1) * rowh;
  float max_auto_h = lb.valid ? fmaxf((lb.bottom - lb.y) * 0.65f, rowh * 4.0f)
                              : fmaxf(H * 0.30f, rowh * 4.0f);
  float h;
  if (us->ntl_players_size_custom)
    h = ntl_clampf(us->ntl_players_rel_h * H, rowh * 2.0f + edit_h, H - 12.0f);
  else
    h = fminf(content_h, max_auto_h) + edit_h;
  if (editing && h < edit_h + rowh * 3.0f) h = edit_h + rowh * 3.0f;
  h = fminf(h, H - 12.0f);

  float x, y;
  if (us->ntl_players_pos_custom) {
    x = vp->WorkPos.x + us->ntl_players_rel_x * W;
    y = vp->WorkPos.y + us->ntl_players_rel_y * H;
  } else {
    float right = lb.valid ? lb.x + lb.w : W - 8.0f * u;
    x = right - w;
    y = lb.valid ? lb.bottom + 6.0f * u : 8.0f * u + 40.0f * u;
  }
  x = ntl_clampf(x, vp->WorkPos.x, vp->WorkPos.x + W - w);
  y = ntl_clampf(y, vp->WorkPos.y, vp->WorkPos.y + H - h);
  ImVec2 pos = {x, y}, size = {w, h};

  igSetNextWindowPos(pos, ImGuiCond_Always, (ImVec2){0, 0});
  igSetNextWindowSize(size, ImGuiCond_Always);
  ImGuiWindowFlags wf = ImGuiWindowFlags_NoTitleBar | ImGuiWindowFlags_NoCollapse |
                        ImGuiWindowFlags_NoSavedSettings |
                        ImGuiWindowFlags_NoScrollbar |
                        ImGuiWindowFlags_NoScrollWithMouse |
                        ImGuiWindowFlags_NoBackground | ImGuiWindowFlags_NoMove |
                        ImGuiWindowFlags_NoResize | ImGuiWindowFlags_NoFocusOnAppearing |
                        ImGuiWindowFlags_NoNav;
  igPushStyleVar_Vec2(ImGuiStyleVar_WindowPadding, (ImVec2){0, 0});
  igPushStyleVar_Float(ImGuiStyleVar_WindowBorderSize, 0.0f);
  igPushStyleVar_Float(ImGuiStyleVar_WindowRounding, 0.0f);
  igPushFont(font, px);

  if (igBegin("##ntl_players_box", NULL, wf)) {
    ImVec2 wp, ws;
    igGetWindowPos(&wp);
    igGetWindowSize(&ws);
    ImDrawList *dl = igGetWindowDrawList();
    ImVec2 br = {wp.x + ws.x, wp.y + ws.y};
#ifdef ANDROID
    bool scrollable = content_h > ws.y - edit_h + 1.0f;
    if (editing || scrollable) android_ui_capture_rect(wp.x, wp.y, br.x, br.y);
#endif

    float list_y = wp.y + edit_h;
    ImVec2 list_size = {ws.x, ws.y - edit_h};

    if (editing) {
      /* Visible outline + a strip with DONE / RESET, drag anywhere to move. */
      ImDrawList_AddRectFilled(dl, wp, br, ntl_a(30, 20, 60, 0.45f), 0.6f * px, 0);
      ImDrawList_AddRect(dl, wp, br, ntl_a(120, 230, 160, 0.95f), 0.6f * px, 0,
                         fmaxf(1.0f, px * 0.1f));
      /* whole-box move handle (submitted first; buttons / grip sit on top) */
      igSetCursorScreenPos(wp);
      igInvisibleButton("##ntl_pl_move", ws, 0);
      float dx = 0, dy = 0;
      bool rel = false;
      if (ntl_drag(3, pos, size, &dx, &dy, &rel)) {
        ImVec2 np = {ntl_clampf(S.drag_pos0.x + dx, vp->WorkPos.x,
                                vp->WorkPos.x + W - w),
                     ntl_clampf(S.drag_pos0.y + dy, vp->WorkPos.y,
                                vp->WorkPos.y + H - h)};
        us->ntl_players_pos_custom = true;
        ntl_store_rect(vp, np, size, &us->ntl_players_rel_x, &us->ntl_players_rel_y,
                       NULL, NULL);
      }
      if (rel) save_user_settings(us);

      float cph = px * 1.6f, cy = wp.y + (edit_h - cph) * 0.5f;
      float dw = px * 4.4f, rw = px * 4.8f;
      if (ntl_chip(dl, bold, px * 0.85f, "##ntl_pl_done", "DONE",
                   (ImVec2){wp.x + px * 0.5f, cy}, (ImVec2){dw, cph},
                   ntl_a(40, 150, 80, 0.98f), ntl_a(60, 190, 105, 1.0f),
                   IM_COL32(245, 255, 248, 255), 0.5f * px)) {
        S.players_edit = false;
        if (S.adjust != NTL_CHAT_ADJUST_NONE) ntl_team_set_adjust_mode(env, NTL_CHAT_ADJUST_NONE);
        save_user_settings(us);
      }
      if (ntl_chip(dl, bold, px * 0.85f, "##ntl_pl_reset", "RESET",
                   (ImVec2){wp.x + px * 1.0f + dw, cy}, (ImVec2){rw, cph},
                   ntl_a(150, 30, 40, 0.95f), ntl_a(220, 60, 70, 1.0f),
                   IM_COL32(255, 240, 240, 255), 0.5f * px)) {
        us->ntl_players_pos_custom = false;
        us->ntl_players_size_custom = false;
        save_user_settings(us);
      }
      ntl_text(dl, font, px * 0.7f,
               (ImVec2){wp.x + px * 1.5f + dw + rw, cy + cph * 0.2f},
               ntl_a(215, 245, 225, 0.95f), "drag to move", 0.0f, true);
    }

    /* ---- list ---- */
    igSetCursorScreenPos((ImVec2){wp.x, list_y});
    igPushStyleVar_Float(ImGuiStyleVar_ScrollbarSize, 0.3f * px);
    igPushStyleColor_Vec4(ImGuiCol_ScrollbarBg, (ImVec4){0, 0, 0, 0});
    igPushStyleColor_Vec4(ImGuiCol_ScrollbarGrab, (ImVec4){1, 1, 1, 0.25f});
    ImGuiWindowFlags cf = ImGuiWindowFlags_NoBackground;
    if (editing) cf |= ImGuiWindowFlags_NoInputs | ImGuiWindowFlags_NoScrollbar;
    igBeginChild_Str("##ntl_plist", list_size, 0, cf);
    ImDrawList *cdl = igGetWindowDrawList();
    ImVec2 avail;
    igGetContentRegionAvail(&avail);
    float cw = avail.x;

    if (n == 0) {
      ImVec2 cp;
      igGetCursorScreenPos(&cp);
      ntl_text(cdl, font, px, cp, ntl_a(215, 205, 245, 0.8f),
               "No teammates online", 0.0f, true);
      igDummy((ImVec2){cw, rowh});
    }
    for (int i = 0; i < n; ++i) {
      const char *nm = ntl_clean_name(sorted[i].nick);
      bool me = us->nickname[0] && !strcmp(nm, us->nickname);
      bool in_game = ntl_player_in_game(&sorted[i]);
      ImVec2 row;
      igGetCursorScreenPos(&row);
      float ty = row.y + (rowh - px) * 0.5f;
      float alpha = in_game ? 1.0f : 0.55f;
      ImU32 ncol = me ? ntl_a(255, 228, 140, alpha)
                      : ntl_scale_alpha(ntl_name_u32(nm), alpha);
      ImFont *nf = me ? bold : font;
      float name_max = cw - px * 0.3f;
      if (stats) {
        float sx = row.x + cw - px * 0.2f;
        for (int k = ntoks[i] - 1; k >= 0; --k) {
          ImVec2 ts = ntl_measure(font, px * 0.88f, toks[i][k].t, 0.0f);
          sx -= ts.x;
          ntl_text(cdl, font, px * 0.88f,
                   (ImVec2){sx, row.y + (rowh - px * 0.88f) * 0.5f},
                   ntl_scale_alpha(toks[i][k].col, alpha), toks[i][k].t, 0.0f, true);
          sx -= gap_tok;
        }
        name_max = sx + gap_tok - row.x - px * 0.4f;
      }
      ImVec4 clip = {row.x, row.y - 2.0f, row.x + fmaxf(name_max, px), row.y + rowh + 2.0f};
      {
        float o = fmaxf(1.0f, px * 0.065f);
        ImDrawList_AddText_FontPtr(cdl, nf, px, (ImVec2){row.x + px * 0.15f + o, ty + o},
                                   NTL_RGBA(0, 0, 0, (int)(190 * alpha)), nm, NULL,
                                   0.0f, &clip);
        ImDrawList_AddText_FontPtr(cdl, nf, px, (ImVec2){row.x + px * 0.15f, ty},
                                   ncol, nm, NULL, 0.0f, &clip);
      }
      igDummy((ImVec2){cw, rowh});
    }
    if (!editing && igIsWindowHovered(0) && !igIsAnyItemActive() &&
        igIsMouseDragging(0, 6.0f))
      igSetScrollY_Float(igGetScrollY() - igGetIO_Nil()->MouseDelta.y);
    igEndChild();
    igPopStyleColor(2);
    igPopStyleVar(1);

    if (editing) {
      float grip = px * 1.6f;
      igSetCursorScreenPos((ImVec2){br.x - grip, br.y - grip});
      igInvisibleButton("##ntl_pl_grip", (ImVec2){grip, grip}, 0);
      float dx = 0, dy = 0;
      bool rel = false;
      if (ntl_drag(4, pos, size, &dx, &dy, &rel)) {
        ImVec2 ns = {ntl_clampf(S.drag_size0.x + dx, 90.0f * u,
                                vp->WorkPos.x + W - pos.x),
                     ntl_clampf(S.drag_size0.y + dy, rowh * 3.0f + edit_h,
                                vp->WorkPos.y + H - pos.y)};
        us->ntl_players_size_custom = true;
        if (!us->ntl_players_pos_custom) {
          us->ntl_players_pos_custom = true;
          ntl_store_rect(vp, pos, size, &us->ntl_players_rel_x,
                         &us->ntl_players_rel_y, NULL, NULL);
        }
        ntl_store_rect(vp, pos, ns, NULL, NULL, &us->ntl_players_rel_w,
                       &us->ntl_players_rel_h);
      }
      if (rel) save_user_settings(us);
      bool hotg = igIsItemHovered(0) || igIsItemActive();
      for (int i = 0; i < 3; ++i) {
        float o = grip * (0.30f + 0.22f * i);
        ImDrawList_AddLine(dl, (ImVec2){br.x - o - 2.0f, br.y - 4.0f},
                           (ImVec2){br.x - 4.0f, br.y - o - 2.0f},
                           hotg ? IM_COL32(255, 255, 255, 240)
                                : ntl_a(120, 230, 160, 0.95f),
                           fmaxf(1.5f, px * 0.1f));
      }
    }
  }
  igEnd();
  igPopFont();
  igPopStyleVar(3);
  (void)g;
}

ntl_chat_adjust_mode ntl_team_get_adjust_mode(void) {
  return (ntl_chat_adjust_mode)S.adjust;
}

/* Any non-NONE mode = "edit layout": the players box gets its outline and
 * handles. (The chat box can always be dragged by its header and resized by
 * its corner, so there is no separate position / size mode any more.) The
 * new position / size is saved live as it is dragged; confirming just makes
 * sure it is written out. */
void ntl_team_set_adjust_mode(tenv *env, ntl_chat_adjust_mode mode) {
  if (!env || !env->usr) return;
  user_settings *us = &env->usr->usrs;
  if (mode == NTL_CHAT_ADJUST_NONE && S.adjust != NTL_CHAT_ADJUST_NONE)
    save_user_settings(us);
  S.adjust = (int)mode;
  if (mode != NTL_CHAT_ADJUST_NONE) {
    us->ntl_players_visible = true;
    us->ntl_chat_minimized = false;
  }
}

void ntl_team_toggle_chat(tenv *env) {
  if (!env || !env->usr) return;
  user_settings *us = &env->usr->usrs;
  us->ntl_chat_minimized = !us->ntl_chat_minimized;
  if (us->ntl_chat_minimized) ntl_mark_read();
  else {
    S.box_view = 0;
  }
  save_user_settings(us);
}

void ntl_team_draw(tenv *env) {
  if (!S.ready || !env || !env->usr) return;
  game_data *g = &env->usr->gdata;
  bool adjusting = S.adjust != NTL_CHAT_ADJUST_NONE;
  if (g->curr_screen != PLAYING && g->curr_screen != TITLE_SCREEN &&
      !(adjusting && g->curr_screen == NTL_PANEL))
    return;

  user_settings *us = &env->usr->usrs;
  ImGuiViewport *vp = igGetMainViewport();
  float u = ntl_ui_scale(env);
  /* The players box lives under the leaderboard, so it only shows in a match
     (or while it is being moved / resized). */
  if ((us->ntl_players_visible && g->curr_screen == PLAYING) || adjusting ||
      S.players_edit)
    ntl_draw_players_box(env, vp, u);
  ntl_draw_chat_box(env, vp, u);
}

void ntl_team_destroy(tenv *env) {
  (void)env;
  if (S.ready) mg_mgr_free(&S.mgr);
  memset(&S, 0, sizeof S);
}

static void ntl_queue_message(const user_settings *us) {
  ntl_normalize_chat_text(S.input, sizeof S.input);
  if (!S.input[0]) return;

  double now = mg_millis() / 1000.0;
  if (!strcmp(S.last_sent_text, S.input) && now - S.last_sent_time < 1.5) {
    S.input[0] = 0;
    return;
  }

  /* Do not insert a local chat echo here. The NTL response is the
     authoritative feed and will add this message once when the server echoes
     it for our persistent client ID. Adding it locally as well made every
     outgoing message appear twice. */
  (void)us;
  strncpy(S.pending_msg, S.input, sizeof S.pending_msg - 1);
  S.pending_msg[sizeof S.pending_msg - 1] = 0;
  strncpy(S.last_sent_text, S.input, sizeof S.last_sent_text - 1);
  S.last_sent_text[sizeof S.last_sent_text - 1] = 0;
  S.last_sent_time = now;
  S.input[0] = 0;
  S.next_poll = 0;
}

void ntl_team_panel(tenv *env) {
  tuser_data *u = env->usr;
  user_settings *us = &u->usrs;
  game_data *g = &u->gdata;
  ImGuiStyle *style = igGetStyle();
  ImVec2 avail;
  igGetContentRegionAvail(&avail);

  igPushFont(u->imgui_data.regular_font[us->ui_font_size],
             u->imgui_data.regular_font[us->ui_font_size]->LegacySize);

  u->r->global.bg_opacity = 0;
  u->r->global.bd_opacity = 0;
  u->r->global.minimap_opacity = 0;

  /* Only the lobby background behind this screen (no game / bot preview). */
  ui_lobby_bg_draw(env);
  crystal_push_theme();

  tcontext *ctx = env->ctx;
  float ui_s = 1.0f;
  {
    float se = ctx->size[0] < ctx->size[1] ? ctx->size[0] : ctx->size[1];
    ui_s = se / 720.0f;
    if (ui_s < 0.75f) ui_s = 0.75f;
    if (ui_s > 1.30f) ui_s = 1.30f;
  }

  /* ---- connection status (text + colour) ---- */
  char status_txt[96];
  ImVec4 status_col = {1.0f, 0.55f, 0.25f, 1.0f};
  if (!us->ntl_enabled) {
    snprintf(status_txt, sizeof status_txt, "Team chat disabled");
  } else if (strlen(us->ntl_auth_key) < 16 || strlen(us->ntl_team_id) < 16) {
    snprintf(status_txt, sizeof status_txt, "Credentials required");
    status_col = (ImVec4){1.0f, 0.35f, 0.35f, 1.0f};
  } else if (S.invalid_keys) {
    snprintf(status_txt, sizeof status_txt, "Invalid auth key - not connected");
    status_col = (ImVec4){1.0f, 0.35f, 0.35f, 1.0f};
  } else {
    double now = mg_millis() / 1000.0;
    bool recently_connected = S.last_success > 0 &&
                              now - S.last_success < NTL_CONNECTED_GRACE_SECONDS;
    if (recently_connected) {
      snprintf(status_txt, sizeof status_txt,
               S.consecutive_failures > 0
                   ? "Connected - reconnecting (%d online)"
                   : "Connected - %d online",
               S.count);
      status_col = (ImVec4){0.35f, 1.0f, 0.5f, 1.0f};
    } else if (S.request_active) {
      snprintf(status_txt, sizeof status_txt, "Connecting...");
      status_col = (ImVec4){1.0f, 0.85f, 0.3f, 1.0f};
    } else if (S.consecutive_failures > 0) {
      snprintf(status_txt, sizeof status_txt, "Reconnecting automatically...");
      status_col = (ImVec4){1.0f, 0.68f, 0.25f, 1.0f};
    } else if (!S.last_request_ok && S.last_http_status != 0) {
      snprintf(status_txt, sizeof status_txt, "Server error HTTP %d",
               S.last_http_status);
      status_col = (ImVec4){1.0f, 0.35f, 0.35f, 1.0f};
    } else {
      snprintf(status_txt, sizeof status_txt, "Waiting for team server");
    }
  }

  static bool popup_was_open = false;
  static int ntl_tab = -1;
  if (ntl_tab < 0) ntl_tab = ntl_creds_ok(us) ? 2 : 0;
  ntl_chat_adjust_mode chat_adjust_mode = ntl_team_get_adjust_mode();
  bool edit_active = chat_adjust_mode != NTL_CHAT_ADJUST_NONE;
  (void)edit_active;

  /* While moving / resizing the chat window, get the big panel out of the way
     (it would cover the screen) and show just a small Confirm bar. */
  if (chat_adjust_mode != NTL_CHAT_ADJUST_NONE) {
    popup_was_open = false; /* reopened automatically after Confirm */
    float bar_w = fminf(460.0f * ui_s, ctx->size[0] - 32.0f);
    igSetNextWindowPos((ImVec2){ctx->size[0] * 0.5f,
                                ctx->size[1] - 16.0f * ui_s},
                       ImGuiCond_Always, (ImVec2){0.5f, 1.0f});
    igPushStyleVar_Float(ImGuiStyleVar_WindowRounding, 16.0f);
    igPushStyleVar_Float(ImGuiStyleVar_WindowBorderSize, 1.5f);
    igPushStyleVar_Vec2(ImGuiStyleVar_WindowPadding,
                        (ImVec2){14.0f * ui_s, 12.0f * ui_s});
    igPushStyleColor_Vec4(ImGuiCol_WindowBg,
                          (ImVec4){0.070f, 0.050f, 0.120f, 0.96f});
    igPushStyleColor_Vec4(ImGuiCol_Border,
                          (ImVec4){0.690f, 0.580f, 0.960f, 0.55f});
    igBegin("##ntl_adjust_bar", NULL,
            ImGuiWindowFlags_NoTitleBar | ImGuiWindowFlags_NoResize |
                ImGuiWindowFlags_NoMove | ImGuiWindowFlags_NoSavedSettings |
                ImGuiWindowFlags_NoScrollbar | ImGuiWindowFlags_AlwaysAutoResize);
    igPushTextWrapPos(igGetCursorPosX() + bar_w);
    igTextWrapped("%s",
                  "Drag the chat header to move it and its bottom-right corner "
                  "to resize it. Drag the players box (green outline) the same "
                  "way. Then tap Confirm.");
    igPopTextWrapPos();
    igSpacing();
    igPushStyleColor_Vec4(ImGuiCol_Button,
                          (ImVec4){0.20f, 0.62f, 0.30f, 1.0f});
    if (igButton("CONFIRM LAYOUT",
                 (ImVec2){bar_w, igGetFrameHeight() * 1.6f})) {
      ntl_team_set_adjust_mode(env, NTL_CHAT_ADJUST_NONE);
    }
    igPopStyleColor(1);
    igEnd();
    igPopStyleColor(2);
    igPopStyleVar(3);
    crystal_pop_theme();
    igPopFont();
    return;
  }

  /* ---- the panel: same footprint as the Settings / Controls popups ---- */
  if (!popup_was_open) igOpenPopup_Str("Team Chat##team", 0);
  float footer_h = igGetFrameHeight() * 1.6f + style->ItemSpacing.y * 2.0f;
  crystal_panel_set_layout(0.52f, 0.88f, footer_h);
  if (!crystal_panel_begin(env, "Team Chat##team", "TEAM CHAT",
                           "Map dots, chat position and online players",
                           480.0f)) {
    if (popup_was_open) { /* closed with the X / by tapping outside = Back */
      popup_was_open = false;
      save_user_settings(us);
      g->curr_screen = TITLE_SCREEN;
    }
    crystal_pop_theme();
    igPopFont();
    return;
  }
  popup_was_open = true;
  ui_touch_scroll(env, 22);

  /* status pill */
  {
    ImVec2 p;
    igGetCursorScreenPos(&p);
    float lh = igGetTextLineHeight();
    ImDrawList *sdl = igGetWindowDrawList();
    ImDrawList_AddCircleFilled(sdl, (ImVec2){p.x + lh * 0.45f, p.y + lh * 0.5f},
                               lh * 0.26f, igColorConvertFloat4ToU32(status_col),
                               14);
    igSetCursorScreenPos((ImVec2){p.x + lh * 1.1f, p.y});
    igTextColored(status_col, "%s", status_txt);
    igSpacing();
  }

  /* tab row (same look as the Settings tabs) */
  {
    const char *tab_names[4] = {"Team", "Map dots", "Chat", "Players"};
    ImVec2 tav;
    igGetContentRegionAvail(&tav);
    float tw = (tav.x - style->ItemSpacing.x * 3.0f) / 4.0f;
    float th = igGetFrameHeight() * 1.15f;
    for (int t = 0; t < 4; t++) {
      if (t) igSameLine(0, -1);
      bool sel = t == ntl_tab;
      igPushStyleColor_Vec4(ImGuiCol_Button,
                            sel ? (ImVec4){0.510f, 0.294f, 0.910f, 0.95f}
                                : (ImVec4){0.200f, 0.160f, 0.320f, 0.85f});
      if (igButton(tab_names[t], (ImVec2){tw, th})) ntl_tab = t;
      igPopStyleColor(1);
    }
    igSpacing();
  }

  if (ntl_tab == 0) {
  /* ---- Team login: Team ID + Auth key from the NTL mod ---- */
  static char prof_name[MAX_NTL_TEAM_NAME + 1];
  static char tid_buf[96], key_buf[96];
  static bool seeded = false;
  static bool show_keys = false;
  static const char *notice = "";
  if (!seeded) {
    snprintf(prof_name, sizeof prof_name, "%s", S.profile_name);
    snprintf(tid_buf, sizeof tid_buf, "%s", us->ntl_team_id);
    snprintf(key_buf, sizeof key_buf, "%s", us->ntl_auth_key);
    seeded = true;
  }
  crystal_section("Team login");
  igTextWrapped("Copy the Team ID and Auth key from your NTL mod to join "
                "your team's chat.");
  igSpacing();
  igSetNextItemWidth(-1);
  igInputTextWithHint("##ntl_prof", "Team name (to save it)", prof_name,
                      sizeof prof_name, ImGuiInputTextFlags_None, NULL, NULL);
  igSetNextItemWidth(-1);
  igInputTextWithHint("##ntl_tid", "Team ID", tid_buf, sizeof tid_buf,
                      ImGuiInputTextFlags_None, NULL, NULL);
  igSetNextItemWidth(-1);
  igInputTextWithHint("##ntl_key", "Auth key", key_buf, sizeof key_buf,
                      show_keys ? ImGuiInputTextFlags_None
                                : ImGuiInputTextFlags_Password,
                      NULL, NULL);
  igSpacing();
  float bh = igGetFrameHeight() * 1.5f;
  ImVec2 row;
  igGetContentRegionAvail(&row);
  float half = (row.x - style->ItemSpacing.x) * 0.5f;
  bool connect = igButton("Save & connect", (ImVec2){-1.0f, bh});
  crystal_sheen();
  bool save_only = igButton("Save keys", (ImVec2){half, bh});
  igSameLine(0, -1);
  bool leave = igButton("Leave team", (ImVec2){half, bh});
  if (igButton(show_keys ? "Hide keys" : "Show keys", (ImVec2){half, bh}))
    show_keys = !show_keys;
  igSameLine(0, -1);
  if (igButton("Show current keys", (ImVec2){half, bh})) {
    snprintf(prof_name, sizeof prof_name, "%s", S.profile_name);
    snprintf(tid_buf, sizeof tid_buf, "%s", us->ntl_team_id);
    snprintf(key_buf, sizeof key_buf, "%s", us->ntl_auth_key);
    show_keys = true;
    notice = us->ntl_auth_key[0] ? "" : "You are not in a team.";
  }

  if (connect || save_only) {
    ntl_clean_key(tid_buf);
    ntl_clean_key(key_buf);
    /* Same as the NTL extension: undo keys pasted into each other's box. */
    if (!strchr(tid_buf, '-') && strchr(key_buf, '-')) {
      char t[sizeof tid_buf];
      memcpy(t, tid_buf, sizeof t);
      memcpy(tid_buf, key_buf, sizeof tid_buf);
      memcpy(key_buf, t, sizeof key_buf);
    }
    if (strlen(tid_buf) < 16 || strlen(key_buf) < 16) {
      notice = "Not saved: typing error, key too short?";
    } else {
      if (!ntl_normalize_profile_name(prof_name))
        snprintf(prof_name, sizeof prof_name, "My team");
      int idx = ntl_find_profile(us, prof_name);
      if (idx < 0 && us->ntl_team_profile_count < MAX_NTL_TEAM_PROFILES)
        idx = us->ntl_team_profile_count++;
      if (idx >= 0) {
        ntl_team_profile *tp = &us->ntl_team_profiles[idx];
        snprintf(tp->name, sizeof tp->name, "%s", prof_name);
        snprintf(tp->team_id, sizeof tp->team_id, "%s", tid_buf);
        snprintf(tp->auth_key, sizeof tp->auth_key, "%s", key_buf);
        notice = "Saved.";
      } else {
        notice = "Saved teams list is full. Delete one first.";
      }
      if (connect) {
        if (idx >= 0) {
          ntl_load_profile(us, idx);
        } else {
          snprintf(us->ntl_team_id, sizeof us->ntl_team_id, "%s", tid_buf);
          snprintf(us->ntl_auth_key, sizeof us->ntl_auth_key, "%s", key_buf);
          ntl_sync_active_credentials(us);
          notice = "Connecting. List full, so not saved.";
        }
        us->ntl_enabled = true;
        S.invalid_keys = false; /* try again, even with the same keys */
        S.next_poll = 0.0;
      }
      save_user_settings(us);
    }
  }
  if (leave) {
    ntl_leave_team(us);
    prof_name[0] = tid_buf[0] = key_buf[0] = 0;
    notice = "You left the team.";
    save_user_settings(us);
  }
  if (notice[0]) igTextWrapped("%s", notice);

  if (us->ntl_team_profile_count > 0) {
    igSpacing();
    crystal_section("Saved teams");
    int del = -1;
    float del_w = igGetFrameHeight() * 1.2f;
    for (int i = 0; i < us->ntl_team_profile_count; ++i) {
      igPushID_Int(i);
      bool active = i == us->ntl_active_team_profile;
      ImVec2 av;
      igGetContentRegionAvail(&av);
      if (active)
        igPushStyleColor_Vec4(ImGuiCol_Button, (ImVec4){0.510f, 0.294f, 0.910f, 0.95f});
      if (igButton(us->ntl_team_profiles[i].name,
                   (ImVec2){av.x - del_w - style->ItemSpacing.x, 0})) {
        ntl_load_profile(us, i);
        snprintf(prof_name, sizeof prof_name, "%s", us->ntl_team_profiles[i].name);
        snprintf(tid_buf, sizeof tid_buf, "%s", us->ntl_team_profiles[i].team_id);
        snprintf(key_buf, sizeof key_buf, "%s", us->ntl_team_profiles[i].auth_key);
        us->ntl_enabled = true;
        S.invalid_keys = false;
        S.next_poll = 0.0;
        notice = "";
        save_user_settings(us);
      }
      if (active) igPopStyleColor(1);
      igSameLine(0, -1);
      if (igButton("x", (ImVec2){del_w, 0})) del = i; /* delete saved keys */
      igPopID();
    }
    if (del >= 0) {
      for (int j = del + 1; j < us->ntl_team_profile_count; ++j)
        us->ntl_team_profiles[j - 1] = us->ntl_team_profiles[j];
      us->ntl_team_profile_count--;
      if (us->ntl_active_team_profile == del) {
        /* Deleting the team in use also leaves it, as in the NTL extension. */
        ntl_leave_team(us);
        prof_name[0] = tid_buf[0] = key_buf[0] = 0;
      }
      else if (us->ntl_active_team_profile > del) us->ntl_active_team_profile--;
      save_user_settings(us);
    }
  }

  } else if (ntl_tab == 1) {
  crystal_section("Map dot customization");
  igCheckbox("Show teammates on minimap", &us->ntl_show_teammates);
  igCheckbox("Show teammate names", &us->ntl_marker_labels);
  igSpacing();

  igText("My dot size");
  igSameLine(0, 8);
  igSetNextItemWidth(-1);
  igSliderFloat("##own_marker_size", &us->own_marker_size, 2.0f, 14.0f,
                "%.1f px", ImGuiSliderFlags_AlwaysClamp);
  igText("Team dots size");
  igSameLine(0, 8);
  igSetNextItemWidth(-1);
  igSliderFloat("##team_marker_size", &us->ntl_marker_size, 2.0f, 14.0f,
                "%.1f px", ImGuiSliderFlags_AlwaysClamp);
  igSpacing();

  /* Pulse: local display option -- the dots on YOUR minimap breathe so they
   * are easier to spot. Interval = seconds per pulse. */
  igCheckbox("Pulse dots", &us->ntl_pulse_enabled);
  if (us->ntl_pulse_enabled) {
    igText("Pulse interval");
    igSameLine(0, 8);
    igSetNextItemWidth(-1);
    igSliderFloat("##ntl_pulse_interval", &us->ntl_pulse_interval, 0.3f, 3.0f,
                  "%.1f s", ImGuiSliderFlags_AlwaysClamp);
  }
  igSpacing();

  /* Live preview of the dot exactly as the minimap draws it. */
  crystal_section("Preview");
  {
    ImVec2 pav;
    igGetContentRegionAvail(&pav);
    float pw = pav.x;
    float ph = igGetFrameHeight() * 2.8f;
    ImVec2 ppos;
    igGetCursorScreenPos(&ppos);
    ImDrawList *pdl = igGetWindowDrawList();
    ImVec2 pend = {ppos.x + pw, ppos.y + ph};
    ImDrawList_AddRectFilled(pdl, ppos, pend, IM_COL32(8, 6, 20, 230), 6.0f,
                             ImDrawFlags_None);
    ImDrawList_AddRect(pdl, ppos, pend, IM_COL32(120, 90, 200, 160), 6.0f,
                       ImDrawFlags_None, 1.0f);
    float interval = us->ntl_pulse_enabled ? us->ntl_pulse_interval : 0.0f;
    ImU32 pcol = igColorConvertFloat4ToU32((ImVec4){
        us->own_marker_color[0], us->own_marker_color[1],
        us->own_marker_color[2], 1.0f});
    float cy = ppos.y + ph * 0.55f;
    float zoom_r = fminf(us->own_marker_size * 2.5f, ph * 0.22f);
    ntl_draw_marker_pulse(pdl, (ImVec2){ppos.x + pw * 0.25f, cy},
                          us->own_marker_size, us->own_marker_shape, pcol,
                          interval);
    ntl_draw_marker_pulse(pdl, (ImVec2){ppos.x + pw * 0.70f, cy}, zoom_r,
                          us->own_marker_shape, pcol, interval);
    ImDrawList_AddText_Vec2(pdl, (ImVec2){ppos.x + pw * 0.25f - 24.0f, ppos.y + 3.0f},
                            IM_COL32(190, 190, 215, 220), "Real size", NULL);
    ImDrawList_AddText_Vec2(pdl, (ImVec2){ppos.x + pw * 0.70f - 20.0f, ppos.y + 3.0f},
                            IM_COL32(190, 190, 215, 220), "Zoomed", NULL);
    if (S.dup_until > mg_millis() / 1000.0) {
      char msg[96];
      snprintf(msg, sizeof msg, "Already used by %s - pick another", S.dup_name);
      ImDrawList_AddText_Vec2(pdl, (ImVec2){ppos.x + 8.0f, pend.y - igGetFrameHeight()},
                              IM_COL32(255, 150, 60, 255), msg, NULL);
    }
    igDummy((ImVec2){pw, ph});
  }
  if (igButton("Reset dot to default", (ImVec2){-1.0f, 0.0f})) {
    us->own_marker_size = 5.5f;
    us->ntl_marker_size = 5.0f;
    us->ntl_pulse_enabled = false;
    us->ntl_pulse_interval = 1.0f;
    S.emoji_input[0] = 0;
    S.emoji_status = 0;
    const float def_col[3] = {1.0f, 0.35f, 0.35f};
    char who[40] = {0};
    if (ntl_combo_taken(env, 0, def_col, who, sizeof who)) {
      /* Default look already belongs to a teammate: keep the current
         shape/colour, everything else is reset. */
      ntl_flag_taken(who);
    } else {
      us->own_marker_shape = 0;
      us->own_marker_color[0] = def_col[0];
      us->own_marker_color[1] = def_col[1];
      us->own_marker_color[2] = def_col[2];
    }
  }
  igSpacing();

  /* Dot colour/shape below describe MY OWN marker. They're sent
   * to teammates over the same NTL/JSR relay that already carries
   * position updates (see jsr_network_send_location), so a
   * teammate who picks e.g. a blue diamond shows up as a blue
   * diamond on everyone else's minimap -- not just their own. */
  crystal_section("Dot colour");
  igTextWrapped("How your dot appears on your teammates' minimaps.");

  static const float ntl_color_presets[6][3] = {
      {0.90f, 0.23f, 0.23f}, {0.20f, 0.80f, 0.35f}, {0.20f, 0.50f, 0.95f},
      {0.95f, 0.85f, 0.20f}, {0.25f, 0.85f, 0.85f}, {0.85f, 0.30f, 0.85f}};
  float swatch = igGetFrameHeight() * 1.2f;
  for (int i = 0; i < 6; i++) {
    igPushID_Int(i);
    bool selected =
        fabsf(us->own_marker_color[0] - ntl_color_presets[i][0]) < 0.01f &&
        fabsf(us->own_marker_color[1] - ntl_color_presets[i][1]) < 0.01f &&
        fabsf(us->own_marker_color[2] - ntl_color_presets[i][2]) < 0.01f;
    ImVec4 c = {ntl_color_presets[i][0], ntl_color_presets[i][1],
                ntl_color_presets[i][2], 1.0f};
    igPushStyleColor_Vec4(ImGuiCol_Button, c);
    igPushStyleColor_Vec4(ImGuiCol_ButtonHovered, c);
    igPushStyleColor_Vec4(ImGuiCol_ButtonActive, c);
    if (selected) {
      igPushStyleColor_Vec4(ImGuiCol_Border, (ImVec4){1.0f, 1.0f, 1.0f, 1.0f});
      igPushStyleVar_Float(ImGuiStyleVar_FrameBorderSize, 2.0f);
    }
    if (igButton("##swatch", (ImVec2){swatch, swatch}))
      ntl_try_set_marker(env, us, us->own_marker_shape, ntl_color_presets[i]);
    if (selected) {
      igPopStyleVar(1);
      igPopStyleColor(1);
    }
    igPopStyleColor(3);
    igPopID();
    igSameLine(0, 6);
  }
  if (igButton("Custom##own_marker_custom", (ImVec2){swatch * 1.8f, swatch}))
    igOpenPopup_Str("##own_marker_custom_popup", 0);
  if (igBeginPopup("##own_marker_custom_popup", 0)) {
    float prev_col[3] = {us->own_marker_color[0], us->own_marker_color[1],
                         us->own_marker_color[2]};
    if (igColorPicker3("##own_marker_custom_picker", us->own_marker_color,
                       ImGuiColorEditFlags_None)) {
      char who[40] = {0};
      if (ntl_combo_taken(env, us->own_marker_shape, us->own_marker_color, who,
                          sizeof who)) {
        us->own_marker_color[0] = prev_col[0];
        us->own_marker_color[1] = prev_col[1];
        us->own_marker_color[2] = prev_col[2];
        ntl_flag_taken(who);
      }
    }
    igEndPopup();
  }
  igSpacing();

  crystal_section("Dot shape");
  static const int ntl_shape_values[5] = {0, 1, 3, 4, 5};
  float shape_btn = igGetFrameHeight() * 1.9f;
  for (int i = 0; i < 5; i++) {
    igPushID_Int(10 + i);
    bool selected = us->own_marker_shape == ntl_shape_values[i];
    if (selected)
      igPushStyleColor_Vec4(ImGuiCol_Button,
                            (ImVec4){0.20f, 0.62f, 0.30f, 1.0f});
    igButton("##shape_btn", (ImVec2){shape_btn, shape_btn});
    if (igIsItemClicked(ImGuiMouseButton_Left))
      ntl_try_set_marker(env, us, ntl_shape_values[i], us->own_marker_color);
    ImVec2 rmin, rmax;
    igGetItemRectMin(&rmin);
    igGetItemRectMax(&rmax);
    ImVec2 center = {(rmin.x + rmax.x) * 0.5f, (rmin.y + rmax.y) * 0.5f};
    ImU32 preview_col = igColorConvertFloat4ToU32((ImVec4){
        us->own_marker_color[0], us->own_marker_color[1],
        us->own_marker_color[2], 1.0f});
    ntl_draw_marker(igGetWindowDrawList(), center, shape_btn * 0.26f,
                    ntl_shape_values[i], preview_col);
    if (selected) igPopStyleColor(1);
    igPopID();
    if (i != 4) igSameLine(0, 6);
  }
  igSpacing();

  crystal_section("Emoji");
  igTextWrapped("Pick an emoji for your dot. Your colour shows as the disc behind it.");
  {
    float eb = shape_btn;
    igBeginChild_Str("##ntl_emoji_grid", (ImVec2){-1.0f, eb * 3.3f},
                     ImGuiChildFlags_Borders, ImGuiWindowFlags_None);
    ImVec2 eav;
    igGetContentRegionAvail(&eav);
    int per_row = (int)(eav.x / (eb + 6.0f));
    if (per_row < 1) per_row = 1;
    for (int i = 0; i < NTL_EMOJI_COUNT; ++i) {
      int sv = NTL_SHAPE_EMOJI_BASE + i;
      bool selected = us->own_marker_shape == sv;
      igPushID_Int(1000 + i);
      if (selected)
        igPushStyleColor_Vec4(ImGuiCol_Button,
                              (ImVec4){0.20f, 0.62f, 0.30f, 1.0f});
      if (igButton("##emoji_btn", (ImVec2){eb, eb})) {
        S.emoji_input[0] = 0;
        S.emoji_status = 0;
        ntl_try_set_marker(env, us, sv, us->own_marker_color);
      }
      ImVec2 rmin, rmax;
      igGetItemRectMin(&rmin);
      igGetItemRectMax(&rmax);
      float inset = eb * 0.12f;
      ntl_draw_emoji_image(igGetWindowDrawList(),
                           (ImVec2){rmin.x + inset, rmin.y + inset},
                           (ImVec2){rmax.x - inset, rmax.y - inset}, i,
                           IM_COL32(255, 255, 255, 255));
      if (selected) igPopStyleColor(1);
      igPopID();
      if ((i % per_row) != per_row - 1 && i != NTL_EMOJI_COUNT - 1)
        igSameLine(0, 6);
    }
    igEndChild();
  }
  igSpacing();

  /* Custom emoji box: paste or type an emoji from your keyboard. Only the
   * emoji in the grid above are available (they are bundled as pictures). */
  igText("Custom emoji");
  igSameLine(0, 8);
  igSetNextItemWidth(-1);
  if (igInputText("##ntl_emoji_input", S.emoji_input, sizeof S.emoji_input,
                  ImGuiInputTextFlags_None, NULL, NULL)) {
    int idx = ntl_emoji_lookup(S.emoji_input);
    if (idx >= 0) {
      S.emoji_status = ntl_try_set_marker(env, us, NTL_SHAPE_EMOJI_BASE + idx,
                                          us->own_marker_color)
                           ? 1
                           : 0;
    } else {
      S.emoji_status = S.emoji_input[0] ? 2 : 0;
    }
  }
  if (S.emoji_status == 1)
    igTextColored((ImVec4){0.35f, 0.95f, 0.45f, 1.0f}, "Emoji applied");
  else if (S.emoji_status == 2)
    igTextColored((ImVec4){1.0f, 0.60f, 0.25f, 1.0f},
                  "That emoji isn't in the list above");

  } else if (ntl_tab == 2) {
  crystal_section("Chat window");
  igCheckbox("Collapse chat to a small button", &us->ntl_chat_minimized);
  igSpacing();

  igText("Opacity");
  igSameLine(0, 8);
  igSetNextItemWidth(-1);
  {
    float pct = us->ntl_chat_opacity * 100.0f;
    if (igSliderFloat("##ntl_op_p", &pct, 2.0f, 100.0f, "%.0f%%",
                      ImGuiSliderFlags_AlwaysClamp))
      us->ntl_chat_opacity = pct / 100.0f;
  }
  igText("Text size");
  igSameLine(0, 8);
  igSetNextItemWidth(-1);
  igSliderFloat("##ntl_ts_p", &us->ntl_chat_text_scale, 0.6f, 1.8f, "%.2fx",
                ImGuiSliderFlags_AlwaysClamp);
  igTextDisabled("Text also grows and shrinks with the box when you resize it.");
  igSpacing();

  crystal_section("Font");
  {
    ImVec2 fav;
    igGetContentRegionAvail(&fav);
    float fw = (fav.x - style->ItemSpacing.x) * 0.5f;
    for (int i = 0; i < NTL_FONT_COUNT; ++i) {
      bool sel = us->ntl_chat_font == i;
      if (i % 2) igSameLine(0, -1);
      igPushStyleColor_Vec4(ImGuiCol_Button,
                            sel ? (ImVec4){0.510f, 0.294f, 0.910f, 0.95f}
                                : (ImVec4){0.200f, 0.160f, 0.320f, 0.85f});
      igPushFont(ntl_pick_font(env, i, sel), igGetFontSize());
      igPushID_Int(300 + i);
      if (igButton(ntl_font_defs[i].label, (ImVec2){fw, igGetFrameHeight() * 1.2f}))
        us->ntl_chat_font = i;
      igPopID();
      igPopFont();
      igPopStyleColor(1);
    }
  }
  igSpacing();

  crystal_section("Layout");
  igTextWrapped("The chat box can also be moved by its header and resized "
                "by its bottom-right corner right in the game.");
  igSpacing();
  float chat_btn_h = igGetFrameHeight() * 1.8f;
  if (igButton("EDIT LAYOUT (chat + players)", (ImVec2){-1.0f, chat_btn_h}))
    ntl_team_set_adjust_mode(env, NTL_CHAT_ADJUST_POSITION);
  igSpacing();
  if (igButton("Reset chat position and size", (ImVec2){-1.0f, 0.0f})) {
    us->ntl_chat_rel_x = 0.012f;
    us->ntl_chat_rel_y = 0.020f;
    us->ntl_chat_rel_w = 0.36f;
    us->ntl_chat_rel_h = 0.44f;
    us->ntl_chat_opacity = 0.20f;
    us->ntl_chat_text_scale = 1.0f;
  }
  igSpacing();

  crystal_section("Sounds");
  if (igCheckbox("Beep on incoming SOS", &us->ntl_beep_sos) && us->ntl_beep_sos)
    ntl_play_sound(0);
  if (igCheckbox("Beep when a new player joins", &us->ntl_beep_new_player) &&
      us->ntl_beep_new_player)
    ntl_play_sound(1);
  if (igCheckbox("Beep on incoming chat message", &us->ntl_beep_chat) &&
      us->ntl_beep_chat)
    ntl_play_sound(2);
  igCheckbox("Turning SOS on also posts \"Help me!\"", &us->ntl_sos_send_help);
  igSpacing();

  crystal_section("Quick messages");
  igTextWrapped("One-tap buttons shown at the top of the chat box. Label is "
                "the button text, message is what gets sent.");
  {
    static char ql[GLOBAL_CHAT_QM_SLOTS][16], qt[GLOBAL_CHAT_QM_SLOTS][96];
    static bool qseeded = false;
    if (!qseeded) {
      for (int i = 0; i < GLOBAL_CHAT_QM_SLOTS; ++i)
        global_chat_qm_get(i, ql[i], sizeof ql[i], qt[i], sizeof qt[i]);
      qseeded = true;
    }
    ImVec2 qav;
    igGetContentRegionAvail(&qav);
    float lw = qav.x * 0.28f;
    for (int i = 0; i < GLOBAL_CHAT_QM_SLOTS; ++i) {
      igPushID_Int(400 + i);
      igSetNextItemWidth(lw);
      bool e1 = igInputTextWithHint("##ql", "Label", ql[i], 7,
                                    ImGuiInputTextFlags_None, NULL, NULL);
      igSameLine(0, -1);
      igSetNextItemWidth(-1);
      bool e2 = igInputTextWithHint("##qt", "Message", qt[i], 80,
                                    ImGuiInputTextFlags_None, NULL, NULL);
      if (e1 || e2) global_chat_qm_set(i, ql[i], qt[i]);
      igPopID();
    }
  }

  } else {
  crystal_section("Players box");
  igCheckbox("Show players box", &us->ntl_players_visible);
  igCheckbox("Show stats (score, rank, ping, FPS)", &us->ntl_players_stats);
  igTextDisabled("Off = names only. FPS is shown for you; teammates show "
                 "score, rank and ping.");
  igSpacing();
  igText("Text size");
  igSameLine(0, 8);
  igSetNextItemWidth(-1);
  igSliderFloat("##ntl_pts", &us->ntl_players_text_scale, 0.6f, 1.8f, "%.2fx",
                ImGuiSliderFlags_AlwaysClamp);
  igTextDisabled("By default the box sits under the leaderboard, with its "
                 "width and text size.");
  igSpacing();
  if (igButton("Move / resize players box", (ImVec2){-1.0f, igGetFrameHeight() * 1.5f}))
    ntl_team_set_adjust_mode(env, NTL_CHAT_ADJUST_POSITION);
  if (igButton("Snap back under the leaderboard", (ImVec2){-1.0f, 0.0f})) {
    us->ntl_players_pos_custom = false;
    us->ntl_players_size_custom = false;
    us->ntl_players_text_scale = 1.0f;
  }
  igSpacing();
  crystal_section("Online players");
  igBeginChild_Str("##ntl_members", (ImVec2){0, 320.0f * ui_s},
                   ImGuiChildFlags_Borders, ImGuiWindowFlags_None);
  if (S.count == 0) {
    igTextDisabled("No players online.");
  } else {
    for (int i = 0; i < S.count; ++i) {
      const char *nm = ntl_clean_name(S.members[i].nick);
      bool in_game = S.members[i].srv[0] &&
                     strcmp(S.members[i].srv, "_GAME_MENU_") != 0;
      igText("%s", nm);
      igSameLine(0, 8);
      if (in_game)
        igTextDisabled("in game - score %d", S.members[i].score);
      else
        igTextDisabled("in menu");
      igSpacing();
    }
  }
  igEndChild(); /* ##ntl_members */
  }

  crystal_panel_end_body();

  /* Pinned footer. Leaving the panel (Save/Back) always locks the chat window
   * back down first. */
  {
    float fb_h = igGetFrameHeight() * 1.6f;
    ImVec2 fav;
    igGetContentRegionAvail(&fav);
    float btn_w = (fav.x - style->ItemSpacing.x) * 0.5f;
    {
      ImVec2 save_pos;
      igGetCursorScreenPos(&save_pos);
      crystal_glow_rect(save_pos, (ImVec2){btn_w, fb_h}, 0.647f, 0.420f, 1.0f);
    }
    igPushStyleColor_Vec4(ImGuiCol_Button,
                          (ImVec4){0.510f, 0.294f, 0.910f, 1.0f});
    igPushStyleColor_Vec4(ImGuiCol_ButtonHovered,
                          (ImVec4){0.569f, 0.353f, 0.960f, 1.0f});
    igPushStyleColor_Vec4(ImGuiCol_ButtonActive,
                          (ImVec4){0.450f, 0.243f, 0.850f, 1.0f});
    if (igButton("Save", (ImVec2){btn_w, fb_h})) {
      ntl_sync_active_credentials(us);
      save_user_settings(us);
      S.next_poll = 0;
    }
    crystal_sheen();
    igPopStyleColor(3);
    igSameLine(0, style->ItemSpacing.x);
    if (igButton("Back", (ImVec2){btn_w, fb_h})) {
      save_user_settings(us);
      popup_was_open = false;
      g->curr_screen = TITLE_SCREEN;
      igCloseCurrentPopup();
    }
    crystal_sheen();
  }

  crystal_panel_end();
  crystal_pop_theme();

  igPopFont();
}
