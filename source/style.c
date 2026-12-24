// Filters and borders. No Switch-specific code in here.
#include "app.h"
#include <math.h>
#include <string.h>

const char *const style_filters[] = { "None", "Black and white", "Sepia", "Vivid", "Warm", "Cool",
    "Faded", "Dramatic", "Vignette", "Pixel", "Poster", "Duotone", "Negative" };
const char *const style_borders[] = { "None", "Solid", "Double", "Gradient", "Rainbow", "Glow", "Dots", "Stripes" };
const char *const style_sizes[] = { "Thin", "Medium", "Thick" };
const StyleColor style_colors[] = {
    { "White", 0xffffff }, { "Silver", 0xb4bcc8 }, { "Black", 0x111318 }, { "Red", 0xe5383b },
    { "Orange", 0xff8c1a }, { "Gold", 0xe0b03a }, { "Yellow", 0xffe135 }, { "Green", 0x3ccf5a },
    { "Teal", 0x21d0c3 }, { "Blue", 0x2f7bff }, { "Purple", 0x8e4dff }, { "Pink", 0xff5fb0 },
};
// The far end of the gradient border for each colour above.
static const uint32_t partner[] = { 0x8fb8ff, 0x4a5568, 0x6b7280, 0xff9f1c, 0xff3d81, 0x7a4a10,
    0xff6b35, 0x0fa3b1, 0x3a5bff, 0x9b30ff, 0xff4fa3, 0x7a5cff };
const int style_count[4] = {
    sizeof style_filters / sizeof *style_filters, sizeof style_borders / sizeof *style_borders,
    sizeof style_colors / sizeof *style_colors, sizeof style_sizes / sizeof *style_sizes,
};

typedef struct { float r, g, b; } Rgb;
static float clamp(float v, float lo, float hi) { return v < lo ? lo : v > hi ? hi : v; }
static float luma(Rgb c) { return .299f * c.r + .587f * c.g + .114f * c.b; }
static Rgb mix(Rgb a, Rgb b, float t)
{
    return (Rgb){ a.r + (b.r - a.r) * t, a.g + (b.g - a.g) * t, a.b + (b.b - a.b) * t };
}
static Rgb hex(uint32_t h) { return (Rgb){ h >> 16 & 255, h >> 8 & 255, h & 255 }; }
static Rgb hue(float h)     // h runs from 0 to 1
{
    float t[3];
    for (int i = 0; i < 3; i++) {
        float k = fmodf(h * 6 + (float[]){ 0, 4, 2 }[i], 6);
        t[i] = 255 * (.12f + .88f * clamp(fabsf(k - 3) - 1, 0, 1));
    }
    return (Rgb){ t[0], t[1], t[2] };
}
static Rgb saturate(Rgb c, float s) { float l = luma(c); return mix((Rgb){ l, l, l }, c, s); }
static Rgb contrast(Rgb c, float k)
{
    return (Rgb){ (c.r - 128) * k + 128, (c.g - 128) * k + 128, (c.b - 128) * k + 128 };
}

static Rgb filter(int f, Rgb c, float dist)
{
    float l = luma(c);
    switch (f) {
        case 1: return contrast((Rgb){ l, l, l }, 1.1f);
        case 2: return (Rgb){ l * 1.08f + 14, l * .9f + 8, l * .68f };
        case 3: return contrast(saturate(c, 1.6f), 1.08f);
        case 4: return (Rgb){ c.r * 1.12f + 8, c.g * 1.02f + 2, c.b * .82f };
        case 5: return (Rgb){ c.r * .84f, c.g * 1.0f, c.b * 1.14f + 8 };
        case 6: return mix(saturate(c, .65f), (Rgb){ 214, 202, 206 }, .28f);
        case 7: return contrast(saturate(c, .75f), 1.5f);
        case 8: { float k = 1 - .8f * powf(clamp(dist / 150, 0, 1), 2.6f); return (Rgb){ c.r * k, c.g * k, c.b * k }; }
        case 10: {
            c = saturate(c, 1.35f);
            float q = 255 / 4.f;
            return (Rgb){ roundf(c.r / q) * q, roundf(c.g / q) * q, roundf(c.b / q) * q };
        }
        case 11: {
            float t = l / 255;
            return t < .5f ? mix((Rgb){ 34, 16, 84 }, (Rgb){ 232, 50, 138 }, t * 2)
                           : mix((Rgb){ 232, 50, 138 }, (Rgb){ 255, 226, 148 }, t * 2 - 1);
        }
        case 12: return (Rgb){ 255 - c.r, 255 - c.g, 255 - c.b };
        default: return c;
    }
}

