#include "global_chat.h"

#include "../user.h"
#include "profile_emoji.h"

#include "thermite/tchat.h"
#include "../ui/crystal_theme.h"
#include "thermite/jsr_network.h"
#include "ntl_team.h"

#ifdef ANDROID
#include "../android_glfw_shim.h"
#include "../android_jni.h"
#include "../android_path.h"
#endif

#include <stdio.h>

#include <string.h>
#include <stdlib.h>
#include <ctype.h>
#include "../network/server.h"
#include "screenshot.h"
#include <math.h>
#include <time.h>

#ifndef IM_COL32
#define IM_COL32(R,G,B,A) (((ImU32)(A)<<24)|((ImU32)(B)<<16)|((ImU32)(G)<<8)|((ImU32)(R)))
#endif
/* Theme-aware variant: purple chrome follows the selected lobby background. */
#define GCT(R,G,B,A) crystal_tint_u32(IM_COL32(R,G,B,A))

#define GLOBAL_CHAT_MAX_MESSAGES 50
#define GLOBAL_CHAT_NAME_LEN 32
#define GLOBAL_CHAT_TEXT_LEN 160

/*
 * Fixed 8-char alphanumeric "room key" shared by every
 * player. This lets us reuse the existing team-based JSR
 * relay protocol for a single public room that nobody has
 * to type a key to join.
 */
#define GLOBAL_CHAT_ROOM_KEY "GLOBAL01"

typedef struct {
    char name[GLOBAL_CHAT_NAME_LEN];
    char owner[GLOBAL_CHAT_NAME_LEN];
    char text[GLOBAL_CHAT_TEXT_LEN];
    char time_str[9]; /* "HH:MM:SS\0" */
    unsigned long seq; /* unread sequence number; 0 = our own message */
} global_chat_message;

static bool global_chat_initialized = false;
static bool global_chat_open = false;

/* TEAM CHAT panel state (side-rail tab, close request, panel opacity,
 * unread counter, and the teammate highlighted by LOCATE). */
typedef enum {
    GC_TAB_CHAT = 0,
    GC_TAB_PLAYERS,
    GC_TAB_SOS,
    GC_TAB_SETTINGS
} gc_tab_id;

static int gc_tab = GC_TAB_CHAT;
static bool gc_close_requested = false;
static float gc_panel_alpha = 0.82f;
static unsigned long gc_total_messages = 0;
static unsigned long gc_seen_messages = 0;
static char gc_locate_name[32] = "";

static const char* const gc_tab_ids[4] = {
    "##gc_tab0", "##gc_tab1", "##gc_tab2", "##gc_tab3"
};

/* Epoch milliseconds our own SOS signal is active until; 0 (or any value
 * <= now) means inactive. Session-only -- deliberately never saved to
 * user_settings, so a restart never leaves a stale SOS broadcasting. */
static long long global_chat_sos_until_ms = 0;

static long long global_chat_now_ms(void) {
    struct timespec ts;
    clock_gettime(CLOCK_REALTIME, &ts);
    return (long long)ts.tv_sec * 1000LL + ts.tv_nsec / 1000000LL;
}

void global_chat_set_sos(long long until_ms) {
    global_chat_sos_until_ms = until_ms;
}

bool global_chat_is_sos_active(void) {
    return global_chat_sos_until_ms > global_chat_now_ms();
}

long long global_chat_sos_remaining_ms(void) {
    long long remaining = global_chat_sos_until_ms - global_chat_now_ms();
    return remaining > 0 ? remaining : 0;
}

/* Drag/resize adjust mode -- see global_chat_set_adjust_mode(). */
static global_chat_adjust_mode global_chat_adjust = GLOBAL_CHAT_ADJUST_NONE;

/* Live-tracked rect (relative to viewport work area) while a mode
 * is active, so whichever value was current the instant the player
 * confirms is what gets saved. */
static float global_chat_adjust_x = 0.0f;
static float global_chat_adjust_y = 0.0f;
static float global_chat_adjust_w = 0.0f;
static float global_chat_adjust_h = 0.0f;

/* Networking state for the public/global room. */
static tchat_system* global_chat_tchat = NULL;
static jsr_network* global_chat_net = NULL;

static global_chat_message
    global_chat_messages[GLOBAL_CHAT_MAX_MESSAGES];

static int global_chat_message_count = 0;

/* ---------------------------------------------------------------------
 * Notices (system messages, joined / left, errors). These never go into
 * the chat feed: the newest one pops up as a short toast under the panel
 * header, and the last GC_MAX_EVENTS are kept in the Players tab under
 * "Activity".
 * ------------------------------------------------------------------- */
#define GC_MAX_EVENTS 30
#define GC_TOAST_MS 4000LL
#define GC_TOAST_FADE_MS 600LL

typedef enum {
    GC_EV_SYSTEM = 0,
    GC_EV_JOIN,
    GC_EV_LEAVE,
    GC_EV_RECONNECT
} gc_event_kind;

typedef struct {
    char name[GLOBAL_CHAT_NAME_LEN];
    char text[GLOBAL_CHAT_TEXT_LEN > 96 ? 96 : GLOBAL_CHAT_TEXT_LEN];
    char time_str[9];
    int kind;
} gc_event;

static gc_event gc_events[GC_MAX_EVENTS];
static int gc_event_count = 0;
static long long gc_toast_until_ms = 0;

/* Show "joined / left" and system notices (toast). */
static bool gc_show_events = true;

/* Set while our own just-typed message is added, so it is not counted as
 * unread. */
static bool gc_adding_own = false;

/* Discord-style "NEW MESSAGES" divider: set when the Chat tab is opened
 * with unread messages, placed before the first message whose seq is
 * greater than gc_divider_after, and cleared as soon as the player leaves
 * the Chat tab or collapses the panel. */
static bool gc_chat_viewing = false;
static bool gc_divider_active = false;
static bool gc_divider_scroll = false;
static unsigned long gc_divider_after = 0;

static char global_chat_input[GLOBAL_CHAT_TEXT_LEN] = "";

static void global_chat_panel_contents(
    tenv* env,
    ImVec2 wp,
    ImVec2 ws
);

/* =====================================================================
 * Quick messages: one-tap buttons in the side rail. The label (shown on
 * the button) and the text (sent to chat) of each of the 4 slots can be
 * edited in the Settings tab. Stored in their own small text file so the
 * main settings file layout is untouched.
 * ===================================================================== */
#define GC_QM_COUNT 4
#define GC_QM_LABEL_LEN 7
#define GC_QM_TEXT_LEN 80

/* Wire tag so every teammate's client knows a message is a quick message
 * (and which slot's sound to play) no matter what text each of them has
 * set. It is a 6-byte prefix of invisible Unicode characters: U+2063
 * followed by one of 4 zero-width characters (one per slot). The text
 * after it is the normal chat text; our own client strips the tag before
 * showing the message. */
#define GC_QM_TAG_LEN 6
static const char gc_qm_tag[GC_QM_COUNT][GC_QM_TAG_LEN + 1] = {
    "\xE2\x81\xA3\xE2\x80\x8B",
    "\xE2\x81\xA3\xE2\x80\x8C",
    "\xE2\x81\xA3\xE2\x80\x8D",
    "\xE2\x81\xA3\xE2\x81\xA0"
};

static char gc_qm_label[GC_QM_COUNT][GC_QM_LABEL_LEN];
static char gc_qm_text[GC_QM_COUNT][GC_QM_TEXT_LEN];
static bool gc_qm_sound = true;
/* SOS beep on/off (saved in the same quick_msgs.txt as "sos_sound="). */
static bool gc_sos_sound = true;
static bool gc_qm_loaded = false;

static void gc_qm_defaults(void) {
    static const char* const def_label[GC_QM_COUNT] = {
        "HELP", "GG", "JOIN", "NICE"
    };
    static const char* const def_text[GC_QM_COUNT] = {
        "Help me!", "GG", "Join me!", "Nice!"
    };

    for (int i = 0; i < GC_QM_COUNT; i++) {
        snprintf(gc_qm_label[i], GC_QM_LABEL_LEN, "%s", def_label[i]);
        snprintf(gc_qm_text[i], GC_QM_TEXT_LEN, "%s", def_text[i]);
    }

    gc_qm_sound = true;
}

static void gc_qm_path(char* out, int out_size) {
#ifdef ANDROID
    android_build_path(out, out_size, "quick_msgs.txt");
#else
    snprintf(out, (size_t)out_size, "%s", "quick_msgs.txt");
#endif
}

static void gc_qm_save(void) {
    char path[600];
    gc_qm_path(path, (int)sizeof(path));

    FILE* f = fopen(path, "w");

    if (f == NULL) {
        return;
    }

    fprintf(f, "sound=%d\n", gc_qm_sound ? 1 : 0);
    fprintf(f, "sos_sound=%d\n", gc_sos_sound ? 1 : 0);

    for (int i = 0; i < GC_QM_COUNT; i++) {
        char l[GC_QM_LABEL_LEN];
        char t[GC_QM_TEXT_LEN];

        snprintf(l, sizeof(l), "%s", gc_qm_label[i]);
        snprintf(t, sizeof(t), "%s", gc_qm_text[i]);

        /* The file is line/'|' based, so keep those out of the data. */
        for (char* c = l; *c; c++) {
            if (*c == '|' || *c == '\n' || *c == '\r') *c = ' ';
        }
        for (char* c = t; *c; c++) {
            if (*c == '|' || *c == '\n' || *c == '\r') *c = ' ';
        }

        fprintf(f, "%s|%s\n", l, t);
    }

    fclose(f);
}

/* Called after a backup import replaced quick_msgs.txt. */
void global_chat_reload_quick_msgs(void) {
    gc_qm_loaded = false;
}

