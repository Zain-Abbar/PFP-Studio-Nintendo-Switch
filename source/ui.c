// Screens and controls. Slow work (loading, saving, thumbnails) runs in the background.
#include "app.h"
#include "qrcodegen.h"
#include <dirent.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <sys/stat.h>
#include <time.h>
#include <unistd.h>

#define C_BG    RGB(0x14181f)
#define C_PANEL RGB(0x1e242e)
#define C_LINE  RGB(0x323b49)
#define C_TEXT  RGB(0xf1f4f8)
#define C_DIM   RGB(0x9aa6b6)
#define C_ACC   RGB(0x37d3b2)
#define C_INK   RGB(0x08231d)
#define C_BAD   RGB(0xff8a7a)

typedef enum { S_USERS, S_FILES, S_LOADING, S_CROP, S_STYLE, S_CONFIRM, S_SAVING, S_DONE, S_DELETE,
               S_MENU, S_CREDITS, S_UPDATE, S_PHONE } Screen;
typedef enum { T_PICTURES, T_PRESETS, T_BACKUPS, TABS } Tab;
typedef enum { E_UP, E_FOLDER, E_FILE } Kind;
typedef struct { char name[256]; Kind kind; } Entry;
#define PATH_LEN 768
#define GCOLS 7
#define GROWS 3
#define CELL_W 167
#define CELL_H 166
#define GRID_X 55
#define GRID_Y 142
#define THUMB 124

static Screen s_screen;
static bool s_dirty;
static unsigned s_tick;
static User s_user[MAX_USERS];
static uint8_t *s_icon[MAX_USERS];         // 256x256 RGBA, or NULL
static int s_users, s_cur;
static Entry s_file[MAX_FILES];
static int s_files, s_sel, s_top;          // s_top is the first visible row
static Tab s_tab;
static char s_dir[480] = PICTURE_DIR;      // folder open in the Pictures tab; "" is the top of the SD card
static uint8_t *s_raw;                     // a preset or backup to store unchanged
static size_t s_rawlen;
static Screen s_from, s_style_from;        // where Back leads from the confirm and Customize screens
static Image s_img;
static Crop s_crop;
static Backdrop s_back;
static uint8_t s_view[448 * 448 * 4], s_small[240 * 240 * 4];
static uint8_t s_base[ICON_SIZE * ICON_SIZE * 4];     // cropped
static uint8_t s_styled[ICON_SIZE * ICON_SIZE * 4];   // with filter and border
static uint32_t s_out[ICON_SIZE * ICON_SIZE];         // with text and emoji too
static Style s_style;
static int s_page, s_row;                  // Customize tab and row
static int s_menu_row;
static char s_err[160], s_msg[160];
static char s_note[160];                   // short message shown until the next press
static bool s_ok;
static int s_wait;
static unsigned s_ms_total, s_ms_console;
static char s_url[96];
static int s_received;
static int s_update;                       // 0 checking, 1 newer, 2 current, 3 failed
static char s_latest[32];

// ---- touch areas -----------------------------------------------------------
// Whatever is drawn also registers where it can be tapped: either as a button or as an item.
typedef struct { int x, y, w, h; uint32_t btn; int item; } Hit;
static Hit s_hit[96];
static int s_hits;
static void hit(int x, int y, int w, int h, uint32_t btn, int item)
{
    if (s_hits < 96) s_hit[s_hits++] = (Hit){ x, y, w, h, btn, item };
}

