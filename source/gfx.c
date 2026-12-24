// Software drawing: shapes, pictures, text (Arabic included) and emoji.
#include "app.h"
#include <math.h>
#include <stdlib.h>
#include <string.h>
#define STB_TRUETYPE_IMPLEMENTATION
#define STBTT_STATIC
#pragma GCC diagnostic push
#pragma GCC diagnostic ignored "-Wunused-function"
#include "stb_truetype.h"
#pragma GCC diagnostic pop

extern const uint8_t asset_arabic[], asset_emoji[], asset_emoji_end[];

uint32_t g_canvas[SCREEN_W * SCREEN_H];
bool g_rtl;
static uint32_t *s_px = g_canvas;
static int s_w = SCREEN_W, s_h = SCREEN_H;

void gfx_target(uint32_t *px, int w, int h)
{
    s_px = px ? px : g_canvas;
    s_w = px ? w : SCREEN_W;
    s_h = px ? h : SCREEN_H;
}
int gfx_flip(int x, int w) { return g_rtl && s_px == g_canvas ? SCREEN_W - x - w : x; }

void blend(int x, int y, uint32_t c, int a)
{
    if (a <= 0 || (unsigned)x >= (unsigned)s_w || (unsigned)y >= (unsigned)s_h) return;
    uint32_t *p = &s_px[y * s_w + x], d = *p;
    if (a >= 255) { *p = c | 0xFF000000u; return; }
    uint32_t rb = ((c & 0xFF00FF) * a + (d & 0xFF00FF) * (255 - a)) >> 8 & 0xFF00FF;
    uint32_t g = ((c & 0xFF00) * a + (d & 0xFF00) * (255 - a)) >> 8 & 0xFF00;
    *p = 0xFF000000u | rb | g;
}
// Coverage (0..255) of a pixel inside a rounded rectangle.
int cover(int x, int y, int w, int h, float r)
{
    float dx = fabsf(x + .5f - w * .5f) - (w * .5f - r), dy = fabsf(y + .5f - h * .5f) - (h * .5f - r);
    if (dx <= 0 && dy <= 0) return 255;
    float d = (dx > 0 && dy > 0 ? sqrtf(dx * dx + dy * dy) : dx > dy ? dx : dy) - r;
    return d <= -.5f ? 255 : d >= .5f ? 0 : (int)((.5f - d) * 255);
}
void rrect(int x, int y, int w, int h, float r, uint32_t c, int alpha)
{
    x = gfx_flip(x, w);
    for (int j = 0; j < h; j++)
        for (int i = 0; i < w; i++) blend(x + i, y + j, c, cover(i, j, w, h, r) * alpha / 255);
}
void arrow(int x, int cy, int size, uint32_t c)
{
    int n = abs(size);
    x = gfx_flip(x, n);
    bool right = (size > 0) != (g_rtl && s_px == g_canvas);
    for (int i = 0; i < n; i++) {
        int half = right ? n - 1 - i : i;
        for (int j = -half; j <= half; j++) blend(x + i, cy + j, c, abs(j) == half ? 140 : 255);
    }
}
void picture(int x, int y, int size, const uint8_t *rgba, float r)
{
    x = gfx_flip(x, size);
    for (int j = 0; j < size; j++)
        for (int i = 0; i < size; i++) {
            uint32_t c;
            memcpy(&c, rgba + ((size_t)j * size + i) * 4, 4);
            blend(x + i, y + j, c, cover(i, j, size, size, r));
        }
}

// ---- text ------------------------------------------------------------------
static stbtt_fontinfo s_font[8];
static int s_fonts, s_arabic = -1;
typedef struct { uint32_t cp; int size, w, h, xo, yo; float adv; uint8_t *bmp; bool used; } Glyph;
#define GLYPHS 2048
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
static bool is_arabic(uint32_t c) { return (c >= 0x600 && c < 0x780) || (c >= 0xFB50 && c < 0xFE00) || (c >= 0xFE70 && c < 0xFEFF); }

static Glyph *glyph(uint32_t cp, int size)
{
    Glyph *g = &s_glyph[(cp * 31 + size) % GLYPHS];
    if (g->used && g->cp == cp && g->size == size) return g;
    if (g->bmp) stbtt_FreeBitmap(g->bmp, NULL);
    *g = (Glyph){ .cp = cp, .size = size, .used = true };
    if (!s_fonts) return g;
    int f = 0, idx = 0;
    if (s_arabic >= 0 && is_arabic(cp)) idx = stbtt_FindGlyphIndex(&s_font[f = s_arabic], cp);
    for (int i = 0; i < s_fonts && !idx; i++) if ((idx = stbtt_FindGlyphIndex(&s_font[i], cp))) f = i;
    if (!idx) f = 0;
    // The Arabic font leaves more room above and below, so it needs a larger scale to match.
    float sc = stbtt_ScaleForPixelHeight(&s_font[f], size * (f == s_arabic ? 1.75f : 1));
    int adv, lsb;
    stbtt_GetGlyphHMetrics(&s_font[f], idx, &adv, &lsb);
    g->adv = adv * sc;
    g->bmp = stbtt_GetGlyphBitmap(&s_font[f], sc, sc, idx, &g->w, &g->h, &g->xo, &g->yo);
    return g;
}

