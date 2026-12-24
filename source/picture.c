// Loading, cropping and encoding pictures. No Switch-specific code in here.
#include "app.h"
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define STB_IMAGE_IMPLEMENTATION
#define STBI_ONLY_JPEG
#define STBI_ONLY_PNG
#define STBI_ONLY_BMP
#define STBI_ONLY_GIF
#define STBI_MAX_DIMENSIONS 16384
#include "stb_image.h"
#define STB_IMAGE_WRITE_IMPLEMENTATION
#define STBI_WRITE_NO_STDIO
#include "stb_image_write.h"

#define MAX_PIXELS (40u * 1000u * 1000u)
#define WORK_MAX 1600   // larger pictures are shrunk to this after loading

void image_free(Image *im) { free(im->px); memset(im, 0, sizeof *im); }

// Put transparent pictures on white, because JPEG has no transparency.
static void flatten(Image *im)
{
    for (size_t i = 0, n = (size_t)im->w * im->h; i < n; i++) {
        uint8_t *p = im->px + i * 4;
        int a = p[3];
        if (a != 255)
            for (int k = 0; k < 3; k++) p[k] = (p[k] * a + 255 * (255 - a) + 127) / 255;
        p[3] = 255;
    }
}

// Box-filter shrink by a whole factor. If memory is short, keep the original.
static void shrink(Image *im)
{
    int big = im->w > im->h ? im->w : im->h;
    int f = (big + WORK_MAX - 1) / WORK_MAX;
    int small = im->w < im->h ? im->w : im->h;
    while (f > 1 && small / f < ICON_SIZE) f--;
    if (f <= 1) return;
    int w = im->w / f, h = im->h / f;
    uint8_t *d = malloc((size_t)w * h * 4);
    if (!d) return;
    for (int y = 0; y < h; y++)
        for (int x = 0; x < w; x++) {
            uint32_t s[3] = {0};
            for (int j = 0; j < f; j++) {
                const uint8_t *p = im->px + ((size_t)(y * f + j) * im->w + x * f) * 4;
                for (int i = 0; i < f; i++, p += 4) { s[0] += p[0]; s[1] += p[1]; s[2] += p[2]; }
            }
            uint8_t *o = d + ((size_t)y * w + x) * 4;
            for (int k = 0; k < 3; k++) o[k] = s[k] / (f * f);
            o[3] = 255;
        }
    free(im->px);
    im->px = d; im->w = w; im->h = h;
}

bool image_load_mem(const uint8_t *data, size_t len, Image *out)
{
    int n;
    memset(out, 0, sizeof *out);
    out->px = stbi_load_from_memory(data, (int)len, &out->w, &out->h, &n, 4);
    if (!out->px) return false;
    flatten(out);
    return true;
}

// Which way up a phone or camera photo should be shown (EXIF tag 0x112), 1 to 8.
static int exif_orientation(FILE *f)
{
    static const size_t WANT = 65536;
    uint8_t *b = malloc(WANT);
    if (!b) return 1;
    size_t n = fread(b, 1, WANT, f);
    int found = 1;
    for (size_t i = 2; n > 4 && b[0] == 0xFF && b[1] == 0xD8 && i + 4 < n && b[i] == 0xFF && b[i + 1] != 0xDA;) {
        size_t len = b[i + 2] << 8 | b[i + 3], end = i + 2 + len;
        if (len < 2) break;
        if (end > n) end = n;
        if (b[i + 1] == 0xE1 && i + 18 < end && !memcmp(b + i + 4, "Exif\0\0", 6)) {
            const uint8_t *t = b + i + 10;
            size_t tn = end - (i + 10);
            bool le = t[0] == 'I';
#define U16(o) (le ? t[o] | t[(o) + 1] << 8 : t[o] << 8 | t[(o) + 1])
            size_t ifd = le ? (size_t)U16(4) | (size_t)U16(6) << 16 : (size_t)U16(4) << 16 | (size_t)U16(6);
            if (ifd + 2 <= tn)
                for (size_t k = 0, c = U16(ifd); k < c && ifd + 2 + (k + 1) * 12 <= tn; k++) {
                    size_t e = ifd + 2 + k * 12;
                    if (U16(e) == 0x112) found = U16(e + 8);
                }
#undef U16
            break;
        }
        i += 2 + len;
    }
    free(b);
    return found >= 1 && found <= 8 ? found : 1;
}
static void flip_x(Image *im)
{
    uint32_t *p = (uint32_t *)im->px;
    for (int y = 0; y < im->h; y++, p += im->w)
        for (int a = 0, b = im->w - 1; a < b; a++, b--) { uint32_t t = p[a]; p[a] = p[b]; p[b] = t; }
}