static void gc_qm_ensure_loaded(void) {
    if (gc_qm_loaded) {
        return;
    }

    gc_qm_loaded = true;
    gc_qm_defaults();

    char path[600];
    gc_qm_path(path, (int)sizeof(path));

    FILE* f = fopen(path, "r");

    if (f == NULL) {
        return;
    }

    char line[256];
    int slot = 0;

    while (fgets(line, sizeof(line), f) != NULL) {
        size_t n = strlen(line);

        while (n > 0 && (line[n - 1] == '\n' || line[n - 1] == '\r')) {
            line[--n] = '\0';
        }

        if (strncmp(line, "sound=", 6) == 0) {
            gc_qm_sound = line[6] != '0';
            continue;
        }

        if (strncmp(line, "sos_sound=", 10) == 0) {
            gc_sos_sound = line[10] != '0';
            continue;
        }

        if (slot >= GC_QM_COUNT) {
            break;
        }

        char* bar = strchr(line, '|');

        if (bar == NULL) {
            continue;
        }

        *bar = '\0';

        snprintf(gc_qm_label[slot], GC_QM_LABEL_LEN, "%s", line);
        snprintf(gc_qm_text[slot], GC_QM_TEXT_LEN, "%s", bar + 1);

        slot++;
    }

    fclose(f);
}

static void gc_play_quick_sound(int id) {
#ifdef ANDROID
    android_jni_play_quick_sound(id);
#else
    (void)id;
#endif
}

/* SOS beep. kind 0 = urgent alert (a teammate just sent SOS),
 * kind 1 = short confirmation (we sent / are testing our own). */
static void gc_play_sos_beep(int kind) {
#ifdef ANDROID
    /* The urgent alert is the NTL sos.mp3; the short confirm stays a tone. */
    if (kind == 0) android_jni_play_ntl_sound(0);
    else android_jni_play_sos_beep(kind);
#else
    (void)kind;
#endif
}

static void gc_sos_alert_tick(const char* own_name);

/* =====================================================================
 * TEAM CHAT "Tabbed Hub" look -- small drawing helpers.
 * Everything below only changes how the chat is drawn; the relay,
 * messages, SOS, emoji and position/size logic are unchanged.
 * ===================================================================== */
static ImVec2 gc_v2(float x, float y) {
    ImVec2 v;
    v.x = x;
    v.y = y;
    return v;
}

static ImVec2 gc_add(ImVec2 a, float x, float y) {
    return gc_v2(a.x + x, a.y + y);
}

static float gc_clampf(float v, float lo, float hi) {
    return v < lo ? lo : (v > hi ? hi : v);
}

static float gc_text_w(const char* s) {
    ImVec2 sz;
    igCalcTextSize(&sz, s, NULL, false, -1.0f);
    return sz.x;
}

static void gc_text_center(
    ImDrawList* dl,
    ImVec2 mn,
    ImVec2 sz,
    ImU32 col,
    const char* s
) {
    float w = gc_text_w(s);
    float h = igGetTextLineHeight();

    ImDrawList_AddText_Vec2(
        dl,
        gc_v2(
            mn.x + (sz.x - w) * 0.5f,
            mn.y + (sz.y - h) * 0.5f
        ),
        col,
        s,
        NULL
    );
}

/* Rounded flat button: invisible hit area + custom fill. The caller
 * draws the label/icon on top afterwards. */
static bool gc_button(
    const char* id,
    ImVec2 mn,
    ImVec2 sz,
    ImU32 col,
    ImU32 col_hot,
    float rounding,
    ImU32 border
) {
    igSetCursorScreenPos(mn);

    bool clicked =
        igInvisibleButton(id, sz, ImGuiButtonFlags_None);

    bool hot = igIsItemHovered(0) || igIsItemActive();

    ImDrawList* dl = igGetWindowDrawList();

    ImDrawList_AddRectFilled(
        dl,
        mn,
        gc_add(mn, sz.x, sz.y),
        hot ? col_hot : col,
        rounding,
        0
    );

    if (border != 0) {
        ImDrawList_AddRect(
            dl,
            mn,
            gc_add(mn, sz.x, sz.y),
            border,
            rounding,
            0,
            1.0f
        );
    }

    return clicked;
}

/* ---- vector icons (the game font has no emoji glyphs) ---- */
static void gc_icon_chat(ImDrawList* dl, ImVec2 c, float s, ImU32 col) {
    ImDrawList_AddRectFilled(
        dl,
        gc_v2(c.x - s * 0.5f, c.y - s * 0.42f),
        gc_v2(c.x + s * 0.5f, c.y + s * 0.2f),
        col,
        s * 0.18f,
        0
    );
    ImDrawList_AddTriangleFilled(
        dl,
        gc_v2(c.x - s * 0.22f, c.y + s * 0.15f),
        gc_v2(c.x - s * 0.30f, c.y + s * 0.5f),
        gc_v2(c.x + s * 0.08f, c.y + s * 0.15f),
        col
    );
}

static void gc_icon_players(ImDrawList* dl, ImVec2 c, float s, ImU32 col) {
    ImDrawList_AddCircleFilled(
        dl, gc_v2(c.x, c.y - s * 0.18f), s * 0.2f, col, 16
    );
    ImDrawList_AddRectFilled(
        dl,
        gc_v2(c.x - s * 0.38f, c.y + s * 0.08f),
        gc_v2(c.x + s * 0.38f, c.y + s * 0.46f),
        col,
        s * 0.3f,
        ImDrawFlags_RoundCornersTop
    );
}

static void gc_icon_sos(ImDrawList* dl, ImVec2 c, float s, ImU32 col, ImU32 cut) {
    ImDrawList_AddTriangleFilled(
        dl,
        gc_v2(c.x, c.y - s * 0.46f),
        gc_v2(c.x - s * 0.52f, c.y + s * 0.4f),
        gc_v2(c.x + s * 0.52f, c.y + s * 0.4f),
        col
    );
    ImDrawList_AddLine(
        dl,
        gc_v2(c.x, c.y - s * 0.12f),
        gc_v2(c.x, c.y + s * 0.1f),
        cut,
        s * 0.1f
    );
    ImDrawList_AddCircleFilled(
        dl, gc_v2(c.x, c.y + s * 0.26f), s * 0.055f, cut, 8
    );
}

static void gc_icon_gear(ImDrawList* dl, ImVec2 c, float s, ImU32 col) {
    ImDrawList_AddCircle(dl, c, s * 0.26f, col, 20, s * 0.2f);

    for (int i = 0; i < 8; i++) {
        float a = (float)i * 0.785398f;
        float ca = cosf(a);
        float sa = sinf(a);

        ImDrawList_AddLine(
            dl,
            gc_v2(c.x + ca * s * 0.32f, c.y + sa * s * 0.32f),
            gc_v2(c.x + ca * s * 0.47f, c.y + sa * s * 0.47f),
            col,
            s * 0.13f
        );
    }
}

static void gc_icon_x(ImDrawList* dl, ImVec2 c, float s, ImU32 col) {
    ImDrawList_AddLine(
        dl,
        gc_v2(c.x - s * 0.5f, c.y - s * 0.5f),
        gc_v2(c.x + s * 0.5f, c.y + s * 0.5f),
        col,
        2.0f
    );
    ImDrawList_AddLine(
        dl,
        gc_v2(c.x + s * 0.5f, c.y - s * 0.5f),
        gc_v2(c.x - s * 0.5f, c.y + s * 0.5f),
        col,
        2.0f
    );
}

static void gc_icon_send(ImDrawList* dl, ImVec2 c, float s, ImU32 col) {
    ImDrawList_AddTriangleFilled(
        dl,
        gc_v2(c.x - s * 0.45f, c.y - s * 0.5f),
        gc_v2(c.x + s * 0.55f, c.y),
        gc_v2(c.x - s * 0.45f, c.y + s * 0.5f),
        col
    );
}

static void global_chat_try_connect(
    tenv* env
);

static void gc_push_event(const char* name, const char* text, int kind) {
    long long now_ms = global_chat_now_ms();
    gc_event* e;

    /* "left" right before "joined" by the same player = a reconnect blip:
     * fold the two into one "reconnected" entry. */
    if (
        kind == GC_EV_JOIN &&
        gc_event_count > 0 &&
        gc_events[gc_event_count - 1].kind == GC_EV_LEAVE &&
        strcmp(gc_events[gc_event_count - 1].name, name) == 0
    ) {
        e = &gc_events[gc_event_count - 1];
        e->kind = GC_EV_RECONNECT;
    } else {
        if (gc_event_count >= GC_MAX_EVENTS) {
            memmove(
                &gc_events[0], &gc_events[1],
                sizeof(gc_event) * (GC_MAX_EVENTS - 1)
            );
            gc_event_count = GC_MAX_EVENTS - 1;
        }

        e = &gc_events[gc_event_count++];
        e->kind = kind;
    }

    snprintf(e->name, sizeof(e->name), "%s", name);

    if (e->kind == GC_EV_JOIN) {
        snprintf(e->text, sizeof(e->text), "%s joined", name);
    } else if (e->kind == GC_EV_LEAVE) {
        snprintf(e->text, sizeof(e->text), "%s left", name);
    } else if (e->kind == GC_EV_RECONNECT) {
        snprintf(e->text, sizeof(e->text), "%s reconnected", name);
    } else {
        snprintf(e->text, sizeof(e->text), "%s", text);
    }

    time_t now = time(NULL);
    struct tm local_tm;
#ifdef _WIN32
    localtime_s(&local_tm, &now);
#else
    localtime_r(&now, &local_tm);
#endif
    strftime(e->time_str, sizeof(e->time_str), "%H:%M", &local_tm);

    gc_toast_until_ms = now_ms + GC_TOAST_MS;
}

