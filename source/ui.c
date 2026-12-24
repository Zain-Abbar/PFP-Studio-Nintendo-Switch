// Screens and drawing. Everything is painted into g_canvas in software.
#include "app.h"
#include <dirent.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <sys/stat.h>
#include <time.h>
#define STB_TRUETYPE_IMPLEMENTATION
#define STBTT_STATIC
#pragma GCC diagnostic push
#pragma GCC diagnostic ignored "-Wunused-function"
#include "stb_truetype.h"
#pragma GCC diagnostic pop

uint32_t g_canvas[SCREEN_W * SCREEN_H];

#define RGB(h) (0xFF000000u | ((h) & 0xFF) << 16 | ((h) & 0xFF00) | ((h) >> 16 & 0xFF))
#define C_BG    RGB(0x14181f)
#define C_PANEL RGB(0x1e242e)
#define C_LINE  RGB(0x323b49)
#define C_TEXT  RGB(0xf1f4f8)
#define C_DIM   RGB(0x9aa6b6)
#define C_ACC   RGB(0x37d3b2)
#define C_INK   RGB(0x08231d)
#define C_BAD   RGB(0xff8a7a)

// ---- drawing ---------------------------------------------------------------
static inline void blend(int x, int y, uint32_t c, int a)
{
    if (a <= 0 || (unsigned)x >= SCREEN_W || (unsigned)y >= SCREEN_H) return;
    uint32_t *p = &g_canvas[y * SCREEN_W + x], d = *p;
    if (a >= 255) { *p = c; return; }
    uint32_t rb = ((c & 0xFF00FF) * a + (d & 0xFF00FF) * (255 - a)) >> 8 & 0xFF00FF;
    uint32_t g = ((c & 0xFF00) * a + (d & 0xFF00) * (255 - a)) >> 8 & 0xFF00;
    *p = 0xFF000000u | rb | g;
}

// Coverage (0..255) of a pixel inside a rounded rectangle.
static int cover(int x, int y, int w, int h, float r)
{
    float dx = fabsf(x + .5f - w * .5f) - (w * .5f - r), dy = fabsf(y + .5f - h * .5f) - (h * .5f - r);
    if (dx <= 0 && dy <= 0) return 255;
    float d = (dx > 0 && dy > 0 ? sqrtf(dx * dx + dy * dy) : dx > dy ? dx : dy) - r;
    return d <= -.5f ? 255 : d >= .5f ? 0 : (int)((.5f - d) * 255);
}
static void rrect(int x, int y, int w, int h, float r, uint32_t c, int alpha)
{
    for (int j = 0; j < h; j++)
        for (int i = 0; i < w; i++) blend(x + i, y + j, c, cover(i, j, w, h, r) * alpha / 255);
}
static void picture(int x, int y, int size, const uint8_t *rgba, float r)
{
    for (int j = 0; j < size; j++)
        for (int i = 0; i < size; i++) {
            uint32_t c;
            memcpy(&c, rgba + ((size_t)j * size + i) * 4, 4);
            blend(x + i, y + j, c, cover(i, j, size, size, r));
        }
}

// ---- text ------------------------------------------------------------------
static stbtt_fontinfo s_font[6];
static int s_fonts;
typedef struct { uint32_t cp; int size, w, h, xo, yo; float adv; uint8_t *bmp; bool used; } Glyph;
#define GLYPHS 1024
static Glyph s_glyph[GLYPHS];

static uint32_t utf8(const char **s)
{
    const uint8_t *p = (const uint8_t *)*s;
    uint32_t c = *p++;
    int n = c >= 0xF0 ? 3 : c >= 0xE0 ? 2 : c >= 0xC0 ? 1 : 0;
    if (n) c &= 0x3F >> n;
    while (n-- && (*p & 0xC0) == 0x80) c = c << 6 | (*p++ & 0x3F);
    *s = (const char *)p;
    return c;
}
static Glyph *glyph(uint32_t cp, int size)
{
    uint32_t h = (cp * 31 + size) % GLYPHS;
    Glyph *g = &s_glyph[h];
    if (g->used && g->cp == cp && g->size == size) return g;
    if (g->bmp) stbtt_FreeBitmap(g->bmp, NULL);
    *g = (Glyph){ .cp = cp, .size = size, .used = true };
    if (!s_fonts) return g;
    int f = 0, idx = 0;
    for (int i = 0; i < s_fonts && !idx; i++) if ((idx = stbtt_FindGlyphIndex(&s_font[i], cp))) f = i;
    float sc = stbtt_ScaleForPixelHeight(&s_font[f], size);
    int adv, lsb;
    stbtt_GetGlyphHMetrics(&s_font[f], idx, &adv, &lsb);
    g->adv = adv * sc;
    g->bmp = stbtt_GetGlyphBitmap(&s_font[f], sc, sc, idx, &g->w, &g->h, &g->xo, &g->yo);
    return g;
}
static float text_w(const char *s, int size)
{
    float w = 0;
    while (*s) w += glyph(utf8(&s), size)->adv;
    return w;
}
// y is the baseline. Text wider than maxw (if > 0) ends in "...".
static float text(float x, int y, int size, uint32_t c, int maxw, const char *s)
{
    float end = maxw > 0 && text_w(s, size) > maxw ? x + maxw - text_w("...", size) : 1e9f;
    while (*s) {
        Glyph *g = glyph(utf8(&s), size);
        if (x + g->adv > end) { end = 1e9f; s = "..."; continue; }
        int gx = (int)(x + .5f) + g->xo;
        if (g->bmp)
            for (int j = 0; j < g->h; j++)
                for (int i = 0; i < g->w; i++) blend(gx + i, y + g->yo + j, c, g->bmp[j * g->w + i]);
        x += g->adv;
    }
    return x;
}
static void text_mid(int cx, int y, int size, uint32_t c, int maxw, const char *s)
{
    float w = text_w(s, size);
    if (maxw > 0 && w > maxw) w = maxw;
    text(cx - w / 2, y, size, c, maxw, s);
}