const char *image_type(const uint8_t *data, size_t len)
{
    int w, h, n;
    if (len < 16 || !stbi_info_from_memory(data, (int)len, &w, &h, &n) || w < 16 || h < 16
        || (uint64_t)w * h > MAX_PIXELS) return NULL;
    return data[0] == 0xFF ? "jpg" : data[0] == 0x89 ? "png" : data[0] == 'G' ? "gif" : "bmp";
}

bool image_load_file(const char *path, Image *out, const char **err)
{
    int w, h, n;
    memset(out, 0, sizeof *out);
    FILE *f = fopen(path, "rb");
    if (!f) { *err = "The file could not be opened."; return false; }
    if (!stbi_info_from_file(f, &w, &h, &n)) {
        fclose(f); *err = "This isn't a picture the app can read."; return false;
    }
    if (w < 16 || h < 16) { fclose(f); *err = "This picture is too small."; return false; }
    if ((uint64_t)w * h > MAX_PIXELS) { fclose(f); *err = "Too large (the limit is 40 megapixels)."; return false; }
    rewind(f);
    int turn = exif_orientation(f);
    rewind(f);
    out->px = stbi_load_from_file(f, &out->w, &out->h, &n, 4);
    fclose(f);
    if (!out->px) { *err = "The picture is damaged, or memory ran out."; return false; }
    flatten(out);
    shrink(out);
    static const uint8_t quarter[] = { 0, 0, 0, 2, 2, 1, 1, 3, 3 }, mirror[] = { 0, 0, 1, 0, 1, 1, 0, 1, 0 };
    if (mirror[turn]) flip_x(out);
    for (int i = 0; i < quarter[turn]; i++) if (!image_rotate90(out)) break;
    return true;
}

bool image_rotate90(Image *im)
{
    uint32_t *s = (uint32_t *)im->px, *d = malloc((size_t)im->w * im->h * 4);
    if (!d) return false;
    for (int y = 0; y < im->h; y++)
        for (int x = 0; x < im->w; x++)
            d[(size_t)x * im->h + (im->h - 1 - y)] = s[(size_t)y * im->w + x];
    free(s);
    int t = im->w; im->w = im->h; im->h = t;
    im->px = (uint8_t *)d;
    return true;
}

void crop_reset(const Image *im, Crop *c)
{
    c->cx = im->w * .5f; c->cy = im->h * .5f;
    c->side = im->w < im->h ? im->w : im->h;
}

void crop_clamp(const Image *im, Crop *c)
{
    float small = im->w < im->h ? im->w : im->h, big = im->w > im->h ? im->w : im->h;
    float least = small / 8, most = big * 1.25f, r;
    if (least < 16) least = 16;
    if (c->side < least) c->side = least;
    if (c->side > most) c->side = most;
    r = c->side * .5f;
    // Along each axis: cover the frame if the picture is big enough, else stay inside it.
    float x0 = fminf(r, im->w - r), x1 = fmaxf(r, im->w - r), y0 = fminf(r, im->h - r), y1 = fmaxf(r, im->h - r);
    c->cx = fminf(fmaxf(c->cx, x0), x1);
    c->cy = fminf(fmaxf(c->cy, y0), y1);
}

const uint32_t back_colors[BACKS] = { 0, 0xffffff, 0x000000, 0xe5383b, 0xffb01f, 0x3ccf5a, 0x2f7bff, 0x8e4dff, 0xff5fb0 };

void backdrop_make(const Image *im, Backdrop *b)
{
    Crop c;
    int which = b->which;
    static uint8_t t[BLUR * BLUR * 4], u[BLUR * BLUR * 4];
    crop_reset(im, &c);
    crop_render(im, &c, NULL, t, BLUR, 8);
    for (int pass = 0; pass < 4; pass++) {
        for (int y = 0; y < BLUR; y++)
            for (int x = 0; x < BLUR; x++)
                for (int k = 0; k < 3; k++) {
                    int sum = 0, n = 0;
                    for (int j = -1; j <= 1; j++)
                        for (int i = -1; i <= 1; i++)
                            if (x + i >= 0 && x + i < BLUR && y + j >= 0 && y + j < BLUR) { sum += t[((y + j) * BLUR + x + i) * 4 + k]; n++; }
                    u[(y * BLUR + x) * 4 + k] = sum / n;
                }
        memcpy(t, u, sizeof t);
    }
    for (int i = 0; i < BLUR * BLUR; i++) for (int k = 0; k < 3; k++) b->blur[i][k] = t[i * 4 + k] * 4 / 5;
    b->which = which;
}
static void backdrop_at(const Backdrop *b, float u, float v, uint32_t *out)   // u, v from 0 to 1
{
    if (!b || b->which) {
        uint32_t c = b ? back_colors[b->which] : 0;
        out[0] = c >> 16; out[1] = c >> 8 & 255; out[2] = c & 255;
        return;
    }
    float fx = fmaxf(0, u * BLUR - .5f), fy = fmaxf(0, v * BLUR - .5f);
    int x = fx, y = fy, x1 = x < BLUR - 1 ? x + 1 : x, y1 = y < BLUR - 1 ? y + 1 : y;
    fx -= x; fy -= y;
    for (int k = 0; k < 3; k++)
        out[k] = (b->blur[y * BLUR + x][k] * (1 - fx) + b->blur[y * BLUR + x1][k] * fx) * (1 - fy)
               + (b->blur[y1 * BLUR + x][k] * (1 - fx) + b->blur[y1 * BLUR + x1][k] * fx) * fy;
}

