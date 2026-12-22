#ifndef USER_H
#define USER_H

#include "imgui_setup.h"
#include "rendering/renderer.h"

#define CIMGUI_DEFINE_ENUMS_AND_STRUCTS
#include "cimgui/cimgui.h"
#include "cimgui/cimgui_impl.h"
#include "constants.h"

#include "game/game_data.h"
#include "game/user_settings.h"
#include "game/ntl_fonts.h"

// JSR Team Chat
#include "thermite/tchat.h"

TDEF_USER_DATA({
  renderer* r;

  struct {
    ImFont* mono_font[NUM_FONT_SIZES];
    ImFont* regular_font[NUM_FONT_SIZES];
    ImFont* mono_font_bold[NUM_FONT_SIZES];
    ImFont* regular_font_bold[NUM_FONT_SIZES];
    /* NTL team chat fonts (see game/ntl_fonts.h). Entries 0/1 are filled
       from regular/mono; the rest are loaded at start-up. */
    ImFont* ntl_font[NTL_FONT_COUNT];
    ImFont* ntl_font_bold[NTL_FONT_COUNT];
  } imgui_data;

  struct {
    VkDescriptorSet* scene;
  } viewport_widget;

  // Game data
  game_data gdata;

  // User settings
  user_settings usrs;

  // JSR Team Chat system
  tchat_system* tchat;
});

#endif