// ---- state -----------------------------------------------------------------
typedef enum { S_USERS, S_FILES, S_CROP, S_STYLE, S_CONFIRM, S_SAVING, S_DONE, S_DELETE, S_CREDITS } Screen;
typedef enum { T_PICTURES, T_PRESETS, T_BACKUPS, TABS } Tab;
typedef enum { E_UP, E_FOLDER, E_FILE } Kind;
typedef struct { char name[256]; Kind kind; } Entry;
#define PATH_LEN 768
#define ROWS 9
#define ROW_H 54

static Screen s_screen;
static bool s_dirty;
static User s_user[MAX_USERS];
static uint8_t *s_icon[MAX_USERS];         // 256x256 RGBA, or NULL
static int s_users, s_cur;
static Entry s_file[MAX_FILES];
static int s_files, s_sel, s_top;
static Tab s_tab;
static char s_dir[480] = PICTURE_DIR;      // folder open in the Pictures tab; "" is the top of the SD card
static uint8_t *s_raw;                     // a preset or backup to store unchanged
static size_t s_rawlen;
static Screen s_from;                      // where Back leads from the confirm screen
static char s_note[160];                   // short message shown until the next press
static Image s_img;
static Crop s_crop;
static uint8_t s_view[448 * 448 * 4], s_out[ICON_SIZE * ICON_SIZE * 4], s_small[240 * 240 * 4];
static uint8_t s_base[ICON_SIZE * ICON_SIZE * 4];   // the cropped picture before styling
static Style s_style;
static int s_row;                          // selected row on the Customize screen
static Screen s_style_from;                // where Back leads from there
static const char *s_img_err;
static char s_err[160], s_msg[160];
static bool s_ok;
static int s_wait;                         // frames left before the save starts

static void dir_path(char *out, size_t n, Tab t)
{
    static const char *const dirs[] = { PICTURE_DIR, PRESET_DIR, BACKUP_DIR };
    snprintf(out, n, "%s%s", plat_root(), dirs[t]);
}
static void user_tag(const User *u, char *out, size_t n)
{
    snprintf(out, n, "%016llx%016llx", (unsigned long long)u->id[1], (unsigned long long)u->id[0]);
}
static void load_icon(int i)
{
    free(s_icon[i]);
    s_icon[i] = NULL;
    size_t len = 0;
    uint8_t *jpg = plat_get_icon(&s_user[i], &len);
    Image im;
    if (jpg && image_load_mem(jpg, len, &im)) {
        if ((s_icon[i] = malloc(ICON_SIZE * ICON_SIZE * 4))) {
            Crop c;
            crop_reset(&im, &c);
            crop_render(&im, &c, s_icon[i], ICON_SIZE, 0);
        }
        image_free(&im);
    }
    free(jpg);
}
static int by_name(const void *a, const void *b)
{
    Kind x = ((const Entry *)a)->kind, y = ((const Entry *)b)->kind;
    if (x != y) return x < y ? -1 : 1;       // up, then folders, then pictures
    return strcasecmp(((const Entry *)a)->name, ((const Entry *)b)->name);
}
static int by_newest(const void *a, const void *b) { return -by_name(a, b); }

static void scan(void)
{
    char path[PATH_LEN], tag[40];
    DIR *d = NULL;
    if (s_tab == T_PICTURES) {
        snprintf(path, sizeof path, "%s%s", plat_root(), s_dir[0] ? s_dir : "/");
        // If the folder has gone, start again from the usual one.
        if (!(d = opendir(path))) snprintf(s_dir, sizeof s_dir, "%s", PICTURE_DIR);
    }
    if (!d) {
        dir_path(path, sizeof path, s_tab);
        d = opendir(path);
    }
    user_tag(&s_user[s_cur], tag, sizeof tag);
    s_files = s_sel = s_top = 0;
    if (s_tab == T_PICTURES && s_dir[0]) {
        strcpy(s_file[0].name, "Up one folder");
        s_file[s_files++].kind = E_UP;
    }
    if (!d) return;
    struct dirent *e;
    while (s_files < MAX_FILES && (e = readdir(d))) {
        const char *dot = strrchr(e->d_name, '.');
        if (e->d_name[0] == '.' || strlen(e->d_name) >= sizeof s_file[0].name) continue;
        if (e->d_type == DT_DIR) {
            // Presets and backups have their own tabs.
            if (s_tab != T_PICTURES || (!strcasecmp(s_dir, PICTURE_DIR)
                && (!strcasecmp(e->d_name, "presets") || !strcasecmp(e->d_name, "backup")))) continue;
            strcpy(s_file[s_files].name, e->d_name);
            s_file[s_files++].kind = E_FOLDER;
            continue;
        }
        if (!dot) continue;
        if (strcasecmp(dot, ".jpg") && strcasecmp(dot, ".jpeg") && strcasecmp(dot, ".png")
            && strcasecmp(dot, ".bmp") && strcasecmp(dot, ".gif")) continue;
        if (s_tab == T_BACKUPS && strncmp(e->d_name, tag, 32)) continue;   // only this user's backups
        strcpy(s_file[s_files].name, e->d_name);
        s_file[s_files++].kind = E_FILE;
    }
    closedir(d);
    qsort(s_file, s_files, sizeof *s_file, s_tab == T_BACKUPS ? by_newest : by_name);
}
static void selected_path(char *path, size_t n)
{
    char dir[64];
    dir_path(dir, sizeof dir, s_tab);
    if (s_tab == T_PICTURES) snprintf(path, n, "%s%s/%s", plat_root(), s_dir, s_file[s_sel].name);
    else snprintf(path, n, "%s/%s", dir, s_file[s_sel].name);
}
static void open_selected(void)
{
    char path[PATH_LEN];
    image_free(&s_img);
    s_img_err = NULL;
    if (!s_files || s_file[s_sel].kind != E_FILE) return;
    selected_path(path, sizeof path);
    if (image_load_file(path, &s_img, &s_img_err)) {
        crop_reset(&s_img, &s_crop);
        crop_render(&s_img, &s_crop, s_view, 448, 0);
    }
}