// Draw the crop into a size x size RGBA buffer. samples = 0 picks the best quality.
void crop_render(const Image *im, const Crop *c, const Backdrop *back, uint8_t *out, int size, int samples)
{
    float step = c->side / size;
    int n = samples > 0 ? samples : (int)ceilf(step);
    if (n < 1) n = 1;
    if (n > 8) n = 8;
    float sub = step / n, x0 = c->cx - c->side * .5f, y0 = c->cy - c->side * .5f;
    for (int y = 0; y < size; y++)
        for (int x = 0; x < size; x++) {
            uint32_t s[3] = {0}, bg[3];
            backdrop_at(back, (x + .5f) / size, (y + .5f) / size, bg);
            for (int j = 0; j < n; j++) {
                float fy = y0 + y * step + (j + .5f) * sub - .5f;
                bool out_y = fy < -.5f || fy > im->h - .5f;
                if (fy < 0) fy = 0;
                int iy = (int)fy; if (iy > im->h - 1) iy = im->h - 1;
                int iy1 = iy + 1 < im->h ? iy + 1 : iy, wy = (int)((fy - iy) * 256);
                if (wy > 256) wy = 256;
                for (int i = 0; i < n; i++) {
                    float fx = x0 + x * step + (i + .5f) * sub - .5f;
                    if (out_y || fx < -.5f || fx > im->w - .5f) { for (int k = 0; k < 3; k++) s[k] += bg[k]; continue; }
                    if (fx < 0) fx = 0;
                    int ix = (int)fx; if (ix > im->w - 1) ix = im->w - 1;
                    int ix1 = ix + 1 < im->w ? ix + 1 : ix, wx = (int)((fx - ix) * 256);
                    if (wx > 256) wx = 256;
                    const uint8_t *a = im->px + ((size_t)iy * im->w + ix) * 4;
                    const uint8_t *b = im->px + ((size_t)iy * im->w + ix1) * 4;
                    const uint8_t *e = im->px + ((size_t)iy1 * im->w + ix) * 4;
                    const uint8_t *g = im->px + ((size_t)iy1 * im->w + ix1) * 4;
                    for (int k = 0; k < 3; k++)
                        s[k] += ((a[k] * (256 - wx) + b[k] * wx) * (256 - wy)
                               + (e[k] * (256 - wx) + g[k] * wx) * wy) >> 16;
                }
            }
            uint8_t *o = out + ((size_t)y * size + x) * 4;
            for (int k = 0; k < 3; k++) o[k] = s[k] / (n * n);
            o[3] = 255;
        }
}

// Pictures that are already in the console's format can be stored byte for byte.
bool icon_is_ready(const uint8_t *p, size_t len)
{
    if (len < 4 || len > ICON_MAX_BYTES || p[0] != 0xFF || p[1] != 0xD8) return false;
    for (size_t i = 2; i + 9 < len && p[i] == 0xFF; i += 2 + (p[i + 2] << 8 | p[i + 3])) {
        int m = p[i + 1];
        if (m == 0xC0) return (p[i + 5] << 8 | p[i + 6]) == ICON_SIZE && (p[i + 7] << 8 | p[i + 8]) == ICON_SIZE;
        if (m == 0xDA || (m > 0xC0 && m < 0xD0 && m != 0xC4 && m != 0xC8 && m != 0xCC)) return false;
    }
    return false;
}

typedef struct { uint8_t *p; size_t len, cap; bool bad; } Buf;
static void buf_write(void *ctx, void *data, int n)
{
    Buf *b = ctx;
    if (b->bad || b->len + n > b->cap) { b->bad = true; return; }
    memcpy(b->p + b->len, data, n);
    b->len += n;
}

uint8_t *icon_encode(const uint8_t *rgba, size_t *len)
{
    Buf b = { malloc(ICON_MAX_BYTES), 0, ICON_MAX_BYTES, false };
    if (!b.p) return NULL;
    // stb writes baseline JPEGs, which is what the console needs. At 90 and
    // below it also uses 4:2:0 colour, like the console's own pictures.
    for (int q = 90; q >= 40; q -= 10) {
        b.len = 0; b.bad = false;
        if (stbi_write_jpg_to_func(buf_write, &b, ICON_SIZE, ICON_SIZE, 4, rgba, q) && !b.bad) {
            *len = b.len;
            return b.p;
        }
    }
    free(b.p);
    return NULL;
}