void style_apply(const uint8_t *in, uint8_t *out, const Style *s)
{
    static const int widths[] = { 10, 17, 26 };
    const float R = ICON_SIZE / 2.f, PI = 3.14159265f;
    float w = widths[s->size], inner = R - w;
    Rgb col = hex(style_colors[s->color].rgb), far_col = hex(partner[s->color]);
    Rgb ink = luma(col) > 140 ? hex(0x16181d) : hex(0xffffff);     // shows up on the border colour

    for (int y = 0; y < ICON_SIZE; y++)
        for (int x = 0; x < ICON_SIZE; x++) {
            const uint8_t *p = in + (y * ICON_SIZE + x) * 4;
            float dx = x + .5f - R, dy = y + .5f - R, d = sqrtf(dx * dx + dy * dy);
            Rgb c = { p[0], p[1], p[2] };
            if (s->filter == 9) {                                  // average each 8x8 block
                int bx = x & ~7, by = y & ~7;
                float t[3] = {0};
                for (int j = 0; j < 8; j++)
                    for (int i = 0; i < 8; i++)
                        for (int k = 0; k < 3; k++) t[k] += in[((by + j) * ICON_SIZE + bx + i) * 4 + k];
                c = (Rgb){ t[0] / 64, t[1] / 64, t[2] / 64 };
            } else if (s->filter) c = filter(s->filter, c, d);
            if (s->filter) c = mix((Rgb){ p[0], p[1], p[2] }, c, s->strength / 10.f);
            if (s->contrast) c = contrast(c, 1 + s->contrast * .12f);
            if (s->bright) { float k = s->bright * 14; c = (Rgb){ c.r + k, c.g + k, c.b + k }; }
            c = (Rgb){ clamp(c.r, 0, 255), clamp(c.g, 0, 255), clamp(c.b, 0, 255) };

            // Every border covers the square outside a round window, so it looks right
            // both as a circle (HOME Menu) and as a square (player select).
            float a = clamp(d - inner + .5f, 0, 1);
            Rgb b = col;
            switch (s->border) {
                case 0: a = 0; break;
                case 2: {   // a line, a gap showing the picture, then the solid part
                    float line = w * .22f < 2 ? 2 : w * .22f;
                    float band = clamp(d - inner + .5f, 0, 1) * clamp(inner + line - d + .5f, 0, 1);
                    float solid = clamp(d - (R - w * .5f) + .5f, 0, 1);
                    a = band > solid ? band : solid;
                    break;
                }
                case 3: b = mix(col, far_col, (x + y) / (2.f * (ICON_SIZE - 1))); break;
                case 4: b = hue((atan2f(dy, dx) + PI) / (2 * PI)); break;
                case 5: {
                    float edge = R - w * .35f;
                    a = d >= edge ? 1 : powf(clamp(1 - (edge - d) / (w * 1.7f), 0, 1), 2);
                    float hot = clamp(1 - fabsf(d - edge) / (w * .3f), 0, 1);
                    b = mix(col, (Rgb){ 255, 255, 255 }, .55f * hot);
                    break;
                }
                case 6: {
                    float mid = R - w * .5f, r = w * .24f;
                    int n = (int)(2 * PI * mid / (w * 1.15f));
                    float k = roundf(atan2f(dy, dx) / (2 * PI) * n) * 2 * PI / n;
                    float ex = dx - cosf(k) * mid, ey = dy - sinf(k) * mid;
                    b = mix(col, ink, clamp(r - sqrtf(ex * ex + ey * ey) + .5f, 0, 1));
                    break;
                }
                case 7: {
                    float period = w * 1.3f, t = fmodf((x + y) / 1.41421f, period);
                    float e = t < period / 2 ? t : period - t;      // distance to the stripe edge
                    float on = clamp((t < period / 2 ? e : -e) + .5f, 0, 1);
                    if (period / 2 - t < .5f && t < period / 2) on = clamp(period / 2 - t + .5f, 0, 1);
                    b = mix(mix(col, ink, .55f), col, on);
                    break;
                }
            }
            c = mix(c, b, a);
            uint8_t *o = out + (y * ICON_SIZE + x) * 4;
            o[0] = (uint8_t)(clamp(c.r, 0, 255) + .5f);
            o[1] = (uint8_t)(clamp(c.g, 0, 255) + .5f);
            o[2] = (uint8_t)(clamp(c.b, 0, 255) + .5f);
            o[3] = 255;
        }
}
