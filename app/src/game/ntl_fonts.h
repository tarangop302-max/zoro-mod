#ifndef NTL_FONTS_H
#define NTL_FONTS_H

/* Fonts selectable for the NTL team chat box and players box.
 * 0 and 1 reuse fonts the app already loads (regular / mono); the rest are
 * bundled in app/res/fonts/ntl_<file>_{regular,bold}.ttf and loaded once at
 * start-up (Dear ImGui 1.92 renders any font at any size, so one ImFont per
 * family is enough). */
#define NTL_FONT_COUNT 7

typedef struct {
  const char *label;  /* shown in the picker                      */
  const char *file;   /* ntl_<file>_regular.ttf, NULL = built-in  */
} ntl_font_def;

static const ntl_font_def ntl_font_defs[NTL_FONT_COUNT] = {
    {"Classic", NULL},          /* existing UI font      */
    {"Mono", NULL},             /* existing mono font    */
    {"Inter", "inter"},         /* clean, modern         */
    {"Poppins", "poppins"},     /* geometric             */
    {"Nunito", "nunito"},       /* soft, rounded         */
    {"Rajdhani", "rajdhani"},   /* narrow, techy         */
    {"Chakra", "chakrapetch"},  /* gamer / sci-fi        */
};

#define NTL_FONT_DEFAULT 2 /* Inter */

#endif