// Arabic letters change shape depending on their neighbours. These are the first
// (isolated) shapes for U+0621..U+064A; the final, initial and medial ones follow it.
static const uint16_t FORMS[] = {
    0xFE80, 0xFE81, 0xFE83, 0xFE85, 0xFE87, 0xFE89, 0xFE8D, 0xFE8F, 0xFE93, 0xFE95, 0xFE99, 0xFE9D, 0xFEA1, 0xFEA5,
    0xFEA9, 0xFEAB, 0xFEAD, 0xFEAF, 0xFEB1, 0xFEB5, 0xFEB9, 0xFEBD, 0xFEC1, 0xFEC5, 0xFEC9, 0xFECD, 0, 0, 0, 0, 0,
    0x640, 0xFED1, 0xFED5, 0xFED9, 0xFEDD, 0xFEE1, 0xFEE5, 0xFEE9, 0xFEED, 0xFEEF, 0xFEF1,
};
static int join(uint32_t c)      // 0 never joins, 1 joins the letter before it, 2 joins both sides
{
    if (c < 0x621 || c > 0x64A || !FORMS[c - 0x621] || c == 0x621) return 0;
    if ((c >= 0x622 && c <= 0x625) || c == 0x627 || c == 0x629 || (c >= 0x62F && c <= 0x632) || c == 0x648 || c == 0x649) return 1;
    return 2;
}
#define MAXCH 512
// Turn a string into glyphs in the order they appear on screen, left to right.
static int shape(const char *s, uint32_t *out)
{
    static uint32_t in[MAXCH], sh[MAXCH];
    int n = 0, m = 0;
    bool rtl = false;
    while (*s && n < MAXCH) {
        uint32_t c = utf8(&s);
        if ((c >= 0x64B && c <= 0x65F) || c == 0x200E || c == 0x200F || c == 0xFE0F) continue;   // vowel and direction marks
        if (is_arabic(c)) rtl = true;
        in[n++] = c;
    }
    if (!rtl) { memcpy(out, in, n * sizeof *in); return n; }
    for (int i = 0; i < n; i++) {
        uint32_t c = in[i];
        int j = join(c);
        bool prev = i > 0 && j && join(in[i - 1]) == 2, next = i + 1 < n && j == 2 && join(in[i + 1]);
        if (c == 0x644 && next) {                                                   // lam + alef is one glyph
            uint32_t a = in[i + 1], lig = a == 0x622 ? 0xFEF5 : a == 0x623 ? 0xFEF7 : a == 0x625 ? 0xFEF9 : a == 0x627 ? 0xFEFB : 0;
            if (lig) { sh[m++] = lig + prev; i++; continue; }
        }
        if (c >= 0x621 && c <= 0x64A && c != 0x640 && FORMS[c - 0x621])
            c = FORMS[c - 0x621] + (prev && next ? 3 : next ? 2 : prev ? 1 : 0);
        sh[m++] = c;
    }
    // Lay the line out right to left, keeping Latin words and numbers readable.
#define LTR(c) (((c) >= 0x660 && (c) <= 0x669) || (!is_arabic(c) && ((c) >= 0x80 || ((c) >= '0' && (c) <= '9') || ((c) >= 'A' && (c) <= 'Z') || ((c) >= 'a' && (c) <= 'z') || (c) == '%')))
    int o = 0;
    for (int i = m - 1; i >= 0;) {
        if (!LTR(sh[i])) {
            uint32_t c = sh[i--];
            out[o++] = c == '(' ? ')' : c == ')' ? '(' : c == '<' ? '>' : c == '>' ? '<' : c;
            continue;
        }
        int a = i;                       // extend back over the whole left-to-right run
        for (int k = i; k >= 0 && (LTR(sh[k]) || !is_arabic(sh[k])); k--) if (LTR(sh[k])) a = k;
        for (int k = a; k <= i; k++) out[o++] = sh[k];
        i = a - 1;
    }
    return o;
}
float text_w(const char *s, int size)
{
    uint32_t g[MAXCH];
    float w = 0;
    for (int i = 0, n = shape(s, g); i < n; i++) w += glyph(g[i], size)->adv;
    return w;
}
// y is the baseline. Text wider than maxw (if > 0) is cut short and ends in "...".
// x is the edge the text starts from, which is the right edge in a mirrored layout.
float text(float x, int y, int size, uint32_t c, int maxw, const char *s)
{
    uint32_t g[MAXCH];
    char cut[600];
    float w = text_w(s, size);
    if (maxw > 0 && w > maxw) {
        size_t n = strlen(s);
        if (n > sizeof cut - 4) n = sizeof cut - 4;
        memcpy(cut, s, n);
        do {
            while (n && ((uint8_t)cut[n - 1] & 0xC0) == 0x80) n--;
            if (n) n--;
            strcpy(cut + n, "...");
            w = text_w(cut, size);
        } while (n && w > maxw);
        s = cut;
    }
    float at = g_rtl && s_px == g_canvas ? SCREEN_W - x - w : x;
    for (int i = 0, n = shape(s, g); i < n; i++) {
        Glyph *k = glyph(g[i], size);
        int gx = (int)floorf(at + .5f) + k->xo;
        if (k->bmp)
            for (int j = 0; j < k->h; j++)
                for (int q = 0; q < k->w; q++) blend(gx + q, y + k->yo + j, c, k->bmp[j * k->w + q]);
        at += k->adv;
    }
    return x + w;
}
void text_mid(int cx, int y, int size, uint32_t c, int maxw, const char *s)
{
    float w = text_w(s, size);
    if (maxw > 0 && w > maxw) w = maxw;
    text(cx - w / 2, y, size, c, maxw, s);
}