static void open_tab(Tab t) { s_tab = t; scan(); open_selected(); }

// Open the selected folder, or go up and land on the folder we just left.
static void change_folder(void)
{
    char from[256] = "";
    if (s_file[s_sel].kind == E_UP) {
        char *slash = strrchr(s_dir, '/');
        if (slash) { snprintf(from, sizeof from, "%s", slash + 1); *slash = 0; }
    } else {
        size_t n = strlen(s_dir);
        if (n + strlen(s_file[s_sel].name) + 2 > sizeof s_dir) return;
        snprintf(s_dir + n, sizeof s_dir - n, "/%s", s_file[s_sel].name);
    }
    scan();
    for (int i = 0; from[0] && i < s_files; i++)
        if (s_file[i].kind == E_FOLDER && !strcmp(s_file[i].name, from)) s_sel = i;
    s_top = s_sel >= ROWS ? s_sel - ROWS + 1 : 0;
    open_selected();
}

static bool write_file(const char *path, const uint8_t *data, size_t len)
{
    FILE *f = fopen(path, "wb");
    if (!f) return false;
    bool ok = fwrite(data, 1, len, f) == len;
    if (fclose(f)) ok = false;
    if (!ok) remove(path);
    return ok;
}
// Presets and backups are normally in the console's own format already, so they
// skip cropping and get stored exactly as they are.
static bool load_raw(void)
{
    char path[PATH_LEN];
    selected_path(path, sizeof path);
    free(s_raw);
    s_raw = NULL;
    FILE *f = fopen(path, "rb");
    if (!f) return false;
    uint8_t *b = malloc(ICON_MAX_BYTES + 1);
    size_t n = b ? fread(b, 1, ICON_MAX_BYTES + 1, f) : 0;
    fclose(f);
    if (!b || !icon_is_ready(b, n)) { free(b); return false; }
    s_raw = b;
    s_rawlen = n;
    return true;
}
static void style_reset(void) { s_style = (Style){ .size = 1 }; s_row = 0; }
static void render_base(void)
{
    crop_clamp(&s_img, &s_crop);
    crop_render(&s_img, &s_crop, s_base, ICON_SIZE, 0);
    style_apply(s_base, s_out, &s_style);
}
static void to_style(Screen from) { s_style_from = from; s_screen = S_STYLE; }
// Presets and backups go straight here, unstyled.
static void to_confirm(Screen from)
{
    style_reset();
    render_base();
    s_from = from;
    s_screen = S_CONFIRM;
}
static void save_preset(const uint8_t *jpg, size_t len)
{
    char dir[64], path[400], name[160], suggest[24];
    struct stat st;
    dir_path(dir, sizeof dir, T_PRESETS);
    for (int n = 1; n < 1000; n++) {
        snprintf(suggest, sizeof suggest, "Preset %d", n);
        snprintf(path, sizeof path, "%s/%s.jpg", dir, suggest);
        if (stat(path, &st)) break;
    }
    if (!plat_ask_name(suggest, name, sizeof name)) return;
    for (char *c = name; *c; c++)                      // characters SD cards can't store
        if ((uint8_t)*c < 32 || strchr("\\/:*?\"<>|", *c)) *c = '-';
    size_t e = strlen(name);
    while (e && (name[e - 1] == ' ' || name[e - 1] == '.')) name[--e] = 0;
    const char *use = name + strspn(name, " .");
    if (!*use) use = suggest;
    snprintf(path, sizeof path, "%s/%s.jpg", dir, use);
    for (int n = 2; n < 1000 && stat(path, &st) == 0; n++)   // never replace another preset
        snprintf(path, sizeof path, "%s/%s (%d).jpg", dir, use, n);
    if (write_file(path, jpg, len)) snprintf(s_note, sizeof s_note, "Saved to your presets.");
    else snprintf(s_note, sizeof s_note, "Couldn't save the preset. Is the SD card full?");
}

