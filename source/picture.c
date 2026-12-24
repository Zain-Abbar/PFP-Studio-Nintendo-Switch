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
    out->px = stbi_load_from_file(f, &out->w, &out->h, &n, 4);
    fclose(f);
    if (!out->px) { *err = "The picture is damaged, or memory ran out."; return false; }
    flatten(out);
    shrink(out);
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
    float most = im->w < im->h ? im->w : im->h, least = most / 8;
    if (least < 16) least = 16;
    if (c->side < least) c->side = least;
    if (c->side > most) c->side = most;
    float r = c->side * .5f;
    if (c->cx < r) c->cx = r;
    if (c->cy < r) c->cy = r;
    if (c->cx > im->w - r) c->cx = im->w - r;
    if (c->cy > im->h - r) c->cy = im->h - r;
}

// Draw the crop into a size x size RGBA buffer. samples = 0 picks the best quality.
void crop_render(const Image *im, const Crop *c, uint8_t *out, int size, int samples)
{
    float step = c->side / size;
    int n = samples > 0 ? samples : (int)ceilf(step);
    if (n < 1) n = 1;
    if (n > 8) n = 8;
    float sub = step / n, x0 = c->cx - c->side * .5f, y0 = c->cy - c->side * .5f;
    for (int y = 0; y < size; y++)
        for (int x = 0; x < size; x++) {
            uint32_t s[3] = {0};
            for (int j = 0; j < n; j++) {
                float fy = y0 + y * step + (j + .5f) * sub - .5f;
                if (fy < 0) fy = 0;
                int iy = (int)fy; if (iy > im->h - 1) iy = im->h - 1;
                int iy1 = iy + 1 < im->h ? iy + 1 : iy, wy = (int)((fy - iy) * 256);
                if (wy > 256) wy = 256;
                for (int i = 0; i < n; i++) {
                    float fx = x0 + x * step + (i + .5f) * sub - .5f;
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