// ---- emoji -----------------------------------------------------------------
unsigned char *stbi_load_from_memory(const unsigned char *, int, int *, int *, int *, int);
static uint8_t *s_emoji;
#define CELL 72
#define COLS 8
void emoji(int which, float cx, float cy, float size)
{
    int w, h, n;
    if (!s_emoji) s_emoji = stbi_load_from_memory(asset_emoji, asset_emoji_end - asset_emoji, &w, &h, &n, 4);
    if (!s_emoji || which < 1 || which > EMOJIS || size < 1) return;
    if (g_rtl && s_px == g_canvas) cx = SCREEN_W - cx;
    const uint8_t *cell = s_emoji + ((which - 1) / COLS * CELL * COLS * CELL + (which - 1) % COLS * CELL) * 4;
    int x0 = floorf(cx - size / 2), y0 = floorf(cy - size / 2), q = 3;
    for (int y = y0; y <= y0 + size + 1; y++)
        for (int x = x0; x <= x0 + size + 1; x++) {
            float s[4] = {0};
            for (int j = 0; j < q; j++)
                for (int i = 0; i < q; i++) {
                    float u = (x + (i + .5f) / q - (cx - size / 2)) / size * CELL - .5f;
                    float v = (y + (j + .5f) / q - (cy - size / 2)) / size * CELL - .5f;
                    if (u <= -1 || v <= -1 || u >= CELL || v >= CELL) continue;
                    int iu = floorf(u), iv = floorf(v);
                    for (int b = 0; b < 2; b++)
                        for (int a = 0; a < 2; a++) {
                            int pu = iu + a, pv = iv + b;
                            if (pu < 0 || pv < 0 || pu >= CELL || pv >= CELL) continue;
                            const uint8_t *p = cell + (pv * CELL * COLS + pu) * 4;
                            float k = (a ? u - iu : 1 - u + iu) * (b ? v - iv : 1 - v + iv) * p[3] / 255.f;
                            s[0] += p[0] * k; s[1] += p[1] * k; s[2] += p[2] * k; s[3] += k;
                        }
                }
            if (s[3] <= 0) continue;
            uint32_t c = 0xFF000000u | (uint32_t)(s[2] / s[3]) << 16 | (uint32_t)(s[1] / s[3]) << 8 | (uint32_t)(s[0] / s[3]);
            blend(x, y, c, (int)(s[3] / (q * q) * 255 + .5f));
        }
}

void gfx_init(void)
{
    const uint8_t *fonts[6];
    int n = plat_fonts(fonts, 6);
    for (int i = 0; i < n; i++)
        if (stbtt_InitFont(&s_font[s_fonts], fonts[i], stbtt_GetFontOffsetForIndex(fonts[i], 0))) s_fonts++;
    if (stbtt_InitFont(&s_font[s_fonts], asset_arabic, 0)) s_arabic = s_fonts++;
}
void gfx_exit(void)
{
    for (int i = 0; i < GLYPHS; i++) if (s_glyph[i].bmp) stbtt_FreeBitmap(s_glyph[i].bmp, NULL);
    free(s_emoji);
}