// Copy the current picture to the SD card. Every save has to get past this first.
static char s_backup[200];
static bool backup_current(void)
{
    char *path = s_backup;
    char dir[64], tag[40], when[32] = "00000000-000000";
    size_t len = 0;
    uint8_t *jpg = plat_get_icon(&s_user[s_cur], &len);
    if (!jpg) { snprintf(s_msg, sizeof s_msg, "Couldn't read the current picture to back it up."); return false; }
    dir_path(dir, sizeof dir, T_BACKUPS);
    user_tag(&s_user[s_cur], tag, sizeof tag);
    time_t t = time(NULL);
    struct tm *tm = localtime(&t);
    if (tm) strftime(when, sizeof when, "%Y%m%d-%H%M%S", tm);
    struct stat st;
    snprintf(path, sizeof s_backup, "%s/%s_%s.jpg", dir, tag, when);
    for (int n = 2; n < 1000 && stat(path, &st) == 0; n++)
        snprintf(path, sizeof s_backup, "%s/%s_%s_%03d.jpg", dir, tag, when, n);
    bool ok = write_file(path, jpg, len);
    free(jpg);
    if (!ok) snprintf(s_msg, sizeof s_msg, "Couldn't write a backup. Is the SD card full?");
    return ok;
}
static void save(void)
{
    s_ok = false;
    s_screen = S_DONE;
    size_t len = s_rawlen;
    uint8_t *jpg = s_raw ? s_raw : icon_encode(s_out, &len);
    s_raw = NULL;
    if (!jpg) { snprintf(s_msg, sizeof s_msg, "Couldn't prepare the picture."); return; }
    if (backup_current()) {
        s_ok = plat_set_icon(&s_user[s_cur], jpg, len, s_msg, sizeof s_msg);
        if (s_ok) load_icon(s_cur);
        else remove(s_backup);   // nothing changed, so there is nothing to undo
    }
    free(jpg);
}