static void global_chat_add_message(
    const char* name,
    const char* owner,
    const char* text
) {
    if (
        name == NULL ||
        text == NULL ||
        text[0] == '\0'
    ) {
        return;
    }

    {
        /* Relay notices arrive as "[SYSTEM]" with "<name> joined/left public
         * chat". Our own local errors use "ZORO" with no owner. A player who
         * is simply nicknamed ZORO must stay a normal chat message. */
        bool relay_notice = strcmp(name, "[SYSTEM]") == 0;
        bool local_notice =
            !gc_adding_own &&
            owner == NULL &&
            strcmp(name, "ZORO") == 0;

        if (relay_notice) {
            static const char* const suffix[2] = {
                " joined public chat", " left public chat"
            };
            size_t len = strlen(text);

            for (int k = 0; k < 2; k++) {
                size_t slen = strlen(suffix[k]);

                if (len > slen && strcmp(text + len - slen, suffix[k]) == 0) {
                    char who[GLOBAL_CHAT_NAME_LEN];
                    snprintf(
                        who, sizeof(who), "%.*s", (int)(len - slen), text
                    );
                    gc_push_event(
                        who, "", k == 0 ? GC_EV_JOIN : GC_EV_LEAVE
                    );
                    return;
                }
            }
        }

        if (relay_notice || local_notice) {
            gc_push_event(name, text, GC_EV_SYSTEM);
            return;
        }
    }

    if (
        global_chat_message_count >=
        GLOBAL_CHAT_MAX_MESSAGES
    ) {
        memmove(
            &global_chat_messages[0],
            &global_chat_messages[1],
            sizeof(global_chat_message) *
            (GLOBAL_CHAT_MAX_MESSAGES - 1)
        );

        global_chat_message_count =
            GLOBAL_CHAT_MAX_MESSAGES - 1;
    }

    if (!gc_adding_own) {
        gc_total_messages++;
    }

    global_chat_message* message =
        &global_chat_messages[
            global_chat_message_count
        ];

    message->seq = gc_adding_own ? 0UL : gc_total_messages;

    strncpy(
        message->name,
        name,
        GLOBAL_CHAT_NAME_LEN - 1
    );

    message->name[
        GLOBAL_CHAT_NAME_LEN - 1
    ] = '\0';

    if (owner != NULL) {
        strncpy(
            message->owner,
            owner,
            GLOBAL_CHAT_NAME_LEN - 1
        );

        message->owner[
            GLOBAL_CHAT_NAME_LEN - 1
        ] = '\0';
    } else {
        message->owner[0] = '\0';
    }

    strncpy(
        message->text,
        text,
        GLOBAL_CHAT_TEXT_LEN - 1
    );

    message->text[
        GLOBAL_CHAT_TEXT_LEN - 1
    ] = '\0';

    time_t now = time(NULL);
    struct tm local_tm;
#ifdef _WIN32
    localtime_s(&local_tm, &now);
#else
    localtime_r(&now, &local_tm);
#endif
    strftime(
        message->time_str,
        sizeof(message->time_str),
        "%H:%M",
        &local_tm
    );

    global_chat_message_count++;
}

/*
 * Looks up the clan owner's label for whichever access key
 * the given username is currently connected with. Empty
 * string if not found (e.g. they've since disconnected).
 */
static void global_chat_find_owner(
    const char* username,
    char* out,
    size_t out_size
) {
    out[0] = '\0';

    if (
        global_chat_net == NULL ||
        username == NULL
    ) {
        return;
    }

    int count =
        jsr_network_roster_count(
            global_chat_net
        );

    for (
        int i = 0;
        i < count;
        i++
    ) {
        char name[32];

        if (
            !jsr_network_roster_name(
                global_chat_net,
                i,
                name,
                sizeof(name)
            )
        ) {
            continue;
        }

        if (
            strcmp(name, username) == 0
        ) {
            jsr_network_roster_owner(
                global_chat_net,
                i,
                out,
                out_size
            );

            return;
        }
    }
}

/*
 * Called by the JSR network layer whenever another
 * player's message arrives from the relay. Our own
 * messages are filtered out before this fires (see
 * jsr_add_chat_message's username check), so we don't
 * need to de-duplicate here.
 */
static void global_chat_on_network_message(
    tchat_message* msg
) {
    if (msg == NULL) {
        return;
    }

    char owner[32];

    global_chat_find_owner(
        msg->username,
        owner,
        sizeof(owner)
    );

    /* Quick message from a teammate: strip the invisible tag, show the
     * clean text, and play that slot's sound (their text can differ
     * from ours -- the tag is what tells us). */
    int qm_slot = -1;
    const char* shown = msg->message;

    for (int i = 0; i < GC_QM_COUNT; i++) {
        if (strncmp(msg->message, gc_qm_tag[i], GC_QM_TAG_LEN) == 0) {
            qm_slot = i;
            shown = msg->message + GC_QM_TAG_LEN;
            break;
        }
    }

    global_chat_add_message(
        msg->username,
        owner,
        shown
    );

    if (qm_slot >= 0) {
        gc_qm_ensure_loaded();

        if (gc_qm_sound) {
            gc_play_quick_sound(qm_slot);
        }
    }
}

void global_chat_toggle_open(void) {
    if (global_chat_open) {
        /* Closed by the draw pass, which also ends any drag/resize mode. */
        gc_close_requested = true;
    } else {
        global_chat_open = true;
    }
}

void global_chat_init(tenv* env) {
    global_chat_initialized = true;
    global_chat_open = false;

    global_chat_message_count = 0;
    gc_event_count = 0;
    gc_toast_until_ms = 0;

    memset(
        global_chat_input,
        0,
        sizeof(global_chat_input)
    );

    /* Figure out the nickname to chat under. */
    const char* nickname = "Player";

    if (
        env != NULL &&
        env->usr != NULL &&
        env->usr->usrs.nickname[0] != '\0'
    ) {
        nickname = env->usr->usrs.nickname;
    }

    /* Local chat-state object (message/member bookkeeping). */
    global_chat_tchat = tchat_create(nickname);

    if (global_chat_tchat == NULL) {
        global_chat_add_message(
            "ZORO",
            NULL,
            "Could not start chat system."
        );

        return;
    }

    tchat_set_on_message_callback(
        global_chat_tchat,
        global_chat_on_network_message
    );

    /* Join the shared public room locally. */
    tchat_join_team(
        global_chat_tchat,
        GLOBAL_CHAT_ROOM_KEY
    );

    /* Network relay client (host/port args are unused; the
     * relay always points at the Railway deployment). */
    global_chat_net = jsr_network_create("", 0);

    if (global_chat_net == NULL) {
        global_chat_add_message(
            "ZORO",
            NULL,
            "Could not start network connection."
        );

        return;
    }

    global_chat_net->chat = global_chat_tchat;

    global_chat_try_connect(env);
}

/*
 * (Re)connects using whatever key is currently saved in
 * usrs->public_chat_key. Safe to call repeatedly -- does
 * nothing if already connected/connecting or if no key is
 * set yet.
 */
static void global_chat_try_connect(
    tenv* env
) {
    if (
        global_chat_net == NULL ||
        env == NULL ||
        env->usr == NULL
    ) {
        return;
    }

    const char* key =
        env->usr->usrs.public_chat_key;

    if (key[0] == '\0') {
        return;
    }

    const char* nickname = "Player";

    if (
        env->usr->usrs.nickname[0] != '\0'
    ) {
        nickname = env->usr->usrs.nickname;
    }

    jsr_network_connect(
        global_chat_net,
        GLOBAL_CHAT_ROOM_KEY,
        nickname,
        key
    );
}

/*
 * If the nickname differs from the one the relay knows us by, leave with the
 * old name and join again on a fresh socket. A second JOIN on the same socket
 * is not used: it depends on the relay removing the old registration, and
 * when it doesn't we appear twice and chat is duplicated.
 */
static void global_chat_apply_nickname(tenv* env) {
    if (
        global_chat_net == NULL ||
        global_chat_net->ws_connection == NULL ||
        env == NULL ||
        env->usr == NULL ||
        env->usr->usrs.public_chat_key[0] == '\0'
    ) {
        /* Not connected: the next connect uses the new name anyway. */
        return;
    }

    const char* name = env->usr->usrs.nickname[0] != '\0' ?
        env->usr->usrs.nickname : "Player";

    if (
        strncmp(
            global_chat_net->username,
            name,
            sizeof(global_chat_net->username) - 1
        ) == 0
    ) {
        return;
    }

    jsr_network_disconnect(global_chat_net);
    global_chat_try_connect(env);
}