// ---- files -----------------------------------------------------------------
static void dir_path(char *out, size_t n, Tab t)
{
    static const char *const dirs[] = { PICTURE_DIR, PRESET_DIR, BACKUP_DIR };
    snprintf(out, n, "%s%s", plat_root(), dirs[t]);
}
static void user_tag(const User *u, char *out, size_t n)
{
    snprintf(out, n, "%016llx%016llx", (unsigned long long)u->id[1], (unsigned long long)u->id[0]);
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
        s_file[0].name[0] = 0;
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
static void file_path(int i, char *path, size_t n)
{
    char dir[64];
    dir_path(dir, sizeof dir, s_tab);
    if (s_tab == T_PICTURES) snprintf(path, n, "%s%s/%s", plat_root(), s_dir, s_file[i].name);
    else snprintf(path, n, "%s/%s", dir, s_file[i].name);
}
static void open_tab(Tab t) { s_tab = t; scan(); }
static void show_selected(void)
{
    int row = s_sel / GCOLS;
    if (row < s_top) s_top = row;
    if (row >= s_top + GROWS) s_top = row - GROWS + 1;
}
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
    show_selected();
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
static void settings(bool write)
{
    char path[96], line[64];
    snprintf(path, sizeof path, "%s/config", plat_root());
    if (write) mkdir(path, 0777);
    snprintf(path, sizeof path, "%s/config/PFP-Studio", plat_root());
    if (write) mkdir(path, 0777);
    snprintf(path, sizeof path, "%s/config/PFP-Studio/settings.ini", plat_root());
    if (write) {
        int n = snprintf(line, sizeof line, "language=%s\n", lang_code[g_lang]);
        write_file(path, (const uint8_t *)line, n);
    } else {
        const char *want = plat_language();
        FILE *f = fopen(path, "rb");
        if (f && fgets(line, sizeof line, f) && !strncmp(line, "language=", 9)) want = line + 9;
        for (int i = 0; i < LANGS; i++) if (!strncmp(want, lang_code[i], 2)) g_lang = i;
        if (f) fclose(f);
    }
    g_rtl = !strcmp(lang_code[g_lang], "ar");
}

// ---- pictures and presets --------------------------------------------------
static void load_icon(int i)
{
    size_t len = 0;
    uint8_t *jpg = plat_get_icon(&s_user[i], &len), *px = NULL;
    Image im;
    if (jpg && image_load_mem(jpg, len, &im)) {
        if ((px = malloc(ICON_SIZE * ICON_SIZE * 4))) {
            Crop c;
            crop_reset(&im, &c);
            crop_render(&im, &c, NULL, px, ICON_SIZE, 0);
        }
        image_free(&im);
    }
    free(jpg);
    free(s_icon[i]);
    s_icon[i] = px;
}
static void style_reset(void)
{
    s_style = (Style){ .strength = 10, .size = 1, .tsize = 4, .tx = 128, .ty = 206, .esize = 3, .ex = 196, .ey = 60 };
}
static void put_text(void)
{
    static const int8_t ring[][2] = { {-2,0},{2,0},{0,-2},{0,2},{-1,-1},{1,-1},{-1,1},{1,1} };
    int size = 20 + s_style.tsize * 7;
    float w = text_w(s_style.text, size);
    if (w > 244) { size = size * 244 / w; if (size < 10) size = 10; w = text_w(s_style.text, size); }
    uint32_t v = style_colors[s_style.tcolor].rgb, c = RGB(v);
    int l = ((v >> 16 & 255) * 3 + (v >> 8 & 255) * 6 + (v & 255)) / 10, r = 1 + size / 18;
    uint32_t edge = l > 110 ? RGB(0x101216) : RGB(0xffffff);
    float x = s_style.tx - w / 2;
    int y = s_style.ty + size * .32f;
    for (int i = 0; i < 8; i++) text(x + ring[i][0] * r * .6f, y + (int)lroundf(ring[i][1] * r * .6f), size, edge, 0, s_style.text);
    text(x, y, size, c, 0, s_style.text);
}
static void decorate(void)
{
    memcpy(s_out, s_styled, sizeof s_out);
    gfx_target(s_out, ICON_SIZE, ICON_SIZE);
    if (s_style.emoji) emoji(s_style.emoji, s_style.ex, s_style.ey, 40 + s_style.esize * 14);
    if (s_style.text[0]) put_text();
    gfx_target(NULL, 0, 0);
}
static void restyle(void) { style_apply(s_base, s_styled, &s_style); decorate(); }
static bool style_used(void)
{
    return s_style.filter || s_style.bright || s_style.contrast || s_style.border || s_style.text[0] || s_style.emoji;
}
static void render_base(void)
{
    crop_clamp(&s_img, &s_crop);
    crop_render(&s_img, &s_crop, &s_back, s_base, ICON_SIZE, 0);
    restyle();
}
static void crop_preview(int samples)
{
    crop_clamp(&s_img, &s_crop);
    crop_render(&s_img, &s_crop, &s_back, s_view, 448, samples);
    crop_render(&s_img, &s_crop, &s_back, s_small, 240, samples);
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
    // The console's keyboard has no Arabic letters, so its heading stays in English there.
    if (!plat_ask_text(g_rtl ? "Name this preset" : tr("Name this preset"), suggest, name, sizeof name)) return;
    for (char *c = name; *c; c++)                      // characters SD cards can't store
        if ((uint8_t)*c < 32 || strchr("\\/:*?\"<>|", *c)) *c = '-';
    size_t e = strlen(name);
    while (e && (name[e - 1] == ' ' || name[e - 1] == '.')) name[--e] = 0;
    const char *use = name + strspn(name, " .");
    if (!*use) use = suggest;
    snprintf(path, sizeof path, "%s/%s.jpg", dir, use);
    for (int n = 2; n < 1000 && stat(path, &st) == 0; n++)   // never replace another preset
        snprintf(path, sizeof path, "%s/%s (%d).jpg", dir, use, n);
    snprintf(s_note, sizeof s_note, "%s", write_file(path, jpg, len) ? tr("Saved to your presets.")
                                                                    : tr("Couldn't save. Is the SD card full?"));
}

// Copy the current picture to the SD card. Every change has to get past this first.
static char s_backup[200];
static bool backup_current(void)
{
    char dir[64], tag[40], when[32] = "00000000-000000";
    size_t len = 0;
    uint8_t *jpg = plat_get_icon(&s_user[s_cur], &len);
    if (!jpg) { snprintf(s_msg, sizeof s_msg, "%s", tr("Couldn't read the current picture to back it up.")); return false; }
    dir_path(dir, sizeof dir, T_BACKUPS);
    user_tag(&s_user[s_cur], tag, sizeof tag);
    time_t t = time(NULL);
    struct tm *tm = localtime(&t);
    if (tm) strftime(when, sizeof when, "%Y%m%d-%H%M%S", tm);
    struct stat st;
    snprintf(s_backup, sizeof s_backup, "%s/%s_%s.jpg", dir, tag, when);
    for (int n = 2; n < 1000 && stat(s_backup, &st) == 0; n++)
        snprintf(s_backup, sizeof s_backup, "%s/%s_%s_%03d.jpg", dir, tag, when, n);
    bool ok = write_file(s_backup, jpg, len);
    free(jpg);
    if (!ok) snprintf(s_msg, sizeof s_msg, "%s", tr("Couldn't write a backup. Is the SD card full?"));
    return ok;
}

// ---- background work -------------------------------------------------------
typedef enum { J_NONE, J_THUMB, J_OPEN, J_SAVE, J_UPDATE } Job;
static struct {
    Job type;
    char path[PATH_LEN];
    bool keep;                 // J_OPEN: a preset or backup, to store unchanged if possible
    Screen from;               // J_OPEN: where to return on failure
    Image img;
    const char *err;
    uint8_t *raw, *thumb;
    size_t rawlen;
    uint64_t key;
    int update;                // J_UPDATE
    char latest[32];
} s_job;                       // belongs to the thread while it runs
static Job s_want;             // J_OPEN, J_SAVE or J_UPDATE waiting for the thread
static char s_want_path[PATH_LEN];
static bool s_want_keep;
static Screen s_want_from;

typedef struct { uint64_t key; uint8_t *px; bool bad; unsigned used; } Thumb;
#define THUMBS 105
static Thumb s_thumb[THUMBS];

static uint64_t hash(const char *s)
{
    uint64_t h = 1469598103934665603ull;
    while (*s) h = (h ^ (uint8_t)*s++) * 1099511628211ull;
    return h ? h : 1;
}
static Thumb *thumb_find(uint64_t key)
{
    for (int i = 0; i < THUMBS; i++) if (s_thumb[i].key == key) { s_thumb[i].used = s_tick; return &s_thumb[i]; }
    return NULL;
}
static void thumbs_clear(void)
{
    for (int i = 0; i < THUMBS; i++) { free(s_thumb[i].px); s_thumb[i] = (Thumb){0}; }
}

static void job_run(void)      // on the background thread
{
    switch (s_job.type) {
    case J_THUMB:
        if (image_load_file(s_job.path, &s_job.img, &s_job.err)) {
            Crop c;
            crop_reset(&s_job.img, &c);
            if ((s_job.thumb = malloc(THUMB * THUMB * 4))) crop_render(&s_job.img, &c, NULL, s_job.thumb, THUMB, 4);
            image_free(&s_job.img);
        }
        break;
    case J_OPEN:
        if (!image_load_file(s_job.path, &s_job.img, &s_job.err) || !s_job.keep) break;
        // Presets and backups are normally in the console's own format already, so
        // they skip cropping and get stored exactly as they are.
        FILE *f = fopen(s_job.path, "rb");
        uint8_t *b = f ? malloc(ICON_MAX_BYTES + 1) : NULL;
        size_t n = b ? fread(b, 1, ICON_MAX_BYTES + 1, f) : 0;
        if (f) fclose(f);
        if (b && icon_is_ready(b, n)) { s_job.raw = b; s_job.rawlen = n; } else free(b);
        break;
    case J_SAVE: {
        uint64_t t0 = plat_ms(), t1;
        size_t len = s_rawlen;
        uint8_t *jpg = s_raw ? s_raw : icon_encode((const uint8_t *)s_out, &len);
        s_raw = NULL;
        s_ok = false;
        s_ms_console = 0;
        if (!jpg) snprintf(s_msg, sizeof s_msg, "%s", tr("Couldn't prepare the picture."));
        else if (backup_current()) {
            t1 = plat_ms();
            s_ok = plat_set_icon(&s_user[s_cur], jpg, len, s_msg, sizeof s_msg);
            s_ms_console = plat_ms() - t1;
            if (s_ok) load_icon(s_cur);
            else remove(s_backup);   // nothing changed, so there is nothing to undo
        }
        free(jpg);
        s_ms_total = plat_ms() - t0;
        break;
    }
    case J_UPDATE: {
        static char buf[65536];
        int a[3] = {0}, b[3] = {0};
        char *t;
        s_job.latest[0] = 0;
        s_job.update = 3;
        if (!plat_https_get("api.github.com", "/repos/" APP_REPO "/releases/latest", buf, sizeof buf)) break;
        if (!(t = strstr(buf, "\"tag_name\"")) || !(t = strchr(t + 10, '"'))) break;
        if (sscanf(t + 1, "v%d.%d.%d", &a[0], &a[1], &a[2]) < 2 && sscanf(t + 1, "%d.%d.%d", &a[0], &a[1], &a[2]) < 2) break;
        sscanf(APP_VERSION_TEXT, "%d.%d.%d", &b[0], &b[1], &b[2]);
        long x = a[0] * 1000000L + a[1] * 1000 + a[2], y = b[0] * 1000000L + b[1] * 1000 + b[2];
        snprintf(s_job.latest, sizeof s_job.latest, "%d.%d.%d", a[0], a[1], a[2]);
        s_job.update = x > y ? 1 : 2;
        break;
    }
    default: break;
    }
}
static void job_done(void)     // back on the main thread
{
    Job type = s_job.type;
    s_job.type = J_NONE;
    s_dirty = true;
    if (type == J_THUMB) {
        Thumb *t = &s_thumb[0];
        for (int i = 1; i < THUMBS && t->key; i++) if (!s_thumb[i].key || s_thumb[i].used < t->used) t = &s_thumb[i];
        free(t->px);
        *t = (Thumb){ .key = s_job.key, .px = s_job.thumb, .bad = !s_job.thumb, .used = s_tick };
        s_job.thumb = NULL;
    } else if (type == J_OPEN) {
        if (!s_job.img.px) {
            snprintf(s_note, sizeof s_note, "%s", tr(s_job.err ? s_job.err : ""));
            s_screen = s_job.from;
            return;
        }
        image_free(&s_img);
        s_img = s_job.img;
        memset(&s_job.img, 0, sizeof s_job.img);
        free(s_raw);
        s_raw = s_job.raw;
        s_rawlen = s_job.rawlen;
        s_job.raw = NULL;
        style_reset();
        s_page = s_row = 0;
        s_back.which = 0;
        backdrop_make(&s_img, &s_back);
        crop_reset(&s_img, &s_crop);
        if (s_raw) { render_base(); s_from = s_job.from; s_screen = S_CONFIRM; }
        else { crop_preview(0); s_screen = S_CROP; }
    } else if (type == J_SAVE) s_screen = S_DONE;
    else if (type == J_UPDATE) {
        s_update = s_job.update;
        snprintf(s_latest, sizeof s_latest, "%s", s_job.latest);
    }
}
static void open_file(const char *path, bool keep, Screen from)
{
    snprintf(s_want_path, sizeof s_want_path, "%s", path);
    s_want = J_OPEN;
    s_want_keep = keep;
    s_want_from = from;
    s_screen = S_LOADING;
    s_dirty = true;
}
static void job_pump(void)
{
    if (plat_async_busy()) return;
    if (s_job.type) job_done();
    if (s_want) {
        s_job.type = s_want;
        s_job.err = NULL;
        s_job.keep = s_want_keep;
        s_job.from = s_want_from;
        snprintf(s_job.path, sizeof s_job.path, "%s", s_want_path);
        s_want = J_NONE;
    } else if (s_screen == S_FILES) {      // next visible picture that has no thumbnail yet
        for (int i = s_top * GCOLS; i < (s_top + GROWS) * GCOLS && i < s_files; i++) {
            if (s_file[i].kind != E_FILE) continue;
            file_path(i, s_job.path, sizeof s_job.path);
            uint64_t key = hash(s_job.path);
            if (thumb_find(key)) continue;
            s_job.type = J_THUMB;
            s_job.key = key;
            break;
        }
    }
    if (s_job.type && !plat_async(job_run)) job_run();   // no thread available: do it here
}

// ---- shared drawing --------------------------------------------------------
typedef struct { uint32_t btn; const char *label; } Key;
static void footer(const Key *k)
{
    static const char names[] = "ABXY+";
    rrect(48, 648, SCREEN_W - 96, 1, 0, C_LINE, 255);
    float x = SCREEN_W - 56;
    int n = 0;
    while (k[n].btn) n++;
    for (int i = n - 1; i >= 0; i--) {
        char b[2] = "-";
        for (int j = 0; j < 5; j++) if (k[i].btn == 1u << j) b[0] = names[j];
        const char *l = tr(k[i].label);
        float lw = text_w(l, 24), end = x;
        x -= lw;
        text(x, 692, 24, C_TEXT, 0, l);
        x -= 42;
        rrect(x, 668, 32, 32, 16, C_TEXT, 255);
        text_mid(x + 16, 691, 20, C_BG, 0, b);
        hit(x - 10, 652, end - x + 20, 66, k[i].btn, 0);
        x -= 30;
    }
}
static void title(const char *t, const char *sub)
{
    text(56, 72, 38, C_TEXT, 1160, t);
    if (sub) text(56, 108, 24, C_DIM, 1160, sub);
}
static void tabs(const char *const *names, int count, int on, float *end)
{
    float x = 56;
    rrect(x, 92, 34, 34, 8, C_PANEL, 255);
    text_mid(x + 17, 116, 20, C_DIM, 0, "L");
    hit(x, 84, 40, 50, BTN_L, 0);
    x += 44;
    for (int i = 0; i < count; i++) {
        const char *l = tr(names[i]);
        float w = text_w(l, 24) + 36;
        if (i == on) rrect(x, 90, w, 38, 19, C_LINE, 255);
        text(x + 18, 117, 24, i == on ? C_TEXT : C_DIM, 0, l);
        hit(x, 84, w, 50, 0, 1000 + i);
        x += w + 6;
    }
    rrect(x + 4, 92, 34, 34, 8, C_PANEL, 255);
    text_mid(x + 21, 116, 20, C_DIM, 0, "R");
    hit(x, 84, 44, 50, BTN_R, 0);
    *end = x + 60;
}
static void avatar(int i, int x, int y, int size)
{
    static uint8_t tmp[ICON_SIZE * ICON_SIZE * 4];
    if (!s_icon[i]) { rrect(x, y, size, size, size / 2, C_LINE, 255); return; }
    Image im = { ICON_SIZE, ICON_SIZE, s_icon[i] };
    Crop c;
    crop_reset(&im, &c);
    crop_render(&im, &c, NULL, tmp, size, 0);
    picture(x, y, size, tmp, size / 2);
}
static void spinner(int cx, int cy)
{
    for (int i = 0; i < 8; i++) {
        float a = i * .7854f;
        int k = (s_tick / 5 - i) & 7;
        rrect(cx + cosf(a) * 24 - 5, cy + sinf(a) * 24 - 5, 10, 10, 5, C_ACC, 255 - k * 29);
    }
}
static void qr(int x, int y, int size, const char *s)
{
    static uint8_t code[qrcodegen_BUFFER_LEN_MAX], tmp[qrcodegen_BUFFER_LEN_MAX];
    if (!qrcodegen_encodeText(s, tmp, code, qrcodegen_Ecc_MEDIUM, 1, 10, qrcodegen_Mask_AUTO, true)) return;
    int n = qrcodegen_getSize(code), k = size / (n + 8), pad = (size - n * k) / 2;
    rrect(x, y, size, size, 12, RGB(0xffffff), 255);
    for (int j = 0; j < n; j++)
        for (int i = 0; i < n; i++)
            if (qrcodegen_getModule(code, g_rtl ? n - 1 - i : i, j)) rrect(x + pad + i * k, y + pad + j * k, k, k, 0, RGB(0x000000), 255);
}
static void folder_icon(int cx, int cy, uint32_t c)
{
    rrect(cx - 34, cy - 26, 32, 20, 6, c, 255);
    rrect(cx - 34, cy - 18, 68, 46, 7, c, 255);
}

// ---- screens ---------------------------------------------------------------
static void draw_users(void)
{
    title(tr("Whose picture do you want to change?"), NULL);
    if (s_users <= 0) {
        text(56, 200, 26, C_BAD, 1160, s_err[0] ? s_err : tr("No users were found on this console."));
        footer((Key[]){ { BTN_PLUS, "Exit" }, {0} });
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
        hit(cx - cw / 2, y - 10, cw, ch, 0, i + 1);
    }
    footer((Key[]){ { BTN_PLUS, "Exit" }, { BTN_MINUS, "Settings" }, { BTN_Y, "Keep as preset" },
                    { BTN_X, "Undo last change" }, { BTN_A, "Choose" }, {0} });
}
static void entry_label(const Entry *e, char *out, size_t n)
{
    int y, mo, d, h, mi, s;
    if (e->kind == E_UP) snprintf(out, n, "%s", tr("Up one folder"));
    else if (s_tab == T_BACKUPS && strlen(e->name) > 48
             && sscanf(e->name + 33, "%4d%2d%2d-%2d%2d%2d", &y, &mo, &d, &h, &mi, &s) == 6)
        snprintf(out, n, s_screen == S_DELETE ? "%04d-%02d-%02d %02d:%02d" : "%.0d%02d-%02d %02d:%02d", s_screen == S_DELETE ? y : 0, mo, d, h, mi);
    else {
        snprintf(out, n, "%s", e->name);
        char *dot = strrchr(out, '.');
        if (e->kind == E_FILE && dot) *dot = 0;
    }
}
static void draw_files(void)
{
    static const char *const names[] = { "Pictures", "Presets", "Backups" };
    static const char *const none[] = { "There are no pictures in this folder.", "You haven't saved any presets yet.", "There are no backups for this user yet." };
    static const char *const help[] = {
        "Press X to send some from your phone, or copy JPG, PNG, BMP or GIF files to the SD card.",
        "Press Y on the last step before saving a picture, or on the user screen to keep the current one.",
        "The app makes one each time you change the picture." };
    char buf[600];
    float end;
    snprintf(buf, sizeof buf, tr("Choose a picture for %s"), s_user[s_cur].name);
    text(56, 64, 32, C_TEXT, 1160, buf);
    tabs(names, TABS, s_tab, &end);
    if (s_tab == T_PICTURES) {
        snprintf(buf, sizeof buf, "%s%s", tr("SD card"), s_dir);
        const char *p = buf;                          // too long: drop folders from the front
        while (text_w(p, 22) > 1216 - end - 40 && strchr(p + 1, '/')) p = strchr(p + 1, '/');
        if (p != buf) end = text(end, 116, 22, C_DIM, 0, "...");
        text(end, 116, 22, C_DIM, 1216 - end, p);
    }
    for (int i = s_top * GCOLS; i < (s_top + GROWS) * GCOLS && i < s_files; i++) {
        int x = GRID_X + i % GCOLS * CELL_W, y = GRID_Y + (i / GCOLS - s_top) * CELL_H, tx = x + (CELL_W - THUMB) / 2;
        bool on = i == s_sel;
        char label[256], path[PATH_LEN];
        if (on) rrect(x + 4, y, CELL_W - 8, CELL_H - 4, 14, C_ACC, 255);
        if (s_file[i].kind == E_FILE) {
            file_path(i, path, sizeof path);
            Thumb *t = thumb_find(hash(path));
            if (t && t->px) picture(tx, y + 8, THUMB, t->px, 8);
            else {
                rrect(tx, y + 8, THUMB, THUMB, 8, C_PANEL, 255);
                text_mid(tx + THUMB / 2, y + 82, 34, t ? C_BAD : C_LINE, 0, t ? "!" : "...");
            }
        } else {
            rrect(tx, y + 8, THUMB, THUMB, 8, C_PANEL, 255);
            if (s_file[i].kind == E_FOLDER) folder_icon(tx + THUMB / 2, y + 70, C_ACC);
            else for (int j = 0; j < 26; j++) rrect(tx + THUMB / 2 - j, y + 46 + j, 2 * j + 1, 1, 0, C_TEXT, 255),
                                              rrect(tx + THUMB / 2 - 8, y + 72, 17, 24, 2, C_TEXT, 255);
        }
        entry_label(&s_file[i], label, sizeof label);
        text_mid(x + CELL_W / 2, y + 154, 19, on ? C_INK : C_TEXT, CELL_W - 22, label);
        hit(x, y, CELL_W, CELL_H, 0, i + 1);
    }
    int rows = (s_files + GCOLS - 1) / GCOLS;
    if (rows > GROWS) {
        int track = GROWS * CELL_H - 8, bar = track * GROWS / rows;
        if (bar < 30) bar = 30;
        rrect(1234, GRID_Y, 6, track, 3, C_PANEL, 255);
        rrect(1234, GRID_Y + (track - bar) * s_top / (rows - GROWS), 6, bar, 3, C_DIM, 255);
    }
    if (!s_files || (s_files == 1 && s_file[0].kind == E_UP)) {
        text_mid(640, 380, 28, C_TEXT, 1160, tr(none[s_tab]));
        text_mid(640, 422, 24, C_DIM, 1160, tr(help[s_tab]));
    }
    const char *go = s_files && s_file[s_sel].kind != E_FILE ? "Open" : "Choose";
    if (s_tab == T_PICTURES) footer((Key[]){ { BTN_X, "From phone" }, { BTN_Y, "Refresh" }, { BTN_B, "Back" }, { BTN_A, go }, {0} });
    else footer((Key[]){ { BTN_MINUS, "Delete" }, { BTN_Y, "Refresh" }, { BTN_B, "Back" }, { BTN_A, go }, {0} });
}
static void draw_crop(void)
{
    title(tr("Position the picture"), tr("The HOME Menu shows the circle. Player select shows the whole square."));
    picture(96, 154, 448, s_view, 14);
    int vx = gfx_flip(96, 448);
    for (int y = 0; y < 448; y++)
        for (int x = 0; x < 448; x++) {
            float dx = x - 223.5f, dy = y - 223.5f, d = dx * dx + dy * dy;
            if (d > 223 * 223 && cover(x, y, 448, 448, 14) == 255) blend(vx + x, 154 + y, C_BG, 150);
            if (d > 221 * 221 && d < 224 * 224) blend(vx + x, 154 + y, C_TEXT, 230);
        }
    text(640, 186, 24, C_DIM, 0, tr("Now"));
    text(920, 186, 24, C_DIM, 0, tr("New"));
    avatar(s_cur, 640, 210, 240);
    picture(920, 210, 240, s_small, 120);
    text(640, 504, 24, C_TEXT, 600, tr("Left stick, D-pad or drag to move"));
    text(640, 540, 24, C_TEXT, 600, tr("ZR and ZL, right stick or pinch to zoom"));
    text(640, 576, 24, C_DIM, 600, tr("Zoom out to fit the whole picture on a background"));
    footer((Key[]){ { BTN_MINUS, "Background" }, { BTN_X, "Reset" }, { BTN_Y, "Rotate" }, { BTN_B, "Back" }, { BTN_A, "Continue" }, {0} });
}
static void both_shapes(int xc, int xs, int y)
{
    picture(xc, y, ICON_SIZE, (const uint8_t *)s_out, ICON_SIZE / 2);
    picture(xs, y, ICON_SIZE, (const uint8_t *)s_out, 0);
    text_mid(xc + ICON_SIZE / 2, y + ICON_SIZE + 34, 22, C_DIM, 280, tr("HOME Menu"));
    text_mid(xs + ICON_SIZE / 2, y + ICON_SIZE + 34, 22, C_DIM, 280, tr("Player select"));
}

// The Customize rows. Each is a number to step through, shown as a name or a value.
enum { P_FILTER, P_BORDER, P_TEXT, P_EMOJI, PAGES };
enum { V_NAME, V_COLOR, V_PERCENT, V_SIGNED, V_COUNT, V_TEXT, V_EMOJI };
typedef struct { const char *label; int *v, lo, hi; int show; const char *const *names; bool used; } Row;
static int style_rows(Row *r)
{
    Style *s = &s_style;
    int n = 0;
    switch (s_page) {
    case P_FILTER:
        r[n++] = (Row){ "Filter", &s->filter, 0, style_count[0] - 1, V_NAME, style_filters, true };
        r[n++] = (Row){ "Strength", &s->strength, 1, 10, V_PERCENT, NULL, s->filter };
        r[n++] = (Row){ "Brightness", &s->bright, -5, 5, V_SIGNED, NULL, true };
        r[n++] = (Row){ "Contrast", &s->contrast, -5, 5, V_SIGNED, NULL, true };
        break;
    case P_BORDER:
        r[n++] = (Row){ "Border", &s->border, 0, style_count[1] - 1, V_NAME, style_borders, true };
        r[n++] = (Row){ "Colour", &s->color, 0, style_count[2] - 1, V_COLOR, NULL, s->border && s->border != 4 };
        r[n++] = (Row){ "Size", &s->size, 0, style_count[3] - 1, V_NAME, style_sizes, s->border };
        break;
    case P_TEXT:
        r[n++] = (Row){ "Text", NULL, 0, 0, V_TEXT, NULL, true };
        r[n++] = (Row){ "Colour", &s->tcolor, 0, style_count[2] - 1, V_COLOR, NULL, s->text[0] };
        r[n++] = (Row){ "Size", &s->tsize, 0, 9, V_COUNT, NULL, s->text[0] };
        break;
    case P_EMOJI:
        r[n++] = (Row){ "Emoji", &s->emoji, 0, EMOJIS, V_EMOJI, NULL, true };
        r[n++] = (Row){ "Size", &s->esize, 0, 9, V_COUNT, NULL, s->emoji };
        break;
    }
    return n;
}
static void draw_style(void)
{
    static const char *const names[] = { "Filter", "Border", "Text", "Emoji" };
    Row r[4];
    float end;
    int n = style_rows(r);
    text(56, 64, 32, C_TEXT, 1160, tr("Customize"));
    tabs(names, PAGES, s_page, &end);
    for (int i = 0; i < n; i++) {
        int y = 170 + i * 84;
        bool on = i == s_row;
        uint32_t c = on ? C_INK : r[i].used ? C_TEXT : C_DIM;
        char v[32] = "";
        rrect(56, y, 520, 64, 12, on ? C_ACC : C_PANEL, 255);
        text(80, y + 41, 25, on ? C_INK : C_DIM, 160, tr(r[i].label));
        hit(56, y, 520, 64, 0, 1 + i * 4);
        if (!r[i].used) { text_mid(410, y + 41, 25, c, 0, "-"); continue; }
        if (r[i].v) {
            arrow(260, y + 32, -11, c);
            arrow(544, y + 32, 11, c);
            hit(240, y, 80, 64, 0, 2 + i * 4);
            hit(496, y, 80, 64, 0, 3 + i * 4);
        } else hit(240, y, 336, 64, BTN_Y, 0);
        switch (r[i].show) {
        case V_NAME: text_mid(410, y + 41, 25, c, 230, tr(r[i].names[*r[i].v])); break;
        case V_COLOR: {
            const char *l = tr(style_colors[*r[i].v].name);
            float w = text_w(l, 25) + 38;
            rrect(410 - w / 2, y + 19, 26, 26, 13, c, 255);
            rrect(412 - w / 2, y + 21, 22, 22, 11, RGB(style_colors[*r[i].v].rgb), 255);
            text(410 - w / 2 + 38, y + 41, 25, c, 0, l);
            break;
        }
        case V_TEXT: text_mid(410, y + 41, 25, c, 300, s_style.text[0] ? s_style.text : tr("None")); break;
        case V_EMOJI:
            if (*r[i].v) emoji(*r[i].v, 410, y + 32, 46);
            else text_mid(410, y + 41, 25, c, 230, tr("None"));
            break;
        default:
            snprintf(v, sizeof v, r[i].show == V_PERCENT ? "%d%%" : r[i].show == V_SIGNED && *r[i].v ? "%+d" : "%d",
                     *r[i].v * (r[i].show == V_PERCENT ? 10 : 1) + (r[i].show == V_COUNT));
            text_mid(410, y + 41, 25, c, 0, v);
        }
    }
    if ((s_page == P_TEXT && s_style.text[0]) || (s_page == P_EMOJI && s_style.emoji))
        text(60, 170 + n * 84 + 30, 22, C_DIM, 520, tr("Left stick, or drag on the square, to move it"));
    both_shapes(640, 944, 200);
    footer((Key[]){ { BTN_Y, s_page == P_TEXT ? "Type text" : "Surprise me" }, { BTN_X, "Reset" }, { BTN_B, "Back" }, { BTN_A, "Continue" }, {0} });
}
static void draw_confirm(void)
{
    char t[160];
    snprintf(t, sizeof t, tr("Use this picture for %s?"), s_user[s_cur].name);
    text_mid(640, 90, 38, C_TEXT, 1160, t);
    both_shapes(352, 672, 136);
    text_mid(640, 484, 26, C_TEXT, 1160, tr("Your current picture is backed up to the SD card first."));
    text_mid(640, 520, 26, C_TEXT, 1160, tr("This may take a minute or two, and the console may freeze for a bit."));
    text_mid(640, 564, 22, C_DIM, 1160, tr("Nintendo can ban a console that goes online with a custom picture."));
    text_mid(640, 592, 22, C_DIM, 1160, tr("It's safer on an offline emuMMC."));
    Key k[5] = {{0}};
    int n = 0;
    if (s_from != S_STYLE) k[n++] = (Key){ BTN_X, "Customize" };
    if (!(s_raw && s_tab == T_PRESETS)) k[n++] = (Key){ BTN_Y, "Save as preset" };
    k[n++] = (Key){ BTN_B, "Back" };
    k[n++] = (Key){ BTN_A, "Use picture" };
    footer(k);
}
static void draw_saving(void)
{
    text_mid(640, 100, 38, C_TEXT, 1160, tr("Changing your picture..."));
    picture(512, 140, 256, (const uint8_t *)s_out, 128);
    spinner(640, 456);
    text_mid(640, 530, 26, C_TEXT, 1160, tr("This may take a minute or two, and the console may freeze for a bit."));
    text_mid(640, 570, 26, C_TEXT, 1160, tr("Please wait, and don't turn it off."));
}
static void draw_done(void)
{
    char t[120];
    text_mid(640, 120, 38, s_ok ? C_TEXT : C_BAD, 1160, tr(s_ok ? "Picture saved" : "The picture wasn't changed"));
    if (s_ok) {
        avatar(s_cur, 512, 166, 256);
        text_mid(640, 484, 26, C_TEXT, 1160, tr("If the HOME Menu still shows the old one, restart the console."));
        text_mid(640, 524, 24, C_DIM, 1160, tr("To go back, choose Undo last change on the user screen."));
        snprintf(t, sizeof t, tr("Took %.1f s, of which the console needed %.1f s"), s_ms_total / 1000., s_ms_console / 1000.);
        text_mid(640, 580, 20, C_DIM, 1160, t);
    } else text_mid(640, 320, 26, C_TEXT, 1160, s_msg);
    footer((Key[]){ { BTN_PLUS, "Exit" }, { BTN_A, "Back to users" }, {0} });
}
static void draw_delete(void)
{
    char label[256], path[PATH_LEN];
    entry_label(&s_file[s_sel], label, sizeof label);
    file_path(s_sel, path, sizeof path);
    Thumb *t = thumb_find(hash(path));
    text_mid(640, 180, 38, C_TEXT, 1160, tr(s_tab == T_PRESETS ? "Delete this preset?" : "Delete this backup?"));
    if (t && t->px) picture(640 - THUMB / 2, 250, THUMB, t->px, 10);
    text_mid(640, 430, 26, C_DIM, 1160, label);
    footer((Key[]){ { BTN_B, "Keep" }, { BTN_X, "Delete" }, {0} });
}
static void draw_menu(void)
{
    const char *rows[] = { tr("Language"), tr("Check for updates"), tr("Credits") };
    title(tr("Settings"), NULL);
    for (int i = 0; i < 3; i++) {
        int y = 150 + i * 88;
        bool on = i == s_menu_row;
        rrect(56, y, 760, 68, 12, on ? C_ACC : C_PANEL, 255);
        text(84, y + 43, 27, on ? C_INK : C_TEXT, 380, rows[i]);
        hit(56, y, 760, 68, 0, 1 + i * 4);
        if (i) { arrow(776, y + 34, 11, on ? C_INK : C_DIM); continue; }
        arrow(490, y + 34, -11, on ? C_INK : C_TEXT);
        arrow(776, y + 34, 11, on ? C_INK : C_TEXT);
        text_mid(640, y + 43, 25, on ? C_INK : C_TEXT, 0, lang_name[g_lang]);
        hit(470, y, 90, 68, 0, 2);
        hit(726, y, 90, 68, 0, 3);
    }
    text(60, 460, 22, C_DIM, 1160, tr("Checking for updates goes online to GitHub. The app never does it by itself."));
    footer((Key[]){ { BTN_B, "Back" }, { BTN_A, "Choose" }, {0} });
}
static void draw_credits(void)
{
    static const char *const rows[][2] = {
        { "Created by", APP_AUTHOR_TEXT },
        { "Built with", "Claude by Anthropic" },
        { "Switch library", "libnx by switchbrew and devkitPro" },
        { "Pictures and text", "stb libraries by Sean Barrett and contributors" },
        { "Emoji", "Twemoji by Twitter and contributors (CC BY 4.0)" },
        { "Arabic font", "Noto Sans Arabic by Google (OFL)" },
        { "QR codes", "QR Code generator by Project Nayuki" },
        { "Account research", "switchbrew.org and nso-icon-tool" },
    };
    title("PFP Studio " APP_VERSION_TEXT, tr("Custom profile pictures for Nintendo Switch"));
    for (int i = 0; i < 8; i++) {
        text(56, 178 + i * 50, 25, C_DIM, 350, tr(rows[i][0]));
        text(420, 178 + i * 50, 25, C_TEXT, 800, rows[i][1]);
    }
    text(56, 608, 22, C_DIM, 1160, tr("Unofficial homebrew. Not made or endorsed by Nintendo."));
    footer((Key[]){ { BTN_B, "Back" }, {0} });
}
static void draw_update(void)
{
    char t[120];
    title(tr("Check for updates"), NULL);
    if (s_update == 0) {
        spinner(640, 320);
        text_mid(640, 410, 26, C_TEXT, 1160, tr("Checking GitHub..."));
        return;
    }
    qr(56, 160, 320, "https://github.com/" APP_REPO "/releases/latest");
    if (s_update == 1) snprintf(t, sizeof t, tr("Version %s is available"), s_latest);
    else snprintf(t, sizeof t, "%s", tr(s_update == 2 ? "You have the latest version" : "Couldn't check for updates"));
    text(430, 220, 34, s_update == 3 ? C_BAD : C_TEXT, 790, t);
    snprintf(t, sizeof t, tr("This is version %s"), APP_VERSION_TEXT);
    text(430, 262, 24, C_DIM, 790, t);
    text(430, 330, 26, C_TEXT, 790, tr("Scan the code to open the download page."));
    text(430, 370, 26, C_TEXT, 790, tr("Then replace PFP-Studio.nro in the switch folder."));
    footer((Key[]){ { BTN_B, "Back" }, {0} });
}
static void draw_phone(void)
{
    char t[120];
    title(tr("Send pictures from your phone"), NULL);
    if (!s_url[0]) {
        text_mid(640, 330, 28, C_BAD, 1160, tr("The Switch isn't connected to a network."));
        text_mid(640, 376, 24, C_DIM, 1160, tr("Connect to Wi-Fi and try again. Internet access isn't needed."));
        footer((Key[]){ { BTN_B, "Back" }, {0} });
        return;
    }
    qr(56, 140, 400, s_url);
    text(520, 190, 27, C_TEXT, 700, tr("1. Connect your phone to the same Wi-Fi."));
    text(520, 238, 27, C_TEXT, 700, tr("2. Scan the code with the camera."));
    text(520, 286, 27, C_TEXT, 700, tr("3. Choose your pictures."));
    text(520, 350, 22, C_DIM, 700, tr("Or open this address in a browser:"));
    text(520, 384, 24, C_ACC, 700, s_url);
    snprintf(t, sizeof t, tr("Pictures received: %d"), s_received);
    if (s_received) text(520, 470, 30, C_TEXT, 700, t);
    else { spinner(550, 460); text(600, 470, 26, C_DIM, 620, tr("Waiting for pictures...")); }
    text(56, 608, 20, C_DIM, 1160, tr("Use your own Wi-Fi. The address only works while this screen is open."));
    if (s_received) footer((Key[]){ { BTN_B, "Back" }, { BTN_A, "Use the newest one" }, {0} });
    else footer((Key[]){ { BTN_B, "Back" }, {0} });
}
static void redraw(void)
{
    s_hits = 0;
    for (int i = 0; i < SCREEN_W * SCREEN_H; i++) g_canvas[i] = C_BG;
    switch (s_screen) {
        case S_USERS: draw_users(); break;
        case S_FILES: draw_files(); break;
        case S_LOADING: spinner(640, 330); text_mid(640, 420, 26, C_DIM, 0, tr("Opening...")); break;
        case S_CROP: draw_crop(); break;
        case S_STYLE: draw_style(); break;
        case S_CONFIRM: draw_confirm(); break;
        case S_SAVING: draw_saving(); break;
        case S_DONE: draw_done(); break;
        case S_DELETE: draw_delete(); break;
        case S_MENU: draw_menu(); break;
        case S_CREDITS: draw_credits(); break;
        case S_UPDATE: draw_update(); break;
        case S_PHONE: draw_phone(); break;
    }
    if (s_note[0]) {
        float w = text_w(s_note, 24) + 56;
        if (w > 1180) w = 1180;
        rrect(640 - w / 2, 586, w, 50, 25, C_TEXT, 255);
        text_mid(640, 619, 24, C_BG, w - 40, s_note);
    }
}

// ---- controls --------------------------------------------------------------
typedef struct { int item; bool drag, pinch; float dx, dy, x, y, scale; } Touch;   // dx, dy in real screen directions
static Touch touch(const Input *in, uint32_t *down)
{
    static int was;
    static float x0, y0, px, py, gap;
    static bool moved;
    Touch t = { .scale = 1 };
    if (in->touches == 2) {
        float g = hypotf(in->x[0] - in->x[1], in->y[0] - in->y[1]);
        if (was == 2 && gap > 20 && g > 20) { t.pinch = true; t.scale = gap / g; }
        gap = g;
        moved = true;
    } else if (in->touches == 1) {
        if (was == 0) { x0 = px = in->x[0]; y0 = py = in->y[0]; moved = false; }
        else if (was == 2) { px = in->x[0]; py = in->y[0]; }
        if (!moved && hypotf(in->x[0] - x0, in->y[0] - y0) > 14) { moved = true; px = in->x[0]; py = in->y[0]; }
        if (moved) { t.drag = true; t.dx = in->x[0] - px; t.dy = in->y[0] - py; px = in->x[0]; py = in->y[0]; }
        t.x = g_rtl ? SCREEN_W - 1 - x0 : x0;
        t.y = y0;
    } else if (was == 1 && !moved) {       // lifted without moving: a tap
        float x = g_rtl ? SCREEN_W - 1 - x0 : x0;
        for (int i = s_hits - 1; i >= 0; i--) {       // the last drawn is on top
            Hit *h = &s_hit[i];
            if (x < h->x || y0 < h->y || x >= h->x + h->w || y0 >= h->y + h->h) continue;
            *down |= h->btn;
            t.item = h->item;
            break;
        }
    }
    was = in->touches;
    return t;
}
static void step_row(int row, int step)
{
    Row r[4];
    int n = style_rows(r);
    if (row >= n || !r[row].used || !r[row].v) return;
    int span = r[row].hi - r[row].lo + 1, v = *r[row].v + step;
    if (r[row].show == V_NAME || r[row].show == V_COLOR || r[row].show == V_EMOJI) v = (v - r[row].lo + span) % span + r[row].lo;
    else v = v < r[row].lo ? r[row].lo : v > r[row].hi ? r[row].hi : v;
    if (v == *r[row].v) return;
    *r[row].v = v;
    if (s_page < P_TEXT) restyle(); else decorate();
    s_dirty = true;
}
static float limit(float v) { return v < 0 ? 0 : v > ICON_SIZE ? ICON_SIZE : v; }

static void leave_phone(void) { net_close(); s_url[0] = 0; }

void ui_init(void)
{
    char path[64];
    gfx_init();
    settings(false);
    for (int t = 0; t < TABS; t++) { dir_path(path, sizeof path, t); mkdir(path, 0777); }
    s_users = plat_list_users(s_user, MAX_USERS, s_err, sizeof s_err);
    for (int i = 0; i < s_users; i++) load_icon(i);
    style_reset();
    s_dirty = true;
}

bool ui_frame(const Input *in, bool *redrawn)
{
    static bool moving;
    static float scroll;
    uint32_t d = in->down, r = in->repeat;
    Touch t = touch(in, &d);
    r |= d;
    s_tick++;
    if ((d & BTN_PLUS) && s_screen != S_SAVING) return false;
    if ((d || t.item) && s_note[0]) { s_note[0] = 0; s_dirty = true; }
    // In a mirrored layout, left and right swap too, except where they move a picture.
    // The language list stays put, because it changes the direction itself.
    if (g_rtl && s_screen != S_CROP && s_screen != S_MENU) {
        uint32_t lr = r & (BTN_LEFT | BTN_RIGHT);
        r = (r & ~(BTN_LEFT | BTN_RIGHT)) | (lr & BTN_LEFT ? BTN_RIGHT : 0) | (lr & BTN_RIGHT ? BTN_LEFT : 0);
    }
    job_pump();
    int across = !!(r & BTN_RIGHT) - !!(r & BTN_LEFT), along = !!(r & BTN_DOWN) - !!(r & BTN_UP);

    switch (s_screen) {
    case S_CREDITS:
        if (d & (BTN_A | BTN_B)) { s_screen = S_MENU; s_dirty = true; }
        break;
    case S_UPDATE:
        if (s_update == 0) { if (s_tick % 4 == 0) s_dirty = true; }
        else if (d & (BTN_A | BTN_B)) { s_screen = S_MENU; s_dirty = true; }
        break;
    case S_MENU: {
        if (t.item) {
            s_menu_row = (t.item - 1) / 4;
            int part = (t.item - 1) % 4;
            if (part) across = (part == 1) != g_rtl ? -1 : 1; else d |= BTN_A;
            s_dirty = true;
        }
        if (along) { s_menu_row = (s_menu_row + along + 3) % 3; s_dirty = true; }
        if (d & (BTN_B | BTN_MINUS)) { s_screen = S_USERS; s_dirty = true; }
        else if (s_menu_row == 0 && (across || (d & BTN_A))) {
            g_lang = (g_lang + (across ? across : 1) + LANGS) % LANGS;
            settings(true);
            s_dirty = true;
        } else if ((d & BTN_A) && s_menu_row == 1) { s_update = 0; s_want = J_UPDATE; s_screen = S_UPDATE; s_dirty = true; }
        else if ((d & BTN_A) && s_menu_row == 2) { s_screen = S_CREDITS; s_dirty = true; }
        break;
    }
    case S_USERS: {
        if (d & BTN_MINUS) { s_menu_row = 0; s_screen = S_MENU; s_dirty = true; break; }
        if (s_users <= 0) break;
        int c = s_cur + across;
        if (along < 0) c -= 4;
        if (along > 0) c = c + 4 < s_users ? c + 4 : c / 4 < (s_users - 1) / 4 ? s_users - 1 : c;
        if (t.item) { c = t.item - 1; d |= BTN_A; }
        if (c >= 0 && c < s_users && c != s_cur) { s_cur = c; s_dirty = true; }
        if (d & BTN_A) { open_tab(T_PICTURES); s_screen = S_FILES; s_dirty = true; }
        else if (d & BTN_Y) {
            size_t len = 0;
            uint8_t *jpg = plat_get_icon(&s_user[s_cur], &len);
            if (jpg) save_preset(jpg, len);
            else snprintf(s_note, sizeof s_note, "%s", tr("Couldn't read this user's picture."));
            free(jpg);
            s_dirty = true;
        } else if (d & BTN_X) {
            char path[PATH_LEN];
            open_tab(T_BACKUPS);                       // newest first, so entry 0 is the last picture
            if (s_files) { file_path(0, path, sizeof path); open_file(path, true, S_USERS); }
            else snprintf(s_note, sizeof s_note, "%s", tr("Nothing to undo for this user yet."));
            s_dirty = true;
        }
        break;
    }
    case S_FILES: {
        int c = s_sel, rows = (s_files + GCOLS - 1) / GCOLS;
        if (across) c += across;
        if (along > 0) c = c + GCOLS < s_files ? c + GCOLS : c / GCOLS < rows - 1 ? s_files - 1 : c;
        if (along < 0 && c >= GCOLS) c -= GCOLS;
        if (t.item >= 1000) { open_tab(t.item - 1000); s_dirty = true; break; }
        if (t.item) { c = t.item - 1; d |= BTN_A; }
        if (c >= 0 && c < s_files && c != s_sel) { s_sel = c; show_selected(); s_dirty = true; }
        if (t.drag) {
            scroll -= t.dy;
            int by = scroll / CELL_H * 2;              // half a cell of movement scrolls one row
            if (by) {
                int top = s_top + by, max = rows > GROWS ? rows - GROWS : 0;
                scroll -= by * CELL_H / 2.f;
                top = top < 0 ? 0 : top > max ? max : top;
                if (top != s_top) {
                    s_top = top;
                    while (s_sel / GCOLS < s_top) s_sel += GCOLS;
                    while (s_sel / GCOLS >= s_top + GROWS) s_sel -= GCOLS;
                    if (s_sel >= s_files) s_sel = s_files - 1;
                    s_dirty = true;
                }
            }
        } else scroll = 0;
        if (d & BTN_B) { s_screen = S_USERS; s_dirty = true; }
        else if (d & (BTN_L | BTN_R)) { open_tab((s_tab + (d & BTN_R ? 1 : TABS - 1)) % TABS); s_dirty = true; }
        else if (d & BTN_Y) { thumbs_clear(); open_tab(s_tab); s_dirty = true; }
        else if ((d & BTN_X) && s_tab == T_PICTURES) {
            s_received = 0;
            if (!net_open(s_url, sizeof s_url)) s_url[0] = 0;
            s_screen = S_PHONE;
            s_dirty = true;
        } else if ((d & BTN_MINUS) && s_tab != T_PICTURES && s_files) { s_screen = S_DELETE; s_dirty = true; }
        else if ((d & BTN_A) && s_files) {
            char path[PATH_LEN];
            if (s_file[s_sel].kind != E_FILE) { change_folder(); s_dirty = true; break; }
            file_path(s_sel, path, sizeof path);
            open_file(path, s_tab != T_PICTURES, S_FILES);
        }
        break;
    }
    case S_PHONE: {
        static char newest[256];
        if (s_url[0]) {
            int n = net_poll(newest, sizeof newest);
            if (n != s_received || (!n && s_tick % 5 == 0)) s_dirty = true;
            s_received = n;
        }
        if ((d & BTN_A) && s_received) {
            leave_phone();
            snprintf(s_dir, sizeof s_dir, "%s", PICTURE_DIR);
            open_tab(T_PICTURES);
            const char *name = strrchr(newest, '/');
            for (int i = 0; name && i < s_files; i++) if (!strcmp(s_file[i].name, name + 1)) s_sel = i;
            show_selected();
            open_file(newest, false, S_FILES);
        } else if (d & BTN_B) {
            leave_phone();
            if (s_received) snprintf(s_dir, sizeof s_dir, "%s", PICTURE_DIR);
            open_tab(T_PICTURES);
            s_screen = S_FILES;
            s_dirty = true;
        }
        break;
    }
    case S_LOADING:
        if (s_tick % 4 == 0) s_dirty = true;
        break;
    case S_CROP: {
        if (d & BTN_B) { s_screen = S_FILES; s_dirty = true; break; }
        if (d & BTN_A) { render_base(); s_style_from = S_CROP; s_screen = S_STYLE; s_dirty = true; break; }
        Crop was = s_crop;
        bool turned = false;
        if (d & BTN_Y) { turned = image_rotate90(&s_img); backdrop_make(&s_img, &s_back); }
        if (d & BTN_MINUS) { s_back.which = (s_back.which + 1) % BACKS; turned = true; }
        if ((d & BTN_X) || ((d & BTN_Y) && turned)) crop_reset(&s_img, &s_crop);
        // D-pad nudges. The stick also reports direction buttons, so ignore those while it's in use.
        if (in->lx == 0 && in->ly == 0 && in->ry == 0) {
            s_crop.cx += across * s_crop.side / 100;
            s_crop.cy += along * s_crop.side / 100;
        }
        s_crop.cx += in->lx * s_crop.side * .012f;
        s_crop.cy -= in->ly * s_crop.side * .012f;
        s_crop.side *= 1 - .015f * (in->zoom + in->ry);
        if (t.drag) { s_crop.cx -= t.dx * s_crop.side / 448; s_crop.cy -= t.dy * s_crop.side / 448; }
        if (t.pinch) s_crop.side *= t.scale;
        crop_clamp(&s_img, &s_crop);
        bool changed = turned || memcmp(&was, &s_crop, sizeof was);
        // Quick sampling while moving, then one clean pass once it stops.
        if (changed) { crop_preview(1); s_dirty = moving = true; }
        else if (moving) { crop_preview(0); moving = false; s_dirty = true; }
        break;
    }
    case S_STYLE: {
        Row rows[4];
        int n = style_rows(rows);
        bool item_page = (s_page == P_TEXT && s_style.text[0]) || (s_page == P_EMOJI && s_style.emoji);
        if (d & BTN_B) { free(s_raw); s_raw = NULL; s_screen = s_style_from; s_dirty = true; break; }
        if (d & BTN_A) {
            // A styled preset or backup is a new picture. An unstyled one is still stored unchanged.
            if (style_used()) { free(s_raw); s_raw = NULL; }
            s_from = S_STYLE; s_screen = S_CONFIRM; s_dirty = true;
            break;
        }
        if ((d & (BTN_L | BTN_R)) || t.item >= 1000) {
            s_page = t.item >= 1000 ? t.item - 1000 : (s_page + (d & BTN_R ? 1 : PAGES - 1)) % PAGES;
            s_row = 0;
            s_dirty = true;
            break;
        }
        if (d & BTN_X) { style_reset(); restyle(); s_row = 0; s_dirty = true; break; }
        if (d & BTN_Y) {
            if (s_page == P_TEXT) {
                char out[sizeof s_style.text];
                if (plat_ask_text(g_rtl ? "Text for the picture" : tr("Text for the picture"), s_style.text, out, sizeof out))
                    snprintf(s_style.text, sizeof s_style.text, "%s", out);
                decorate();
            } else {
                uint8_t q[6];
                plat_random(q, sizeof q);
                s_style.filter = q[0] % style_count[0];
                s_style.strength = 5 + q[1] % 6;
                s_style.border = 1 + q[2] % (style_count[1] - 1);
                s_style.color = q[3] % style_count[2];
                s_style.size = q[4] % style_count[3];
                if (s_page == P_EMOJI) s_style.emoji = 1 + q[5] % EMOJIS;
                restyle();
            }
            s_dirty = true;
            break;
        }
        if (item_page) {
            float *x = s_page == P_TEXT ? &s_style.tx : &s_style.ex, *y = s_page == P_TEXT ? &s_style.ty : &s_style.ey;
            float dx = in->lx * 2.5f, dy = -in->ly * 2.5f;
            if (in->lx != 0 || in->ly != 0) across = along = 0;
            if (t.drag && t.x >= 944 && t.x < 944 + ICON_SIZE && t.y >= 200 && t.y < 200 + ICON_SIZE) { dx += t.dx; dy += t.dy; }
            if (dx != 0 || dy != 0) { *x = limit(*x + dx); *y = limit(*y + dy); decorate(); s_dirty = true; }
        }
        if (t.item) {
            int part = (t.item - 1) % 4;
            s_row = (t.item - 1) / 4;
            if (!rows[s_row].used) s_row = 0;
            else if (part) step_row(s_row, part == 1 ? -1 : 1);
            s_dirty = true;
        } else if (along) {
            do s_row = (s_row + along + n) % n; while (!rows[s_row].used);
            s_dirty = true;
        } else if (across) step_row(s_row, across);
        break;
    }
    case S_CONFIRM:
        if (d & BTN_B) {
            if (s_from != S_STYLE) { free(s_raw); s_raw = NULL; }
            s_screen = s_from;
            s_dirty = true;
        } else if ((d & BTN_X) && s_from != S_STYLE) { s_style_from = s_from; s_screen = S_STYLE; s_dirty = true; }
        else if ((d & BTN_Y) && !(s_raw && s_tab == T_PRESETS)) {
            size_t len = s_rawlen;
            uint8_t *jpg = s_raw ? s_raw : icon_encode((const uint8_t *)s_out, &len);
            if (jpg) save_preset(jpg, len);
            else snprintf(s_note, sizeof s_note, "%s", tr("Couldn't prepare the picture."));
            if (jpg != s_raw) free(jpg);
            s_dirty = true;
        } else if (d & BTN_A) { s_screen = S_SAVING; s_wait = 4; s_dirty = true; }
        break;
    case S_SAVING:
        // Let this screen reach the display before the console gets busy.
        if (s_wait && !--s_wait) s_want = J_SAVE;
        if (s_tick % 4 == 0) s_dirty = true;
        break;
    case S_DELETE:
        if (d & BTN_X) {
            char path[PATH_LEN];
            int keep = s_sel;
            file_path(s_sel, path, sizeof path);
            if (remove(path)) snprintf(s_note, sizeof s_note, "%s", tr("Couldn't delete it."));
            scan();
            s_sel = keep < s_files ? keep : s_files ? s_files - 1 : 0;
            show_selected();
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
    s_want = J_NONE;
    while (plat_async_busy()) usleep(5000);// never leave while a save is running
    if (s_job.type) job_done();
    if (s_url[0]) leave_phone();
    image_free(&s_img);
    free(s_raw);
    thumbs_clear();
    for (int i = 0; i < MAX_USERS; i++) free(s_icon[i]);
    gfx_exit();
}
