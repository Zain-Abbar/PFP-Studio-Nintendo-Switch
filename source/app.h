// PFP Studio - shared declarations
#pragma once
#include <stdint.h>
#include <stdbool.h>
#include <stddef.h>

#define APP_VERSION_TEXT "1.5.0"      // keep in step with the Makefile
#define APP_AUTHOR_TEXT "Zain-Abbar"
#define APP_REPO "Zain-Abbar/PFP-Studio-Nintendo-Switch"

#define SCREEN_W 1280
#define SCREEN_H 720
#define ICON_SIZE 256            // size of a Switch profile picture
#define ICON_MAX_BYTES 0x20000   // stay at or below 128 KB
#define MAX_USERS 8
#define MAX_FILES 2000
#define PICTURE_DIR "/avatars"
#define BACKUP_DIR  "/avatars/backup"
#define PRESET_DIR  "/avatars/presets"

typedef struct { int w, h; uint8_t *px; } Image;   // RGBA, 4 bytes per pixel

// ---- picture.c -------------------------------------------------------------
bool image_load_file(const char *path, Image *out, const char **err);
bool image_load_mem(const uint8_t *data, size_t len, Image *out);
const char *image_type(const uint8_t *data, size_t len);   // file extension, or NULL if unusable
void image_free(Image *im);
bool image_rotate90(Image *im);
typedef struct { float cx, cy, side; } Crop;       // centre and side, in source pixels
#define BLUR 24
#define BACKS 9
typedef struct { int which; uint8_t blur[BLUR * BLUR][3]; } Backdrop;   // which: 0 is blurred, others are colours
extern const uint32_t back_colors[BACKS];
void backdrop_make(const Image *im, Backdrop *b);
void crop_reset(const Image *im, Crop *c);
void crop_clamp(const Image *im, Crop *c);
void crop_render(const Image *im, const Crop *c, const Backdrop *back, uint8_t *out, int size, int samples);
bool icon_is_ready(const uint8_t *jpg, size_t len);         // already a 256x256 baseline JPEG?
uint8_t *icon_encode(const uint8_t *rgba256, size_t *len);  // baseline JPEG, malloc'd

// ---- style.c ---------------------------------------------------------------
typedef struct {
    int filter, strength, bright, contrast;        // strength 1..10, the others -5..5
    int border, color, size;                       // indexes into the lists below
    char text[100];
    int tcolor, tsize;                             // tsize and esize 0..9
    float tx, ty;                                  // centres, in icon pixels
    int emoji, esize;                              // emoji 0 is none
    float ex, ey;
} Style;
typedef struct { const char *name; uint32_t rgb; } StyleColor;
#define EMOJIS 48
extern const char *const style_filters[], *const style_borders[], *const style_sizes[];
extern const StyleColor style_colors[];
extern const int style_count[4];                              // filters, borders, colours, sizes
void style_apply(const uint8_t *in, uint8_t *out, const Style *s);   // filter and border, 256x256 RGBA

// ---- gfx.c -----------------------------------------------------------------
#define RGB(h) (0xFF000000u | ((h) & 0xFF) << 16 | ((h) & 0xFF00) | ((h) >> 16 & 0xFF))
extern uint32_t g_canvas[SCREEN_W * SCREEN_H];
extern bool g_rtl;               // mirror the whole layout for right-to-left languages
void gfx_init(void);
void gfx_exit(void);
void gfx_target(uint32_t *px, int w, int h);      // NULL goes back to the screen
int  gfx_flip(int x, int w);                      // where a block of width w really lands
void blend(int x, int y, uint32_t c, int a);
int  cover(int x, int y, int w, int h, float r);
void rrect(int x, int y, int w, int h, float r, uint32_t c, int alpha);
void arrow(int x, int cy, int size, uint32_t c);  // points left if size < 0, else right
void picture(int x, int y, int size, const uint8_t *rgba, float r);
float text_w(const char *s, int size);
float text(float x, int y, int size, uint32_t c, int maxw, const char *s);
void text_mid(int cx, int y, int size, uint32_t c, int maxw, const char *s);
void emoji(int which, float cx, float cy, float size);        // which is 1..EMOJIS

// ---- lang.c ----------------------------------------------------------------
#define LANGS 5
extern int g_lang;
extern const char *const lang_code[LANGS], *const lang_name[LANGS];
const char *tr(const char *english);

// ---- net.c -----------------------------------------------------------------
bool net_open(char *url, size_t n);
void net_close(void);
int  net_poll(char *newest, size_t n);            // number of pictures received so far

// ---- platform (main.c on Switch, a test file on a PC) ----------------------
typedef struct { uint64_t id[2]; char name[33]; } User;
int      plat_list_users(User *out, int max, char *err, size_t errlen);
uint8_t *plat_get_icon(const User *u, size_t *len);                 // malloc'd JPEG
bool     plat_set_icon(const User *u, const uint8_t *jpg, size_t len, char *err, size_t errlen);
int      plat_fonts(const uint8_t **fonts, int max);                // TTF data
bool     plat_ask_text(const char *header, const char *initial, char *out, size_t n);   // false if cancelled
const char *plat_language(void);                                    // console language, such as "es"
const char *plat_root(void);                                        // "sdmc:" or a test folder
uint64_t plat_ms(void);
void     plat_random(void *out, size_t n);
bool     plat_async(void (*fn)(void));                              // run in the background, one at a time
bool     plat_async_busy(void);
bool     plat_net_start(char *ip, size_t n);
void     plat_net_stop(void);
bool     plat_https_get(const char *host, const char *path, char *out, size_t n);       // body only

// ---- ui.c ------------------------------------------------------------------
enum {
    BTN_A = 1<<0, BTN_B = 1<<1, BTN_X = 1<<2, BTN_Y = 1<<3, BTN_PLUS = 1<<4,
    BTN_UP = 1<<5, BTN_DOWN = 1<<6, BTN_LEFT = 1<<7, BTN_RIGHT = 1<<8,
    BTN_L = 1<<9, BTN_R = 1<<10, BTN_MINUS = 1<<11,
};
typedef struct {
    uint32_t down, repeat;    // newly pressed / pressed or auto-repeating
    float lx, ly, ry;         // sticks, -1..1, up is positive
    float zoom;               // ZR minus ZL
    int touches;              // fingers on the screen, up to 2
    float x[2], y[2];
} Input;
void ui_init(void);
bool ui_frame(const Input *in, bool *redrawn);   // returns false to quit
void ui_exit(void);