void global_chat_update(tenv* env) {
    if (!global_chat_initialized) {
        return;
    }

    /* Real elapsed time: counting 1/60 per frame made every timer below run
     * 2x too fast on 120 Hz screens. */
    static long long last_update_ms = 0;
    long long update_ms = global_chat_now_ms();
    float dt = last_update_ms > 0 ?
        (float)(update_ms - last_update_ms) / 1000.0f : 0.0f;
    last_update_ms = update_ms;

    if (dt < 0.0f || dt > 0.25f) {
        dt = 0.25f;
    }

    if (global_chat_net != NULL) {
        /* Process WebSocket events; must run every frame. */
        jsr_network_update(
            global_chat_net,
            1.0f / 60.0f
        );
    }

    /*
     * Auto-reconnect. The connection reliably dies whenever
     * the app is backgrounded for a bit (the render loop --
     * and with it jsr_network_update() -- simply stops
     * running while minimized, so the socket goes stale),
     * and there's otherwise no retry logic anywhere in the
     * network layer. Try again every few seconds whenever
     * we're disconnected, have a saved key, and that key
     * hasn't been explicitly rejected by the server.
     */
    static float reconnect_timer = 0.0f;
    reconnect_timer += dt;

    if (
        reconnect_timer >= 3.0f &&
        global_chat_net != NULL &&
        !jsr_network_is_connected(global_chat_net) &&
        global_chat_net->ws_connection == NULL &&
        !jsr_network_is_auth_rejected(global_chat_net) &&
        env != NULL &&
        env->usr != NULL &&
        env->usr->usrs.public_chat_key[0] != '\0'
    ) {
        reconnect_timer = 0.0f;

        global_chat_try_connect(env);
    }

    /*
     * If the nickname changes, rejoin under the new one. Debounced, because
     * the nickname box changes on every keystroke. Compared with the name the
     * connection really uses, so an auto-reconnect in the middle of typing
     * cannot leave us joined under a half-typed name.
     */
    static char pending_nickname[64] = "";
    static float nickname_settle_timer = 0.0f;

    if (
        global_chat_net != NULL &&
        global_chat_net->ws_connection != NULL &&
        env != NULL &&
        env->usr != NULL
    ) {
        const char* current_nickname = env->usr->usrs.nickname[0] != '\0' ?
            env->usr->usrs.nickname : "Player";

        if (strcmp(pending_nickname, current_nickname) != 0) {
            /* Still being edited: restart the wait. */
            snprintf(
                pending_nickname, sizeof(pending_nickname),
                "%s", current_nickname
            );
            nickname_settle_timer = 0.0f;
        } else {
            nickname_settle_timer += dt;

            if (nickname_settle_timer >= 2.0f) {
                nickname_settle_timer = 0.0f;
                global_chat_apply_nickname(env);
            }
        }
    }

    /* Beep when a teammate newly turns SOS on. */
    {
        static float sos_alert_timer = 0.0f;
        sos_alert_timer += dt;

        if (sos_alert_timer >= 0.25f) {
            sos_alert_timer = 0.0f;

            const char* own = NULL;

            if (
                env != NULL && env->usr != NULL &&
                env->usr->usrs.nickname[0] != '\0'
            ) {
                own = env->usr->usrs.nickname;
            }

            gc_sos_alert_tick(own);
        }
    }

    /*
     * Broadcast our own position roughly twice a second
     * while actually playing, so other Public Chat players
     * on the same game server can see us on their minimap.
     */
    static float location_timer = 0.0f;
    location_timer += dt;

    if (
        location_timer >= 0.5f &&
        global_chat_net != NULL &&
        jsr_network_is_connected(global_chat_net) &&
        env != NULL &&
        env->usr != NULL
    ) {
        location_timer = 0.0f;

        game_data* gdata = &env->usr->gdata;

        if (
            gdata->curr_screen == PLAYING &&
            gdata->conn == CONNECTED
        ) {
            int snakes_len =
                tdarray_length(gdata->data.snakes);

            for (
                int i = 0;
                i < snakes_len;
                i++
            ) {
                snake* s =
                    gdata->data.snakes + i;

                if (s->id == gdata->data.snake_id) {
                    user_settings* own_usrs = &env->usr->usrs;

                    jsr_network_send_location(
                        global_chat_net,
                        s->xx + s->fx,
                        s->yy + s->fy,
                        own_usrs->ipv4,
                        own_usrs->own_marker_shape,
                        own_usrs->own_marker_color[0],
                        own_usrs->own_marker_color[1],
                        own_usrs->own_marker_color[2],
                        gdata->data.score,
                        gdata->data.ping,
                        global_chat_is_sos_active(),
                        own_usrs->profile_emoji_id
                    );

                    break;
                }
            }
        }
    }
}

global_chat_adjust_mode global_chat_get_adjust_mode(void) {
    return global_chat_adjust;
}

void global_chat_set_adjust_mode(
    tenv* env,
    global_chat_adjust_mode mode
) {
    if (mode == global_chat_adjust) {
        return;
    }

    if (
        global_chat_adjust != GLOBAL_CHAT_ADJUST_NONE &&
        mode == GLOBAL_CHAT_ADJUST_NONE
    ) {
        /* Confirming -- persist whatever rect was last captured
         * this session while dragging/resizing. */
        if (env != NULL && env->usr != NULL) {
            user_settings* usrs = &env->usr->usrs;

            usrs->public_chat_pos_custom = true;
            usrs->public_chat_rel_x = global_chat_adjust_x;
            usrs->public_chat_rel_y = global_chat_adjust_y;
            usrs->public_chat_rel_w = global_chat_adjust_w;
            usrs->public_chat_rel_h = global_chat_adjust_h;

            save_user_settings(usrs);
        }
    } else if (
        global_chat_adjust == GLOBAL_CHAT_ADJUST_NONE &&
        mode != GLOBAL_CHAT_ADJUST_NONE
    ) {
        /* Entering a mode -- make sure there's something visible
         * to drag/resize, and seed the tracked rect from wherever
         * the window currently sits so the first frame doesn't
         * jump it somewhere unexpected. */
        global_chat_open = true;

        if (env != NULL && env->usr != NULL) {
            user_settings* usrs = &env->usr->usrs;
            ImGuiViewport* vp = igGetMainViewport();

            if (
                !usrs->public_chat_pos_custom &&
                vp->WorkSize.x > 0.0f &&
                vp->WorkSize.y > 0.0f
            ) {
                float default_w = fminf(480.0f, vp->WorkSize.x - 36.0f);
                float default_h = fminf(420.0f, vp->WorkSize.y - 36.0f);

                usrs->public_chat_rel_x = 18.0f / vp->WorkSize.x;
                usrs->public_chat_rel_y = 18.0f / vp->WorkSize.y;
                usrs->public_chat_rel_w = default_w / vp->WorkSize.x;
                usrs->public_chat_rel_h = default_h / vp->WorkSize.y;
            }

            global_chat_adjust_x = usrs->public_chat_rel_x;
            global_chat_adjust_y = usrs->public_chat_rel_y;
            global_chat_adjust_w = usrs->public_chat_rel_w;
            global_chat_adjust_h = usrs->public_chat_rel_h;
        }
    }

    global_chat_adjust = mode;
}

/* The JSR "TEAM CHAT" window is retired -- the NTL team chat box
 * (ntl_team.c) replaces it. Set to 1 to bring the old window back. The JSR
 * connection itself (minimap teammate dots, SOS, teammate highlight) keeps
 * running through global_chat_update(). */
#define GLOBAL_CHAT_WINDOW_ENABLED 0