// ---- screens ---------------------------------------------------------------
static void footer(const char *const *h)   // pairs of button, label
{
    rrect(48, 648, SCREEN_W - 96, 1, 0, C_LINE, 255);
    float x = SCREEN_W - 56;
    int n = 0;
    while (h[n * 2]) n++;
    for (int i = n - 1; i >= 0; i--) {
        const char *b = h[i * 2], *l = h[i * 2 + 1];
        float lw = text_w(l, 24), bw = text_w(b, 20) + 20;
        if (bw < 32) bw = 32;
        x -= lw;
        text(x, 692, 24, C_TEXT, 0, l);
        x -= bw + 10;
        rrect(x, 668, bw, 32, 16, C_TEXT, 255);
        text_mid(x + bw / 2, 691, 20, C_BG, 0, b);
        x -= 32;
    }
}
static void title(const char *t, const char *sub)
{
    text(56, 72, 38, C_TEXT, 1160, t);
    if (sub) text(56, 108, 24, C_DIM, 1160, sub);
}
static void avatar(int i, int x, int y, int size)
{
    static uint8_t tmp[ICON_SIZE * ICON_SIZE * 4];
    if (!s_icon[i]) { rrect(x, y, size, size, size / 2, C_LINE, 255); return; }
    Image im = { ICON_SIZE, ICON_SIZE, s_icon[i] };
    Crop c;
    crop_reset(&im, &c);
    crop_render(&im, &c, tmp, size, 0);
    picture(x, y, size, tmp, size / 2);
}
static void draw_users(void)
{
    title("Whose picture do you want to change?", NULL);
    if (s_users <= 0) {
        text(56, 200, 26, C_BAD, 1160, s_err[0] ? s_err : "No users were found on this console.");
        footer((const char *[]){ "+", "Exit", NULL });
        return;
    }
    int per = s_users > 4 ? 4 : s_users, rows = (s_users + 3) / 4;
    int size = rows > 1 ? 160 : 208, cw = 280, ch = size + 88;
    int y0 = 140 + (490 - rows * ch) / 2;
    for (int i = 0; i < s_users; i++) {
        int row = i / 4, col = i % 4, in_row = row == rows - 1 ? s_users - row * 4 : per;
        int cx = SCREEN_W / 2 + (2 * col - in_row + 1) * cw / 2, y = y0 + row * ch;
        if (i == s_cur) {
            rrect(cx - size / 2 - 9, y - 9, size + 18, size + 18, size / 2 + 9, C_ACC, 255);
            rrect(cx - size / 2 - 4, y - 4, size + 8, size + 8, size / 2 + 4, C_BG, 255);
        }
        avatar(i, cx - size / 2, y, size);
        text_mid(cx, y + size + 46, 28, i == s_cur ? C_TEXT : C_DIM, cw - 24, s_user[i].name);
    }
    text(56, 624, 22, C_ACC, 1160, s_note);
    footer((const char *[]){ "+", "Exit", "-", "Credits", "Y", "Keep current as preset", "X", "Undo last change", "A", "Choose", NULL });
}
static void row_label(const Entry *e, char *out, size_t n)
{
    int y, mo, d, h, mi, s;
    if (s_tab == T_BACKUPS && strlen(e->name) > 48 && sscanf(e->name + 33, "%4d%2d%2d-%2d%2d%2d", &y, &mo, &d, &h, &mi, &s) == 6)
        snprintf(out, n, "%04d-%02d-%02d at %02d:%02d:%02d", y, mo, d, h, mi, s);
    else {
        snprintf(out, n, "%s", e->name);
        char *dot = strrchr(out, '.');
        if (s_tab == T_PRESETS && dot) *dot = 0;
    }
}
static void draw_files(void)
{
    static const char *const tabs[] = { "Pictures", "Presets", "Backups" };
    static const char *const none[] = { "There are no pictures in this folder.", "You haven't saved any presets yet.", "There are no backups for this user yet." };
    static const char *const help[] = {
        "The app can open JPG, PNG, BMP and GIF files from any folder on your SD card.",
        "Crop a picture and press Y before saving it, or press Y on the user screen to keep the current one.",
        "The app makes one each time you change the picture." };
    char sub[128];
    snprintf(sub, sizeof sub, "Choose a picture for %s", s_user[s_cur].name);
    text(56, 64, 32, C_TEXT, 1160, sub);
    float tx = 56;
    text_mid(tx + 18, 116, 20, C_DIM, 0, "L"); tx += 46;
    for (int i = 0; i < TABS; i++) {
        float w = text_w(tabs[i], 24) + 36;
        if (i == (int)s_tab) rrect(tx, 90, w, 38, 19, C_LINE, 255);
        text(tx + 18, 117, 24, i == (int)s_tab ? C_TEXT : C_DIM, 0, tabs[i]);
        tx += w + 6;
    }
    text_mid(tx + 18, 116, 20, C_DIM, 0, "R");
    if (s_tab == T_PICTURES) {
        char full[520];
        snprintf(full, sizeof full, "SD card%s", s_dir);
        const char *p = full;                          // too long: drop folders from the front
        while (text_w(p, 22) > 1216 - tx - 100 && strchr(p + 1, '/')) p = strchr(p + 1, '/');
        float x = tx + 60;
        if (p != full) x = text(x, 116, 22, C_DIM, 0, "...");
        text(x, 116, 22, C_DIM, 1216 - x, p);
    }
    if (!s_files || (s_files == 1 && s_file[0].kind == E_UP)) {
        text(56, 230, 28, C_TEXT, 1160, none[s_tab]);
        text(56, 272, 24, C_DIM, 1160, help[s_tab]);
    }
    for (int i = 0; i < ROWS && s_top + i < s_files; i++) {
        int k = s_top + i, y = 142 + i * ROW_H;
        char label[256];
        row_label(&s_file[k], label, sizeof label);
        if (k == s_sel) rrect(48, y, 640, ROW_H - 4, 10, C_ACC, 255);
        uint32_t ink = k == s_sel ? C_INK : C_TEXT;
        if (s_file[k].kind == E_FILE) text(68, y + 34, 25, ink, 600, label);
        else {
            if (s_file[k].kind == E_FOLDER) {
                rrect(68, y + 14, 14, 10, 3, k == s_sel ? C_INK : C_ACC, 255);
                rrect(68, y + 18, 28, 19, 3, k == s_sel ? C_INK : C_ACC, 255);
            } else for (int j = 0; j < 11; j++) rrect(82 - j, y + 15 + j, 2 * j + 1, 1, 0, ink, 255), rrect(79, y + 25, 7, 11, 0, ink, 255);
            text(110, y + 34, 25, ink, 558, label);
        }
    }
    if (s_files > ROWS) {
        int track = ROWS * ROW_H - 4, bar = track * ROWS / s_files;
        if (bar < 24) bar = 24;
        rrect(702, 142, 6, track, 3, C_PANEL, 255);
        rrect(702, 142 + (track - bar) * s_top / (s_files - ROWS), 6, bar, 3, C_DIM, 255);
    }
    if (s_files && s_file[s_sel].kind == E_FILE) {
        if (s_img.px) picture(768, 154, 448, s_view, 14);
        else {
            rrect(768, 154, 448, 448, 14, C_PANEL, 255);
            text_mid(992, 386, 22, C_BAD, 420, s_img_err ? s_img_err : "");
        }
    }
    if (s_tab == T_PICTURES) footer((const char *[]){ "Y", "Refresh", "B", "Back", "A", s_files && s_file[s_sel].kind != E_FILE ? "Open" : "Choose", NULL });
    else footer((const char *[]){ "-", "Delete", "B", "Back", "A", "Choose", NULL });
}
static void draw_crop(void)
{
    title("Position the picture", "The HOME Menu shows the circle. Player select shows the whole square.");
    picture(96, 154, 448, s_view, 14);
    for (int y = 0; y < 448; y++)
        for (int x = 0; x < 448; x++) {
            float dx = x - 223.5f, dy = y - 223.5f, d = sqrtf(dx * dx + dy * dy);
            if (d > 223 && cover(x, y, 448, 448, 14) == 255) blend(96 + x, 154 + y, C_BG, 150);
            if (d > 221 && d < 224) blend(96 + x, 154 + y, C_TEXT, 230);
        }
    text(640, 186, 24, C_DIM, 0, "Now");
    text(920, 186, 24, C_DIM, 0, "New");
    avatar(s_cur, 640, 210, 240);
    picture(920, 210, 240, s_small, 120);
    text(640, 520, 24, C_TEXT, 0, "Left stick or D-pad to move");
    text(640, 556, 24, C_TEXT, 0, "ZR and ZL, or right stick, to zoom");
    footer((const char *[]){ "X", "Reset", "Y", "Rotate", "B", "Back", "A", "Continue", NULL });
}
static void both_shapes(int xc, int xs, int y)
{
    picture(xc, y, ICON_SIZE, s_out, ICON_SIZE / 2);
    picture(xs, y, ICON_SIZE, s_out, 0);
    text_mid(xc + ICON_SIZE / 2, y + ICON_SIZE + 34, 22, C_DIM, 0, "HOME Menu");
    text_mid(xs + ICON_SIZE / 2, y + ICON_SIZE + 34, 22, C_DIM, 0, "Player select");
}
// The colour and size rows only matter for some borders.
static bool row_used(int row)
{
    return row < 2 || (s_style.border && (row == 3 || s_style.border != 4));
}
static void draw_style(void)
{
    static const char *const names[] = { "Filter", "Border", "Colour", "Size" };
    const char *val[] = { style_filters[s_style.filter], style_borders[s_style.border],
                          style_colors[s_style.color].name, style_sizes[s_style.size] };
    title("Customize", "Add a filter or a border, or just continue.");
    for (int i = 0; i < 4; i++) {
        int y = 190 + i * 84;
        bool on = i == s_row, used = row_used(i);
        uint32_t c = on ? C_INK : used ? C_TEXT : C_DIM;
        rrect(56, y, 520, 64, 12, on ? C_ACC : C_PANEL, 255);
        text(80, y + 41, 25, on ? C_INK : C_DIM, 0, names[i]);
        if (!used) { text_mid(410, y + 41, 25, c, 0, "-"); continue; }
        text_mid(272, y + 41, 25, c, 0, "<");
        text_mid(548, y + 41, 25, c, 0, ">");
        if (i == 2) {
            uint32_t v = style_colors[s_style.color].rgb;
            float w = text_w(val[i], 25) + 38;
            rrect(410 - w / 2, y + 19, 26, 26, 13, c, 255);
            rrect(412 - w / 2, y + 21, 22, 22, 11, RGB(v), 255);
            text(410 - w / 2 + 38, y + 41, 25, c, 0, val[i]);
        } else text_mid(410, y + 41, 25, c, 230, val[i]);
    }
    both_shapes(640, 944, 210);
    footer((const char *[]){ "X", "Reset", "B", "Back", "A", "Continue", NULL });
}
static void draw_confirm(void)
{
    char t[96];
    snprintf(t, sizeof t, "Use this picture for %s?", s_user[s_cur].name);
    text_mid(640, 90, 38, C_TEXT, 1160, t);
    both_shapes(352, 672, 136);
    text_mid(640, 484, 26, C_TEXT, 1160, "Your current picture is backed up to the SD card first.");
    text_mid(640, 520, 26, C_TEXT, 1160, "This may take a minute or two, and the console may freeze for a bit.");
    text_mid(640, 564, 22, C_DIM, 1160, "Nintendo can ban a console that goes online with a custom picture.");
    text_mid(640, 592, 22, C_DIM, 1160, "It's safer on an offline emuMMC.");
    text_mid(640, 630, 22, C_ACC, 1160, s_note);
    if (s_from != S_STYLE && s_tab == T_PRESETS) footer((const char *[]){ "X", "Customize", "B", "Back", "A", "Use picture", NULL });
    else if (s_from != S_STYLE) footer((const char *[]){ "X", "Customize", "Y", "Save as preset", "B", "Back", "A", "Use picture", NULL });
    else if (s_raw && s_tab == T_PRESETS) footer((const char *[]){ "B", "Back", "A", "Use picture", NULL });
    else footer((const char *[]){ "Y", "Save as preset", "B", "Back", "A", "Use picture", NULL });
}
static void draw_saving(void)
{
    text_mid(640, 120, 38, C_TEXT, 1160, "Changing your picture...");
    picture(512, 170, 256, s_out, 128);
    text_mid(640, 496, 26, C_TEXT, 1160, "This may take a minute or two, and the console may freeze for a bit.");
    text_mid(640, 536, 26, C_TEXT, 1160, "Please wait, and don't turn it off.");
}
static void draw_done(void)
{
    text_mid(640, 140, 38, s_ok ? C_TEXT : C_BAD, 1160, s_ok ? "Picture saved" : "The picture wasn't changed");
    if (s_ok) {
        avatar(s_cur, 512, 190, 256);
        text_mid(640, 520, 26, C_TEXT, 1160, "If the HOME Menu still shows the old one, restart the console.");
        text_mid(640, 560, 24, C_DIM, 1160, "To go back, choose Undo last change on the user screen.");
    } else text_mid(640, 320, 26, C_TEXT, 1160, s_msg);
    footer((const char *[]){ "+", "Exit", "A", "Back to users", NULL });
}

