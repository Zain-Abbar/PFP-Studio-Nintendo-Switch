// PFP Studio - shared declarations
#pragma once
#include <stdint.h>
#include <stdbool.h>
#include <stddef.h>

#define APP_VERSION_TEXT "1.4.0"      // keep in step with the Makefile
#define APP_AUTHOR_TEXT "Zain-Abbar"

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
void image_free(Image *im);
bool image_rotate90(Image *im);
typedef struct { float cx, cy, side; } Crop;       // centre and side, in source pixels
void crop_reset(const Image *im, Crop *c);
void crop_clamp(const Image *im, Crop *c);
void crop_render(const Image *im, const Crop *c, uint8_t *out, int size, int samples);
bool icon_is_ready(const uint8_t *jpg, size_t len);   // already a 256x256 baseline JPEG?
uint8_t *icon_encode(const uint8_t *rgba256, size_t *len);  // baseline JPEG, malloc'd

// ---- style.c ---------------------------------------------------------------
typedef struct { int filter, border, color, size; } Style;    // indexes into the lists below
typedef struct { const char *name; uint32_t rgb; } StyleColor;
extern const char *const style_filters[], *const style_borders[], *const style_sizes[];
extern const StyleColor style_colors[];
extern const int style_count[4];                              // filters, borders, colours, sizes
void style_apply(const uint8_t *in, uint8_t *out, const Style *s);   // 256x256 RGBA

// ---- platform (main.c on Switch, tests/host.c on a PC) ---------------------
typedef struct { uint64_t id[2]; char name[33]; } User;
int      plat_list_users(User *out, int max, char *err, size_t errlen);
uint8_t *plat_get_icon(const User *u, size_t *len);                 // malloc'd JPEG
bool     plat_set_icon(const User *u, const uint8_t *jpg, size_t len, char *err, size_t errlen);
int      plat_fonts(const uint8_t **fonts, int max);                // TTF data
bool     plat_ask_name(const char *initial, char *out, size_t n);    // false if cancelled
const char *plat_root(void);                                        // "sdmc:" or a test folder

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
} Input;
extern uint32_t g_canvas[SCREEN_W * SCREEN_H];
void ui_init(void);
bool ui_frame(const Input *in, bool *redrawn);   // returns false to quit
void ui_exit(void);