void global_chat_draw(tenv* env) {
    if (!GLOBAL_CHAT_WINDOW_ENABLED) {
        return;
    }

    if (!global_chat_initialized) {
        return;
    }

    ImGuiViewport* viewport =
        igGetMainViewport();

    /*
     * One window, one persistent ID, used for both the small
     * collapsed card and the full expanded chat box, so the
     * position stays put across the transition.
     */
    const char* title = "##zoro_chat_window";

    ImVec2 collapsed_size = {
        170.0f,
        108.0f
    };

    user_settings* usrs =
        (env != NULL && env->usr != NULL) ?
            &env->usr->usrs :
            NULL;

    /*
     * Menus and settings screens: the little collapsed card would sit
     * on top of their buttons and swallow the taps (it is drawn last,
     * and on Android it also registers a touch-capture rect). Skip it
     * entirely there. It stays on the title screen and in matches, and
     * an expanded chat or an active position/size adjustment is never
     * hidden. Skipping the draw also drops the capture rect, which is
     * rebuilt every frame.
     */
    if (
        env != NULL && env->usr != NULL &&
        !global_chat_open &&
        global_chat_adjust == GLOBAL_CHAT_ADJUST_NONE
    ) {
        screen gc_scr = env->usr->gdata.curr_screen;

        if (gc_scr != TITLE_SCREEN && gc_scr != PLAYING) {
            return;
        }
    }

    ImVec2 expanded_size;
    ImVec2 fixed_pos;

    if (usrs != NULL && usrs->public_chat_pos_custom) {
        expanded_size.x = usrs->public_chat_rel_w * viewport->WorkSize.x;
        expanded_size.y = usrs->public_chat_rel_h * viewport->WorkSize.y;
        fixed_pos.x = viewport->WorkPos.x + usrs->public_chat_rel_x * viewport->WorkSize.x;
        fixed_pos.y = viewport->WorkPos.y + usrs->public_chat_rel_y * viewport->WorkSize.y;
    } else {
        expanded_size.x = 480.0f;
        expanded_size.y = 420.0f;
        fixed_pos.x = viewport->WorkPos.x + 18.0f;
        fixed_pos.y = viewport->WorkPos.y + 18.0f;
    }

    float chat_min_w = fminf(260.0f, viewport->WorkSize.x - 36.0f);
    float chat_min_h = fminf(220.0f, viewport->WorkSize.y - 36.0f);
    float chat_max_w = fmaxf(chat_min_w, viewport->WorkSize.x - 36.0f);
    float chat_max_h = fmaxf(chat_min_h, viewport->WorkSize.y - 36.0f);

    if (expanded_size.x > chat_max_w) expanded_size.x = chat_max_w;
    if (expanded_size.y > chat_max_h) expanded_size.y = chat_max_h;
    if (expanded_size.x < chat_min_w) expanded_size.x = chat_min_w;
    if (expanded_size.y < chat_min_h) expanded_size.y = chat_min_h;

    /* Keep it fully on-screen for whatever size ended up in effect. The
     * small collapsed card is clamped by its own size so it can be
     * dragged right up to any edge. */
    ImVec2 clamp_sz = global_chat_open ? expanded_size : collapsed_size;

    if (fixed_pos.x < viewport->WorkPos.x) {
        fixed_pos.x = viewport->WorkPos.x;
    }
    if (fixed_pos.x > viewport->WorkPos.x + viewport->WorkSize.x - clamp_sz.x) {
        fixed_pos.x = viewport->WorkPos.x + viewport->WorkSize.x - clamp_sz.x;
    }
    if (fixed_pos.y < viewport->WorkPos.y) {
        fixed_pos.y = viewport->WorkPos.y;
    }
    if (fixed_pos.y > viewport->WorkPos.y + viewport->WorkSize.y - clamp_sz.y) {
        fixed_pos.y = viewport->WorkPos.y + viewport->WorkSize.y - clamp_sz.y;
    }

    /*
     * Position and size are forced every frame (no drag, no resize)
     * unless the player is adjusting them (RESIZE button, Settings
     * tab, or the TEAM CHAT settings panel) -- then ImGui's own
     * drag/resize takes over until they confirm.
     */
    bool adjusting_pos =
        global_chat_open &&
        global_chat_adjust == GLOBAL_CHAT_ADJUST_POSITION;

    bool adjusting_size =
        global_chat_open &&
        global_chat_adjust == GLOBAL_CHAT_ADJUST_SIZE;

    igSetNextWindowPos(
        fixed_pos,
        adjusting_pos ? ImGuiCond_Appearing : ImGuiCond_Always,
        (ImVec2){0.0f, 0.0f}
    );

    igSetNextWindowSize(
        global_chat_open ?
            expanded_size :
            collapsed_size,
        adjusting_size ? ImGuiCond_Appearing : ImGuiCond_Always
    );

    if (adjusting_size) {
        igSetNextWindowSizeConstraints(
            (ImVec2){chat_min_w, chat_min_h},
            (ImVec2){chat_max_w, chat_max_h},
            NULL,
            NULL
        );
    }

    ImGuiWindowFlags flags =
        ImGuiWindowFlags_NoTitleBar |
        ImGuiWindowFlags_NoCollapse |
        ImGuiWindowFlags_NoSavedSettings |
        ImGuiWindowFlags_NoScrollbar |
        ImGuiWindowFlags_NoScrollWithMouse |
        ImGuiWindowFlags_NoBackground;

    if (!adjusting_pos) {
        flags |= ImGuiWindowFlags_NoMove;
    }

    if (!adjusting_size) {
        flags |= ImGuiWindowFlags_NoResize;
    }

    /* The whole look is drawn by hand, so the window itself is just
     * a transparent, border-less, padding-less canvas. */
    igPushStyleVar_Vec2(
        ImGuiStyleVar_WindowPadding,
        (ImVec2){0.0f, 0.0f}
    );
    igPushStyleVar_Float(ImGuiStyleVar_WindowBorderSize, 0.0f);
    igPushStyleVar_Float(ImGuiStyleVar_WindowRounding, 0.0f);

    if (igBegin(title, NULL, flags)) {
        ImVec2 live_pos;
        ImVec2 live_size;

        igGetWindowPos(&live_pos);
        igGetWindowSize(&live_size);

#ifdef ANDROID
        android_ui_capture_rect(
            live_pos.x,
            live_pos.y,
            live_pos.x + live_size.x,
            live_pos.y + live_size.y
        );
#endif

        if (
            (adjusting_pos || adjusting_size) &&
            viewport->WorkSize.x > 0.0f &&
            viewport->WorkSize.y > 0.0f
        ) {
            /* Track the live rect so whatever it is the instant the
             * player confirms is what gets saved. */
            global_chat_adjust_x =
                (live_pos.x - viewport->WorkPos.x) / viewport->WorkSize.x;
            global_chat_adjust_y =
                (live_pos.y - viewport->WorkPos.y) / viewport->WorkSize.y;
            global_chat_adjust_w =
                live_size.x / viewport->WorkSize.x;
            global_chat_adjust_h =
                live_size.y / viewport->WorkSize.y;
        }

        if (!global_chat_open) {
            /* ---- collapsed card: "TEAM CHAT" + Open ---- */
            gc_chat_viewing = false;
            gc_divider_active = false;
            ImDrawList* dl = igGetWindowDrawList();
            ImVec2 p = live_pos;
            ImVec2 sz = live_size;

            ImDrawList_AddRectFilled(
                dl, p, gc_add(p, sz.x, sz.y),
                GCT(36, 22, 64, 230), 20.0f, 0
            );
            ImDrawList_AddRect(
                dl, p, gc_add(p, sz.x, sz.y),
                GCT(190, 160, 255, 115), 20.0f, 0, 1.5f
            );

            float head_h = 44.0f;

            gc_text_center(
                dl, p, gc_v2(sz.x, head_h),
                IM_COL32(241, 236, 255, 255), "TEAM CHAT"
            );

            ImDrawList_AddLine(
                dl,
                gc_v2(p.x + 1.0f, p.y + head_h),
                gc_v2(p.x + sz.x - 1.0f, p.y + head_h),
                GCT(190, 160, 255, 64),
                1.0f
            );

            ImVec2 bmn = gc_v2(p.x + 12.0f, p.y + head_h + 11.0f);
            ImVec2 bsz = gc_v2(sz.x - 24.0f, sz.y - head_h - 23.0f);

            if (
                gc_button(
                    "##gc_open",
                    bmn,
                    bsz,
                    GCT(120, 70, 220, 255),
                    GCT(145, 92, 245, 255),
                    12.0f,
                    0
                )
            ) {
                global_chat_open = true;
            }

            /* Soft highlight on the top half = the gradient look. */
            ImDrawList_AddRectFilled(
                dl,
                bmn,
                gc_v2(bmn.x + bsz.x, bmn.y + bsz.y * 0.5f),
                IM_COL32(255, 255, 255, 34),
                12.0f,
                ImDrawFlags_RoundCornersTop
            );

            gc_text_center(
                dl, bmn, bsz,
                IM_COL32(255, 255, 255, 255), "Open"
            );

            /* Unread badge (WhatsApp style) on the top-right corner of the
             * card. Drawn on the foreground list so the window clip does
             * not cut it off. */
            {
                unsigned long unread_n = gc_total_messages - gc_seen_messages;

                if (unread_n > 0) {
                    char ub[8];

                    if (unread_n > 99) {
                        snprintf(ub, sizeof(ub), "99+");
                    } else {
                        snprintf(ub, sizeof(ub), "%lu", unread_n);
                    }

                    ImDrawList* fdl =
                        igGetForegroundDrawList_ViewportPtr(viewport);
                    float bh = 22.0f;
                    float bw = fmaxf(bh, gc_text_w(ub) + 12.0f);
                    ImVec2 bmx = gc_v2(p.x + sz.x - 3.0f, p.y + 3.0f + bh);
                    ImVec2 bmn2 = gc_v2(bmx.x - bw, p.y + 3.0f);

                    ImDrawList_AddRectFilled(
                        fdl, bmn2, bmx,
                        IM_COL32(255, 59, 78, 255), bh * 0.5f, 0
                    );
                    ImDrawList_AddRect(
                        fdl, bmn2, bmx,
                        GCT(36, 22, 64, 255), bh * 0.5f, 0, 2.0f
                    );
                    gc_text_center(
                        fdl, bmn2, gc_v2(bw, bh),
                        IM_COL32(255, 255, 255, 255), ub
                    );
                }
            }

            /* Drag handle: the whole card. It MUST be submitted after the
             * Open button: when items overlap, ImGui gives the tap to the
             * first one submitted, so the Open button claims its own area
             * and this handle gets the rest (header and margins). Position
             * is applied next frame (it is forced from the saved values
             * above) and saved when the finger / mouse is released. */
            igSetCursorScreenPos(p);
            igInvisibleButton("##gc_drag", sz, ImGuiButtonFlags_None);

            static bool gc_dragging = false;

            if (
                usrs != NULL &&
                igIsItemActive() &&
                igIsMouseDragging(ImGuiMouseButton_Left, 4.0f) &&
                viewport->WorkSize.x > 0.0f &&
                viewport->WorkSize.y > 0.0f
            ) {
                ImGuiIO* gc_io = igGetIO_Nil();
                float nx = p.x + gc_io->MouseDelta.x;
                float ny = p.y + gc_io->MouseDelta.y;
                float max_x = viewport->WorkPos.x + viewport->WorkSize.x - sz.x;
                float max_y = viewport->WorkPos.y + viewport->WorkSize.y - sz.y;

                if (nx < viewport->WorkPos.x) nx = viewport->WorkPos.x;
                if (ny < viewport->WorkPos.y) ny = viewport->WorkPos.y;
                if (nx > max_x) nx = max_x;
                if (ny > max_y) ny = max_y;

                if (!usrs->public_chat_pos_custom) {
                    /* First move: seed the expanded size the same way
                     * the Adjust Position screen does, so opening the
                     * chat afterwards keeps its default size. */
                    float dw = fminf(480.0f, viewport->WorkSize.x - 36.0f);
                    float dh = fminf(420.0f, viewport->WorkSize.y - 36.0f);

                    usrs->public_chat_rel_w = dw / viewport->WorkSize.x;
                    usrs->public_chat_rel_h = dh / viewport->WorkSize.y;
                    usrs->public_chat_pos_custom = true;
                }

                usrs->public_chat_rel_x =
                    (nx - viewport->WorkPos.x) / viewport->WorkSize.x;
                usrs->public_chat_rel_y =
                    (ny - viewport->WorkPos.y) / viewport->WorkSize.y;
                gc_dragging = true;
            }

            if (gc_dragging && !igIsItemActive()) {
                gc_dragging = false;

                if (usrs != NULL) {
                    save_user_settings(usrs);
                }
            }
        } else {
            global_chat_panel_contents(
                env,
                live_pos,
                live_size
            );
        }
    }

    igEnd();

    igPopStyleVar(3);

    if (
        global_chat_open &&
        gc_close_requested
    ) {
        global_chat_open = false;

        /* Closing the window mid-adjustment would otherwise leave
         * adjust mode dangling with nothing to drag/resize. */
        if (global_chat_adjust != GLOBAL_CHAT_ADJUST_NONE) {
            global_chat_set_adjust_mode(env, GLOBAL_CHAT_ADJUST_NONE);
        }
    }

    gc_close_requested = false;
}

/* ---------------------------------------------------------------------
 * Panel contents helpers
 * ------------------------------------------------------------------- */

/* `text` is what we show locally; `wire` (may equal text) is what is
 * relayed to everyone else. */
static void gc_send_text_ex(tenv* env, const char* text, const char* wire) {
    if (text == NULL || text[0] == '\0') {
        return;
    }

    const char* nickname = env->usr->usrs.nickname;

    if (nickname == NULL || nickname[0] == '\0') {
        nickname = "Player";
    }

    /* If the name was just changed, rejoin first so teammates see this
     * message under the new name (it is queued until connected). */
    global_chat_apply_nickname(env);

    /* Show it immediately for the sender (never counts as unread). */
    gc_adding_own = true;
    global_chat_add_message(
        nickname,
        NULL,
        text
    );
    gc_adding_own = false;

    /* Relay it to everyone else. */
    if (global_chat_net != NULL) {
        jsr_network_send_message(
            global_chat_net,
            wire
        );
    }
}

static void gc_send_text(tenv* env, const char* text) {
    gc_send_text_ex(env, text, text);
}

static void gc_submit_message(tenv* env) {
    if (global_chat_input[0] == '\0') {
        return;
    }

    gc_send_text(env, global_chat_input);

    memset(global_chat_input, 0, sizeof(global_chat_input));
}