static void draw_delete(void)
{
    char label[256];
    row_label(&s_file[s_sel], label, sizeof label);
    text_mid(640, 120, 38, C_TEXT, 1160, s_tab == T_PRESETS ? "Delete this preset?" : "Delete this backup?");
    if (s_img.px) picture(416, 160, 448, s_view, 14);
    text_mid(640, 640, 24, C_DIM, 1160, label);
    footer((const char *[]){ "B", "Keep", "X", "Delete", NULL });
}

static void draw_credits(void)
{
    static const char *const rows[][2] = {
        { "Created by", APP_AUTHOR_TEXT },
        { "Built with", "Claude by Anthropic" },
        { "Switch library", "libnx by switchbrew and devkitPro" },
        { "Pictures and text", "stb libraries by Sean Barrett and contributors" },
        { "Account service research", "switchbrew.org and nso-icon-tool" },
    };
    title("PFP Studio " APP_VERSION_TEXT, "Custom profile pictures for Nintendo Switch");
    for (int i = 0; i < 5; i++) {
        text(56, 206 + i * 66, 26, C_DIM, 0, rows[i][0]);
        text(420, 206 + i * 66, 26, C_TEXT, 800, rows[i][1]);
    }
    text(56, 590, 22, C_DIM, 1160, "Unofficial homebrew. Not made or endorsed by Nintendo.");
    footer((const char *[]){ "B", "Back", NULL });
}

static void redraw(void)
{
    for (int i = 0; i < SCREEN_W * SCREEN_H; i++) g_canvas[i] = C_BG;
    switch (s_screen) {
        case S_USERS: draw_users(); break;
        case S_FILES: draw_files(); break;
        case S_CROP: draw_crop(); break;
        case S_STYLE: draw_style(); break;
        case S_CONFIRM: draw_confirm(); break;
        case S_SAVING: draw_saving(); break;
        case S_DONE: draw_done(); break;
        case S_DELETE: draw_delete(); break;
        case S_CREDITS: draw_credits(); break;
    }
}
static void crop_preview(int samples)
{
    crop_clamp(&s_img, &s_crop);
    crop_render(&s_img, &s_crop, s_view, 448, samples);
    crop_render(&s_img, &s_crop, s_small, 240, samples);
}

void ui_init(void)
{
    char path[64];
    const uint8_t *fonts[6];
    int n = plat_fonts(fonts, 6);
    for (int i = 0; i < n; i++)
        if (stbtt_InitFont(&s_font[s_fonts], fonts[i], stbtt_GetFontOffsetForIndex(fonts[i], 0))) s_fonts++;
    for (int t = 0; t < TABS; t++) { dir_path(path, sizeof path, t); mkdir(path, 0777); }
    s_users = plat_list_users(s_user, MAX_USERS, s_err, sizeof s_err);
    for (int i = 0; i < s_users; i++) load_icon(i);
    s_dirty = true;
}