/* One-tap quick message from the side rail. */
static void gc_send_quick(tenv* env, int slot) {
    if (slot < 0 || slot >= GC_QM_COUNT || gc_qm_text[slot][0] == '\0') {
        return;
    }

    /* Relay with the invisible quick-message tag so teammates hear this
     * slot's sound whatever their own quick texts are. */
    char wire[GC_QM_TAG_LEN + GC_QM_TEXT_LEN];
    snprintf(wire, sizeof(wire), "%s%s", gc_qm_tag[slot], gc_qm_text[slot]);

    gc_send_text_ex(env, gc_qm_text[slot], wire);

    if (gc_qm_sound) {
        gc_play_quick_sound(slot);
    }
}

static void gc_toggle_sos(void) {
    if (global_chat_is_sos_active()) {
        global_chat_set_sos(0);
    } else {
        /* Active for 5 minutes, or until manually cancelled --
         * whichever comes first. Re-broadcast happens automatically
         * on the next twice-a-second location update. */
        global_chat_set_sos(
            global_chat_now_ms() + 5LL * 60LL * 1000LL
        );

        if (gc_sos_sound) {
            gc_play_sos_beep(1);
        }
    }
}

void global_chat_qm_get(int slot, char* label, int label_cap,
                        char* text, int text_cap) {
    if (label != NULL && label_cap > 0) label[0] = '\0';
    if (text != NULL && text_cap > 0) text[0] = '\0';
    if (slot < 0 || slot >= GC_QM_COUNT) return;
    gc_qm_ensure_loaded();
    if (label != NULL && label_cap > 0)
        snprintf(label, (size_t)label_cap, "%s", gc_qm_label[slot]);
    if (text != NULL && text_cap > 0)
        snprintf(text, (size_t)text_cap, "%s", gc_qm_text[slot]);
}

void global_chat_qm_set(int slot, const char* label, const char* text) {
    if (slot < 0 || slot >= GC_QM_COUNT) return;
    gc_qm_ensure_loaded();
    snprintf(gc_qm_label[slot], GC_QM_LABEL_LEN, "%s", label ? label : "");
    snprintf(gc_qm_text[slot], GC_QM_TEXT_LEN, "%s", text ? text : "");
    gc_qm_save();
}

bool global_chat_sos_toggle(void) {
    gc_qm_ensure_loaded();
    gc_toggle_sos();
    return global_chat_is_sos_active();
}

void global_chat_sos_alert_beep(void) {
    gc_qm_ensure_loaded();
    if (gc_sos_sound) gc_play_sos_beep(0);
}

static void gc_toggle_adjust(tenv* env, global_chat_adjust_mode mode) {
    if (global_chat_adjust == mode) {
        /* Confirms (saves) and locks back down. */
        global_chat_set_adjust_mode(env, GLOBAL_CHAT_ADJUST_NONE);
    } else if (global_chat_adjust != GLOBAL_CHAT_ADJUST_NONE) {
        /* Switching straight from one mode to the other. */
        global_chat_set_adjust_mode(env, mode);
    } else {
        global_chat_set_adjust_mode(env, mode);
    }
}

/* =====================================================================
 * Redesign helpers: emoji font, text clipping, player data, badges,
 * section titles and pill buttons.
 * ===================================================================== */

/* Liberation Sans -- the only panel font that has the profile-emoji
 * glyphs (the default panel font, JetBrains Mono, does not). Set every
 * frame from global_chat_panel_contents(). */
static ImFont* gc_emoji_font = NULL;


/* True once a finger/mouse drag scrolled a list since the last press, so
 * the release of that drag is not mistaken for a tap on a row. */
static bool gc_scroll_dragged = false;

static void gc_emoji_push(void) {
    if (gc_emoji_font != NULL) {
        igPushFont(gc_emoji_font, 0.0f); /* 0 = keep current size */
    }
}

static void gc_emoji_pop(void) {
    if (gc_emoji_font != NULL) {
        igPopFont();
    }
}

static float gc_emoji_w(const char* s) {
    gc_emoji_push();
    float w = gc_text_w(s);
    gc_emoji_pop();
    return w;
}

static void gc_emoji_text(ImDrawList* dl, ImVec2 pos, ImU32 col, const char* s) {
    gc_emoji_push();
    ImDrawList_AddText_Vec2(dl, pos, col, s, NULL);
    gc_emoji_pop();
}

static void gc_emoji_center(
    ImDrawList* dl, ImVec2 mn, ImVec2 sz, ImU32 col, const char* s
) {
    gc_emoji_push();
    gc_text_center(dl, mn, sz, col, s);
    gc_emoji_pop();
}

/* True if the text has any non-ASCII byte (emoji etc.): those glyphs only
 * exist in the emoji font, not in the panel's mono font. */
static bool gc_has_non_ascii(const char* s) {
    for (; *s != '\0'; s++) {
        if ((unsigned char)*s >= 0x80) {
            return true;
        }
    }

    return false;
}

/* ---- colour emoji (the sprites the minimap dots use) ---------------- */

/* Decode one UTF-8 codepoint and advance *pp (bad bytes come back as-is). */
static unsigned int gc_utf8_decode(const char** pp) {
    const unsigned char* p = (const unsigned char*)*pp;
    unsigned int c = p[0];
    int n = 0;
    unsigned int cp = c;

    if (c == 0) {
        return 0;
    }

    if (c >= 0xF0 && c < 0xF8) { cp = c & 0x07; n = 3; }
    else if (c >= 0xE0) { cp = c & 0x0F; n = 2; }
    else if (c >= 0xC0) { cp = c & 0x1F; n = 1; }

    int used = 1;

    for (int i = 0; i < n; i++) {
        if ((p[1 + i] & 0xC0) != 0x80) {
            *pp += 1;
            return c;
        }

        cp = (cp << 6) | (p[1 + i] & 0x3F);
        used++;
    }

    *pp += used;
    return cp;
}

static int gc_utf8_encode(unsigned int cp, char* out) {
    if (cp < 0x80) {
        out[0] = (char)cp;
        out[1] = '\0';
        return 1;
    }

    if (cp < 0x800) {
        out[0] = (char)(0xC0 | (cp >> 6));
        out[1] = (char)(0x80 | (cp & 0x3F));
        out[2] = '\0';
        return 2;
    }

    if (cp < 0x10000) {
        out[0] = (char)(0xE0 | (cp >> 12));
        out[1] = (char)(0x80 | ((cp >> 6) & 0x3F));
        out[2] = (char)(0x80 | (cp & 0x3F));
        out[3] = '\0';
        return 3;
    }

    out[0] = (char)(0xF0 | (cp >> 18));
    out[1] = (char)(0x80 | ((cp >> 12) & 0x3F));
    out[2] = (char)(0x80 | ((cp >> 6) & 0x3F));
    out[3] = (char)(0x80 | (cp & 0x3F));
    out[4] = '\0';
    return 4;
}

/* Does the text contain at least one emoji that has a colour picture? */
static bool gc_text_has_sprite(const char* s) {
    if (!ntl_emoji_ready()) {
        return false;
    }

    const char* p = s;

    while (*p != '\0') {
        unsigned int cp = gc_utf8_decode(&p);

        if (cp >= 0x2600 && ntl_emoji_index_for_cp(cp) >= 0) {
            return true;
        }
    }

    return false;
}

/* Width an emoji takes next to text, and drawing it (sprite or legacy
 * glyph) for a profile-emoji id as sent in the location packet. */
static float gc_pemoji_w(int id, float lh) {
    if (profile_emoji_is_sprite(id)) {
        return ntl_emoji_ready() ? lh * 1.25f : 0.0f;
    }

    const char* g = profile_emoji_at(id);

    return g[0] != '\0' ? gc_emoji_w(g) : 0.0f;
}

static void gc_pemoji_draw(ImDrawList* dl, ImVec2 p, int id, float lh) {
    if (profile_emoji_is_sprite(id)) {
        if (ntl_emoji_ready()) {
            float es = lh * 1.25f;
            float y = p.y - (es - lh) * 0.5f;

            ntl_emoji_draw(
                dl, gc_v2(p.x, y), gc_v2(p.x + es, y + es),
                id - PROFILE_EMOJI_SPRITE_BASE,
                IM_COL32(255, 255, 255, 255)
            );
        }

        return;
    }

    const char* g = profile_emoji_at(id);

    if (g[0] != '\0') {
        gc_emoji_text(dl, p, IM_COL32(255, 255, 255, 255), g);
    }
}

/* Word-wrapped text with colour emoji drawn inline as pictures. Used for
 * chat messages that contain emoji. draw=false only measures. Returns
 * the height. */
typedef struct {
    ImDrawList* dl;
    ImVec2 origin;
    ImU32 col;
    bool draw;
    float wrap_w, lh, es, line_h, x, y;
} gc_rich;

static void gc_rich_fit(gc_rich* r, float w) {
    if (r->x > 0.0f && r->x + w > r->wrap_w) {
        r->x = 0.0f;
        r->y += r->line_h;
    }
}

static void gc_rich_text_atom(gc_rich* r, const char* str) {
    bool ext = gc_has_non_ascii(str);
    float w;

    if (ext) gc_emoji_push();
    w = gc_text_w(str);
    if (ext) gc_emoji_pop();

    gc_rich_fit(r, w);

    if (r->draw) {
        ImVec2 pos = gc_v2(
            r->origin.x + r->x,
            r->origin.y + r->y + (r->line_h - r->lh) * 0.5f
        );

        if (ext) gc_emoji_push();
        ImDrawList_AddText_Vec2(r->dl, pos, r->col, str, NULL);
        if (ext) gc_emoji_pop();
    }

    r->x += w;
}

static void gc_rich_word(gc_rich* r, const char* word) {
    if (word[0] == '\0') {
        return;
    }

    bool ext = gc_has_non_ascii(word);
    float w;

    if (ext) gc_emoji_push();
    w = gc_text_w(word);
    if (ext) gc_emoji_pop();

    if (w <= r->wrap_w) {
        gc_rich_text_atom(r, word);
        return;
    }

    /* A single word wider than the line: break it by character. */
    const char* q = word;

    while (*q != '\0') {
        const char* st = q;
        gc_utf8_decode(&q);

        char one[8];
        size_t n = (size_t)(q - st);

        if (n >= sizeof(one)) n = sizeof(one) - 1;

        memcpy(one, st, n);
        one[n] = '\0';

        gc_rich_text_atom(r, one);
    }
}

static float gc_rich_text(
    const char* text, float wrap_w, float lh,
    bool draw, ImDrawList* dl, ImVec2 origin, ImU32 col
) {
    gc_rich r;
    r.dl = dl;
    r.origin = origin;
    r.col = col;
    r.draw = draw;
    r.wrap_w = wrap_w;
    r.lh = lh;
    r.es = lh * 1.25f;
    r.line_h = lh * 1.4f;
    r.x = 0.0f;
    r.y = 0.0f;

    float space_w = gc_text_w(" ");
    char word[128];
    size_t wl = 0;
    const char* p = text;

    word[0] = '\0';

    while (*p != '\0') {
        const char* st = p;
        unsigned int cp = gc_utf8_decode(&p);
        int idx = cp >= 0x2600 ? ntl_emoji_index_for_cp(cp) : -1;

        if (cp == ' ' || cp == '\n' || cp == 0xFE0F || idx >= 0) {
            word[wl] = '\0';
            gc_rich_word(&r, word);
            wl = 0;

            if (idx >= 0) {
                gc_rich_fit(&r, r.es);

                if (draw) {
                    ImVec2 a = gc_v2(
                        origin.x + r.x,
                        origin.y + r.y + (r.line_h - r.es) * 0.5f
                    );

                    ntl_emoji_draw(
                        dl, a, gc_v2(a.x + r.es, a.y + r.es), idx,
                        IM_COL32(255, 255, 255, 255)
                    );
                }

                r.x += r.es + lh * 0.12f;
            } else if (cp == ' ' || cp == '\n') {
                if (r.x > 0.0f) {
                    r.x += space_w;
                }
            }
        } else {
            size_t n = (size_t)(p - st);

            if (wl + n >= sizeof(word)) {
                word[wl] = '\0';
                gc_rich_word(&r, word);
                wl = 0;
            }

            memcpy(word + wl, st, n);
            wl += n;
        }
    }

    word[wl] = '\0';
    gc_rich_word(&r, word);

    return r.y + r.line_h;
}

/* Copy `s` into out, ending with ".." if it has to be cut to fit max_w. */
static void gc_clip_text(char* out, size_t cap, const char* s, float max_w) {
    if (cap == 0) {
        return;
    }

    snprintf(out, cap, "%s", s != NULL ? s : "");

    if (max_w <= 0.0f) {
        out[0] = '\0';
        return;
    }

    if (gc_text_w(out) <= max_w) {
        return;
    }

    size_t len = strlen(out);

    while (len > 0) {
        len--;

        while (len > 0 && ((unsigned char)out[len] & 0xC0) == 0x80) {
            len--;
        }

        if (len + 3 > cap) {
            continue;
        }

        out[len] = '.';
        out[len + 1] = '.';
        out[len + 2] = '\0';

        if (gc_text_w(out) <= max_w) {
            return;
        }

        out[len] = '\0';
    }

    out[0] = '\0';
}

/* 188582 -> "188,582" */
static void gc_fmt_num(char* out, size_t cap, long long v) {
    char raw[32];
    snprintf(raw, sizeof(raw), "%lld", v < 0 ? 0LL : v);

    size_t n = strlen(raw);
    size_t o = 0;

    for (size_t i = 0; i < n && o + 2 < cap; i++) {
        out[o++] = raw[i];

        size_t left = n - i - 1;

        if (left > 0 && left % 3 == 0 && o + 2 < cap) {
            out[o++] = ',';
        }
    }

    out[o] = '\0';
}

/* Avatar letter: first letter after the clan tag, so "{ J S R } G A N E S H"
 * gives "G" instead of "{". */
static void gc_initial(const char* name, char out[8]) {
    const char* p = strrchr(name, '}');
    p = p != NULL ? p + 1 : name;

    while (
        *p != '\0' &&
        (unsigned char)*p < 0x80 &&
        !isalnum((unsigned char)*p)
    ) {
        p++;
    }

    if (*p == '\0') {
        p = name;

        while (
            *p != '\0' &&
            (unsigned char)*p < 0x80 &&
            !isalnum((unsigned char)*p)
        ) {
            p++;
        }
    }

    if (*p == '\0') {
        out[0] = '?';
        out[1] = '\0';
        return;
    }

    unsigned char c = (unsigned char)*p;
    int n = 1;

    if (c >= 0xF0) n = 4;
    else if (c >= 0xE0) n = 3;
    else if (c >= 0xC0) n = 2;

    int i = 0;

    for (; i < n && p[i] != '\0' && i < 7; i++) {
        out[i] = p[i];
    }

    out[i] = '\0';

    if (n == 1) {
        out[0] = (char)toupper(c);
    }
}

static ImU32 gc_ping_color(int ping) {
    if (ping < 0) return GCT(140, 133, 170, 200);
    if (ping < 90) return IM_COL32(125, 255, 176, 255);
    if (ping < 180) return IM_COL32(255, 204, 77, 255);
    return IM_COL32(242, 77, 77, 255);
}

/* One entry of the shared location feed (score / ping / SOS / emoji). */
#define GC_MAX_LOCS 64

typedef struct {
    char name[32];
    char ip[64];
    int score;
    int ping;
    bool sos;
    int emoji;
} gc_loc;

static int gc_load_locs(gc_loc* out) {
    if (global_chat_net == NULL) {
        return 0;
    }

    int n = jsr_network_location_count(global_chat_net);
    int k = 0;

    for (int i = 0; i < n && k < GC_MAX_LOCS; i++) {
        gc_loc* l = &out[k];

        l->name[0] = '\0';
        l->ip[0] = '\0';
        l->score = 0;
        l->ping = -1;
        l->sos = false;
        l->emoji = 0;

        if (
            !jsr_network_get_location(
                global_chat_net, i,
                l->name, sizeof(l->name),
                l->ip, sizeof(l->ip),
                NULL, NULL, NULL, NULL, NULL, NULL,
                &l->score, &l->ping,
                &l->sos, &l->emoji
            )
        ) {
            continue;
        }

        if (l->name[0] == '\0') {
            continue;
        }

        k++;
    }

    return k;
}

static const gc_loc* gc_find_loc(const gc_loc* locs, int n, const char* name) {
    for (int i = 0; i < n; i++) {
        if (strcmp(locs[i].name, name) == 0) {
            return &locs[i];
        }
    }

    return NULL;
}

/* How many OTHER teammates currently have SOS on. */
static int gc_others_sos_count(const char* own_name) {
    gc_loc locs[GC_MAX_LOCS];
    int n = gc_load_locs(locs);
    int count = 0;

    for (int i = 0; i < n; i++) {
        if (!locs[i].sos) {
            continue;
        }

        if (own_name != NULL && strcmp(own_name, locs[i].name) == 0) {
            continue;
        }

        count++;
    }

    return count;
}

/* Called ~4x/second. Plays the SOS alert beep once for each teammate
 * whose SOS has just turned on (not repeatedly while it stays on). */
static void gc_sos_alert_tick(const char* own_name) {
    static char prev[GC_MAX_LOCS][32];
    static int prev_n = 0;

    gc_qm_ensure_loaded();

    gc_loc locs[GC_MAX_LOCS];
    int n = gc_load_locs(locs);

    char now[GC_MAX_LOCS][32];
    int now_n = 0;
    bool fresh = false;

    for (int i = 0; i < n; i++) {
        if (!locs[i].sos) {
            continue;
        }

        if (own_name != NULL && strcmp(own_name, locs[i].name) == 0) {
            continue;
        }

        snprintf(now[now_n], sizeof(now[now_n]), "%s", locs[i].name);
        now_n++;

        bool was_on = false;

        for (int j = 0; j < prev_n; j++) {
            if (strcmp(prev[j], locs[i].name) == 0) {
                was_on = true;
                break;
            }
        }

        if (!was_on) {
            fresh = true;
        }
    }

    memcpy(prev, now, sizeof(prev));
    prev_n = now_n;

    if (fresh && gc_sos_sound) {
        gc_play_sos_beep(0);
    }
}

/* Small round-cornered count badge on the top-right of a rail button. */
static void gc_badge(
    ImDrawList* dl, ImVec2 bmn, float btn, float u,
    const char* txt, ImU32 col
) {
    float bw = fmaxf(gc_text_w(txt) + u * 0.5f, u * 1.1f);
    ImVec2 bc = gc_v2(bmn.x + btn - bw * 0.35f, bmn.y + bw * 0.1f);

    ImDrawList_AddRectFilled(
        dl,
        gc_v2(bc.x - bw * 0.5f, bc.y - u * 0.55f),
        gc_v2(bc.x + bw * 0.5f, bc.y + u * 0.55f),
        col, u * 0.55f, 0
    );

    gc_text_center(
        dl,
        gc_v2(bc.x - bw * 0.5f, bc.y - u * 0.55f),
        gc_v2(bw, u * 1.1f),
        IM_COL32(255, 255, 255, 255),
        txt
    );
}

/* Right-aligned pill tag ("YOU", "SOS"); moves *right_x left past it. */
static void gc_tag(
    ImDrawList* dl, float* right_x, float y, float h,
    const char* label, ImU32 col, float u
) {
    float w = gc_text_w(label) + u * 0.9f;
    float x = *right_x - w;

    ImDrawList_AddRectFilled(
        dl, gc_v2(x, y), gc_v2(x + w, y + h), col, h * 0.5f, 0
    );

    gc_text_center(
        dl, gc_v2(x, y), gc_v2(w, h),
        IM_COL32(255, 255, 255, 255), label
    );

    *right_x = x - u * 0.4f;
}

/* Section title with a faint rule running to the right edge. */
static void gc_section(const char* title, float width, float u) {
    ImVec2 p;
    igGetCursorScreenPos(&p);

    float lh = igGetTextLineHeight();
    ImDrawList* dl = igGetWindowDrawList();

    ImDrawList_AddText_Vec2(
        dl, p, GCT(181, 156, 245, 255), title, NULL
    );

    float tw = gc_text_w(title);

    ImDrawList_AddLine(
        dl,
        gc_v2(p.x + tw + u * 0.6f, p.y + lh * 0.55f),
        gc_v2(p.x + width, p.y + lh * 0.55f),
        GCT(190, 160, 255, 40),
        1.0f
    );

    igDummy(gc_v2(width, lh + u * 0.35f));
}