bool ui_frame(const Input *in, bool *redrawn)
{
    static bool moving;
    uint32_t d = in->down, r = in->repeat;
    if ((d & BTN_PLUS) && s_screen != S_SAVING) return false;

    if (d && s_note[0]) { s_note[0] = 0; s_dirty = true; }

    switch (s_screen) {
    case S_CREDITS:
        if (d & (BTN_A | BTN_B | BTN_MINUS)) { s_screen = S_USERS; s_dirty = true; }
        break;
    case S_USERS: {
        if ((d & BTN_MINUS) && s_users > 0) { s_screen = S_CREDITS; s_dirty = true; break; }
        if (s_users <= 0) break;
        int c = s_cur;
        if (r & BTN_LEFT) c--;
        if (r & BTN_RIGHT) c++;
        if (r & BTN_UP) c -= 4;
        if (r & BTN_DOWN) c = c + 4 < s_users ? c + 4 : c / 4 < (s_users - 1) / 4 ? s_users - 1 : c;
        if (c >= 0 && c < s_users && c != s_cur) { s_cur = c; s_dirty = true; }
        if (d & BTN_A) { open_tab(T_PICTURES); s_screen = S_FILES; s_dirty = true; }
        else if (d & BTN_Y) {
            size_t len = 0;
            uint8_t *jpg = plat_get_icon(&s_user[s_cur], &len);
            if (jpg) save_preset(jpg, len);
            else snprintf(s_note, sizeof s_note, "Couldn't read this user's picture.");
            free(jpg);
            s_dirty = true;
        } else if (d & BTN_X) {
            open_tab(T_BACKUPS);                       // newest first, so entry 0 is the last picture
            if (s_img.px) { load_raw(); to_confirm(S_USERS); }
            else snprintf(s_note, sizeof s_note, s_files ? "The latest backup can't be read. Try an older one." : "Nothing to undo for this user yet.");
            s_dirty = true;
        }
        break;
    }
    case S_FILES: {
        int c = s_sel;
        if (r & BTN_UP) c--;
        if (r & BTN_DOWN) c++;
        if (r & BTN_LEFT) c -= ROWS;
        if (r & BTN_RIGHT) c += ROWS;
        if (c >= s_files) c = s_files - 1;
        if (c < 0) c = 0;
        if (c != s_sel) {
            s_sel = c;
            if (c < s_top) s_top = c;
            if (c >= s_top + ROWS) s_top = c - ROWS + 1;
            open_selected();
            s_dirty = true;
        }
        if (d & BTN_B) {
            image_free(&s_img);
            s_screen = S_USERS;
            s_dirty = true;
        } else if (d & (BTN_L | BTN_R)) { open_tab((s_tab + (d & BTN_R ? 1 : TABS - 1)) % TABS); s_dirty = true; }
        else if ((d & BTN_Y) && s_tab == T_PICTURES) { open_tab(s_tab); s_dirty = true; }
        else if ((d & BTN_MINUS) && s_tab != T_PICTURES && s_files) { s_screen = S_DELETE; s_dirty = true; }
        else if ((d & BTN_A) && s_files && s_file[s_sel].kind != E_FILE) { change_folder(); s_dirty = true; }
        else if ((d & BTN_A) && s_img.px && s_tab != T_PICTURES && load_raw()) { to_confirm(S_FILES); s_dirty = true; }
        else if ((d & BTN_A) && s_img.px) { style_reset(); crop_reset(&s_img, &s_crop); crop_preview(0); moving = false; s_screen = S_CROP; s_dirty = true; }
        break;
    }
    case S_CROP: {
        if (d & BTN_B) { crop_reset(&s_img, &s_crop); crop_render(&s_img, &s_crop, s_view, 448, 0); s_screen = S_FILES; s_dirty = true; break; }
        if (d & BTN_A) { render_base(); to_style(S_CROP); s_dirty = true; break; }
        Crop was = s_crop;
        bool turned = (d & BTN_Y) && image_rotate90(&s_img);
        if (turned || (d & BTN_X)) crop_reset(&s_img, &s_crop);
        // D-pad nudges. The stick also reports direction buttons, so ignore those while it's in use.
        if (in->lx == 0 && in->ly == 0 && in->ry == 0) {
            float n = s_crop.side / 100;
            if (r & BTN_LEFT) s_crop.cx -= n;
            if (r & BTN_RIGHT) s_crop.cx += n;
            if (r & BTN_UP) s_crop.cy -= n;
            if (r & BTN_DOWN) s_crop.cy += n;
        }
        s_crop.cx += in->lx * s_crop.side * .012f;
        s_crop.cy -= in->ly * s_crop.side * .012f;
        s_crop.side *= 1 - .015f * (in->zoom + in->ry);
        crop_clamp(&s_img, &s_crop);
        bool changed = turned || memcmp(&was, &s_crop, sizeof was);
        // Quick sampling while moving, then one clean pass once it stops.
        if (changed) { crop_preview(1); s_dirty = moving = true; }
        else if (moving) { crop_preview(0); moving = false; s_dirty = true; }
        break;
    }
    case S_STYLE: {
        if (d & BTN_B) { free(s_raw); s_raw = NULL; s_screen = s_style_from; s_dirty = true; break; }
        if (d & BTN_A) {
            // A styled preset or backup is a new picture. An unstyled one is still stored unchanged.
            if (s_style.filter || s_style.border) { free(s_raw); s_raw = NULL; }
            s_from = S_STYLE; s_screen = S_CONFIRM; s_dirty = true;
            break;
        }
        int step = !!(r & BTN_RIGHT) - !!(r & BTN_LEFT), move = !!(r & BTN_DOWN) - !!(r & BTN_UP);
        if (move) {
            do s_row = (s_row + move + 4) % 4; while (!row_used(s_row));
            s_dirty = true;
        } else if (step || (d & BTN_X)) {
            int *v[] = { &s_style.filter, &s_style.border, &s_style.color, &s_style.size };
            if (d & BTN_X) style_reset();
            else *v[s_row] = (*v[s_row] + step + style_count[s_row]) % style_count[s_row];
            style_apply(s_base, s_out, &s_style);
            s_dirty = true;
        }
        break;
    }
    case S_CONFIRM:
        if (d & BTN_B) {
            if (s_from != S_STYLE) { free(s_raw); s_raw = NULL; }
            s_screen = s_from; s_dirty = true;
        } else if ((d & BTN_X) && s_from != S_STYLE) { to_style(s_from); s_dirty = true; }
        else if ((d & BTN_Y) && !(s_raw && s_tab == T_PRESETS)) {
            size_t len = s_rawlen;
            uint8_t *jpg = s_raw ? s_raw : icon_encode(s_out, &len);
            if (jpg) save_preset(jpg, len);
            else snprintf(s_note, sizeof s_note, "Couldn't prepare the picture.");
            if (jpg != s_raw) free(jpg);
            s_dirty = true;
        }
        else if (d & BTN_A) { s_screen = S_SAVING; s_wait = 6; s_dirty = true; }
        break;
    case S_SAVING:
        // Saving blocks the app, so first give this screen time to reach the display.
        if (--s_wait <= 0) { save(); s_dirty = true; }
        break;
    case S_DELETE:
        if (d & BTN_X) {
            char path[PATH_LEN];
            selected_path(path, sizeof path);
            int keep = s_sel;
            if (remove(path)) snprintf(s_note, sizeof s_note, "Couldn't delete it.");
            scan();
            s_sel = keep < s_files ? keep : s_files ? s_files - 1 : 0;
            s_top = s_sel >= ROWS ? s_sel - ROWS + 1 : 0;
            open_selected();
            s_screen = S_FILES; s_dirty = true;
        } else if (d & BTN_B) { s_screen = S_FILES; s_dirty = true; }
        break;
    case S_DONE:
        if (d & (BTN_A | BTN_B)) { image_free(&s_img); s_screen = S_USERS; s_dirty = true; }
        break;
    }
    *redrawn = s_dirty;
    if (s_dirty) { redraw(); s_dirty = false; }
    return true;
}

void ui_exit(void)
{
    free(s_raw);
    image_free(&s_img);
    for (int i = 0; i < MAX_USERS; i++) free(s_icon[i]);
    for (int i = 0; i < GLYPHS; i++) if (s_glyph[i].bmp) stbtt_FreeBitmap(s_glyph[i].bmp, NULL);
}