/* Vector smiley for the emoji button (the mono font has no emoji). */
static void gc_icon_smiley(ImDrawList* dl, ImVec2 c, float s, ImU32 col) {
    float r = s * 0.5f;

    ImDrawList_AddCircle(dl, c, r, col, 24, 2.0f);

    ImDrawList_AddCircleFilled(
        dl, gc_v2(c.x - r * 0.35f, c.y - r * 0.25f), r * 0.11f, col, 8
    );
    ImDrawList_AddCircleFilled(
        dl, gc_v2(c.x + r * 0.35f, c.y - r * 0.25f), r * 0.11f, col, 8
    );

    ImVec2 pts[9];

    for (int i = 0; i < 9; i++) {
        float a = 0.14f * 3.14159265f + (0.72f * 3.14159265f) * (float)i / 8.0f;

        pts[i] = gc_v2(
            c.x + cosf(a) * r * 0.55f,
            c.y + sinf(a) * r * 0.45f + r * 0.02f
        );
    }

    ImDrawList_AddPolyline(dl, pts, 9, col, ImDrawFlags_None, 2.0f);
}

/* Emoji picker open under the message list (Chat tab). */
static bool gc_emoji_picker_open = false;

/* SWITCH needs a second tap ("SURE?") within a few seconds. */
static char gc_switch_pending[32] = "";
static double gc_switch_until = 0.0;

/* Start playing on a teammate's server: from the title screen this is
 * exactly the Play button; mid-game it uses the death-screen "restart"
 * path (close the socket, then reconnect to the new address). */
static void gc_play_on_server(tenv* env, const char* ip) {
    if (env == NULL || env->usr == NULL || ip == NULL || ip[0] == '\0') {
        return;
    }

    tuser_data* usr = env->usr;
    user_settings* usrs = &usr->usrs;
    game_data* gdata = &usr->gdata;

    if (gdata->curr_screen == TITLE_SCREEN) {
        strncpy(usrs->ipv4, ip, MAX_IPV4_LEN);
        usrs->ipv4[MAX_IPV4_LEN] = '\0';

        user_settings_add_saved_name(usrs, usrs->nickname);
        usr->gdata.conn = CONNECTING;
        usr->gdata.curr_screen = PLAYING;
        glfwSetTime(0);
        screenshot_run_reset();
        server_connect(env);
    } else if (
        gdata->curr_screen == PLAYING &&
        gdata->connection != NULL
    ) {
        strncpy(usrs->ipv4, ip, MAX_IPV4_LEN);
        usrs->ipv4[MAX_IPV4_LEN] = '\0';

        gdata->connection->is_closing = true;
        gdata->restart_req = true;
    }
}

/* Flat toggle/action button with a centred label. `on` = green. */
static bool gc_pill_button(
    const char* id, ImVec2 p, ImVec2 sz, const char* label, bool on, float u
) {
    bool clicked = gc_button(
        id, p, sz,
        on ? IM_COL32(40, 160, 90, 255) : IM_COL32(255, 255, 255, 20),
        on ? IM_COL32(55, 190, 110, 255) : IM_COL32(255, 255, 255, 42),
        u * 0.6f,
        on ? 0 : GCT(190, 160, 255, 50)
    );

    gc_text_center(
        igGetWindowDrawList(), p, sz,
        IM_COL32(241, 236, 255, 255), label
    );

    return clicked;
}

/* Red "needs help" cards for every teammate whose SOS is active, each
 * with a LOCATE button (jumps to the Players tab, highlighting them).
 * Returns how many cards were drawn. */
static int gc_draw_sos_cards(float u, float width, const char* own_name) {
    if (global_chat_net == NULL) {
        return 0;
    }

    gc_loc locs[GC_MAX_LOCS];
    int count = gc_load_locs(locs);
    int shown = 0;
    float lh = igGetTextLineHeight();
    float card_h = lh * 2.5f + u * 0.2f;
    float pulse = 0.5f + 0.5f * sinf((float)igGetTime() * 5.0f);

    for (int i = 0; i < count; i++) {
        const gc_loc* l = &locs[i];

        if (!l->sos) {
            continue;
        }

        if (own_name != NULL && strcmp(own_name, l->name) == 0) {
            continue;
        }

        ImVec2 p;
        igGetCursorScreenPos(&p);

        ImDrawList* dl = igGetWindowDrawList();

        ImDrawList_AddRectFilled(
            dl, p, gc_add(p, width, card_h),
            IM_COL32(224, 56, 44, (int)(36.0f + pulse * 40.0f)),
            u * 0.7f, 0
        );
        ImDrawList_AddRect(
            dl, p, gc_add(p, width, card_h),
            IM_COL32(255, 90, 74, (int)(110.0f + pulse * 90.0f)),
            u * 0.7f, 0, 1.2f
        );

        ImVec2 icon_c = gc_v2(p.x + u * 1.2f, p.y + card_h * 0.5f);
        gc_icon_sos(
            dl, icon_c, lh * 1.05f,
            IM_COL32(255, 90, 74, 255),
            IM_COL32(60, 20, 20, 255)
        );

        float bw = gc_text_w("LOCATE") + u * 1.2f;
        float bh = card_h * 0.56f;
        ImVec2 bmn = gc_v2(
            p.x + width - bw - u * 0.6f,
            p.y + (card_h - bh) * 0.5f
        );

        float tx = p.x + u * 2.3f;
        float max_w = bmn.x - u * 0.5f - tx;

        char nm[48];
        gc_clip_text(nm, sizeof(nm), l->name, max_w);

        ImDrawList_AddText_Vec2(
            dl, gc_v2(tx, p.y + card_h * 0.5f - lh * 1.05f),
            IM_COL32(255, 236, 232, 255), nm, NULL
        );

        char sub[48];

        if (l->ping >= 0) {
            snprintf(sub, sizeof(sub), "needs help  -  %d ms", l->ping);
        } else {
            snprintf(sub, sizeof(sub), "needs help");
        }

        char sub_c[48];
        gc_clip_text(sub_c, sizeof(sub_c), sub, max_w);

        ImDrawList_AddText_Vec2(
            dl, gc_v2(tx, p.y + card_h * 0.5f + lh * 0.1f),
            IM_COL32(255, 168, 158, 230), sub_c, NULL
        );

        char btn_id[24];
        snprintf(btn_id, sizeof(btn_id), "##gc_loc%d", i);

        if (
            gc_button(
                btn_id, bmn, gc_v2(bw, bh),
                IM_COL32(224, 56, 44, 255),
                IM_COL32(245, 85, 70, 255),
                u * 0.45f, 0
            )
        ) {
            strncpy(gc_locate_name, l->name, sizeof(gc_locate_name) - 1);
            gc_locate_name[sizeof(gc_locate_name) - 1] = '\0';
            gc_tab = GC_TAB_PLAYERS;
        }

        gc_text_center(
            dl, bmn, gc_v2(bw, bh),
            IM_COL32(255, 255, 255, 255), "LOCATE"
        );

        igSetCursorScreenPos(p);
        igDummy(gc_v2(width, card_h + u * 0.4f));

        shown++;
    }

    return shown;
}

typedef struct {
    char name[32];
    char owner[32];
    char ip[64];
    int score;
    int ping;
    int emoji;
    bool sos;
    bool you;
    bool has_loc;
} gc_player_row;

/* You first, then anyone with SOS on, then highest score, then name. */
static int gc_player_cmp(const void* a, const void* b) {
    const gc_player_row* x = (const gc_player_row*)a;
    const gc_player_row* y = (const gc_player_row*)b;

    if (x->you != y->you) return x->you ? -1 : 1;
    if (x->sos != y->sos) return x->sos ? -1 : 1;
    if (x->score != y->score) return (y->score > x->score) - (y->score < x->score);

    return strcmp(x->name, y->name);
}

/* Roster list (Players tab): avatar, owner + name + emoji, score / server,
 * ping, YOU / SOS tags. Tap a row to highlight it. */
/* Players tab footer: the last notices (system, joined, left), newest
 * first. */
static void gc_draw_activity(float u, float width) {
    igDummy(gc_v2(1.0f, u * 0.5f));
    gc_section("Activity", width, u);

    if (gc_event_count <= 0) {
        igTextDisabled("Nothing yet.");
        return;
    }

    ImDrawList* dl = igGetWindowDrawList();
    float lh = igGetTextLineHeight();
    ImU32 dim = GCT(150, 142, 185, 210);
    ImU32 dimmer = GCT(120, 112, 155, 200);

    for (int i = gc_event_count - 1; i >= 0; i--) {
        const gc_event* ev = &gc_events[i];
        ImVec2 p;
        igGetCursorScreenPos(&p);

        ImU32 dot =
            ev->kind == GC_EV_JOIN ? IM_COL32(125, 255, 176, 255) :
            ev->kind == GC_EV_LEAVE ? IM_COL32(242, 77, 77, 255) :
            ev->kind == GC_EV_RECONNECT ? IM_COL32(255, 204, 77, 255) :
                                          IM_COL32(120, 210, 255, 255);

        float tw = gc_text_w(ev->time_str);
        float max_w = width - u * 1.4f - tw - u * 0.8f;
        char tt[96];
        gc_clip_text(tt, sizeof(tt), ev->text, max_w);

        ImDrawList_AddCircleFilled(
            dl, gc_v2(p.x + u * 0.5f, p.y + lh * 0.5f), u * 0.22f, dot, 10
        );
        ImDrawList_AddText_Vec2(dl, gc_v2(p.x + u * 1.2f, p.y), dim, tt, NULL);
        ImDrawList_AddText_Vec2(
            dl, gc_v2(p.x + width - tw, p.y), dimmer, ev->time_str, NULL
        );

        igDummy(gc_v2(width, lh + u * 0.3f));
    }
}

/* The rest of this file is in global_chat_part2.inc (split only so each
 * file stays small; it is one translation unit). */
#include "global_chat_part2.inc"
