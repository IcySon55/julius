#include "image.h"

#include "core/log.h"
#include "graphics/font.h"
#include "graphics/graphics.h"
#include "graphics/screen.h"
#include <string.h>

#ifdef __3DS__
// FONT_MEDIUM_GREEN reuses FONT_NORMAL_GREEN's glyph bitmaps but draws them at
// a smaller size so bottom-screen dialogs fit more text. The axes scale
// independently: the bottom screen scrolls vertically but is width-constrained,
// so the font squeezes width only — full-height letters stay legible while
// more characters fit per line. The scale percents live in the font
// definition (font_definition_for(FONT_MEDIUM_GREEN)->x/y_scale_percent),
// shared with the text pipeline's measurement, so draw and layout can never
// drift out of sync. Glyph data in main_data is either raw 32-bit color_t
// pixels or an RLE stream (control byte per run; 255 = skip-next transparent
// run), depending on the glyph's is_fully_compressed flag — the same split
// image_draw_letter()'s normal path uses. Decoding here first lets the
// downscale see a real pixel grid.
//
// The green font's Latin glyphs are opaque bitmaps (top byte 0) whose emboss
// — stroke, highlight and panel background — is baked into the RGB; only the
// multibyte glyphs store a coverage mask in the top byte. The downscale
// therefore resamples a *coverage* field by footprint (see
// medium_green_sample_coverage) and replays the desktop's two-pass render at
// scale (light highlight offset +1,+1, then the dark stroke on top, colors
// chosen at draw time — the multibyte draw calls). The resampled glyph is
// cached per letter as coverage<<24 pixels, the same format the multibyte
// blitters consume, so each glyph is resampled once instead of every frame.
#define MEDIUM_GREEN_CACHE_SIZE 32

// Largest glyph this can decode (width * height); all font glyphs fit
// (measured max 15x14 for Latin; multibyte glyphs are <= 16x16).
#define MEDIUM_GREEN_MAX_PIXELS 512

#define COMPONENT(c, shift) ((c >> shift) & 0xff)
#define MIX_RB(src, dst, alpha) ((((src & 0xff00ff) * alpha + (dst & 0xff00ff) * (256 - alpha)) >> 8) & 0xff00ff)
#define MIX_G(src, dst, alpha) ((((src & 0x00ff00) * alpha + (dst & 0x00ff00) * (256 - alpha)) >> 8) & 0x00ff00)

// Source-column range [lo, hi) that output column ox covers. floor() bounds
// partition the source columns between neighbouring output pixels — each
// source column belongs to exactly one of them — so a 1px stem can never be
// painted into two output columns and thicken the glyph. The hi > lo guard
// only matters if a glyph is ever upscaled, where a footprint is under one
// source column wide.
static void medium_green_footprint(int o, int out_size, int src_size, int *lo, int *hi)
{
    *lo = o * src_size / out_size;
    *hi = (o + 1) * src_size / out_size;
    if (*hi <= *lo) {
        *hi = *lo + 1;
    }
}

// Stroke coverage (0..255) of the glyph at one output pixel: the STRONGEST
// coverage of any source pixel inside its footprint, not a weighted mean of
// that footprint.
//
// These glyphs are pixel art whose vertical stems are a single source pixel
// wide, and averaging is the wrong filter for that: a partially covered stem
// is spread over two output columns at partial strength, which is what made
// the 69% variant read as light-gray mush (mean coverage 76/255 against 91
// unscaled). Keeping the darkest covered source pixel holds a stem to one
// output column at the parent font's full stroke strength, so the squeezed
// font is skinny but keeps its weight at every scale (90/255 at 69%, 92 at
// 89%), and the sub-pixel remainder still decides which of two straddled
// columns wins, so stems land where they belong instead of drifting.
//
// Counters — the enclosed holes in a, e, g — survive because an output pixel
// only gains ink from a source pixel inside its own footprint that actually
// carries stroke: nothing is dilated into an empty footprint. And since only
// the x axis is squeezed, the y footprint is exactly one source row, so the
// vertical profile of every stroke is copied 1:1 rather than resampled.
//
// The green font's Latin glyphs are opaque RGB bitmaps whose panel-colored
// background and emboss highlight are baked in alongside the ~12-60 luma
// stroke — opacity alone does NOT mark stroke, counting every opaque pixel
// would resample a solid rectangle of the glyph's bounding box. Instead each
// pixel's coverage is ramped from its luminance ((3R + 6G + B) / 10): solidly
// dark stroke pixels count fully, panel background and highlights count
// zero, and the art's own antialiased edges blend linearly between. The
// multibyte glyphs carry their coverage in the top byte with RGB zeroed;
// those bypass the ramp.
#define MEDIUM_GREEN_LUMA_STROKE 60  // at or below: full coverage
#define MEDIUM_GREEN_LUMA_BG 110     // at or above: no coverage
// The white font's strokes are the inverse: near-white on a transparent key,
// with the dark emboss shadow re-drawn by the two-pass render below (so it
// must count as no coverage).
#define MEDIUM_WHITE_LUMA_STROKE 200 // at or above: full coverage
#define MEDIUM_WHITE_LUMA_BG 140     // at or below: no coverage

static int medium_green_pixel_coverage(color_t pixel, int light_stroke)
{
    if (pixel == COLOR_SG2_TRANSPARENT) {
        return 0;
    }
    int cov = (pixel >> 24) & 0xff;
    if (cov > 0) {
        return cov; // Multibyte form: the top byte is the coverage itself
    }
    const int r = (pixel >> 16) & 0xff;
    const int g = (pixel >> 8) & 0xff;
    const int bl = pixel & 0xff;
    const int luma = (3 * r + 6 * g + bl) / 10;
    if (light_stroke) {
        if (luma >= MEDIUM_WHITE_LUMA_STROKE) {
            return 255;
        }
        if (luma <= MEDIUM_WHITE_LUMA_BG) {
            return 0;
        }
        return (luma - MEDIUM_WHITE_LUMA_BG) * 255 /
            (MEDIUM_WHITE_LUMA_STROKE - MEDIUM_WHITE_LUMA_BG);
    }
    if (luma <= MEDIUM_GREEN_LUMA_STROKE) {
        return 255;
    }
    if (luma >= MEDIUM_GREEN_LUMA_BG) {
        return 0;
    }
    return (MEDIUM_GREEN_LUMA_BG - luma) * 255 /
        (MEDIUM_GREEN_LUMA_BG - MEDIUM_GREEN_LUMA_STROKE);
}

static int medium_green_sample_coverage(const color_t *grid, int sw, int sh,
    int ox, int oy, int out_w, int out_h, int light_stroke)
{
    int x_lo, x_hi, y_lo, y_hi;
    medium_green_footprint(ox, out_w, sw, &x_lo, &x_hi);
    medium_green_footprint(oy, out_h, sh, &y_lo, &y_hi);
    if (x_hi > sw) {
        x_hi = sw;
    }
    if (y_hi > sh) {
        y_hi = sh;
    }
    int best = 0;
    for (int y = y_lo; y < y_hi; y++) {
        for (int x = x_lo; x < x_hi; x++) {
            const int cov = medium_green_pixel_coverage(grid[y * sw + x], light_stroke);
            if (cov > best) {
                best = cov;
            }
        }
    }
    return best;
}

// One cached, pre-scaled glyph: the coverage field of the source glyph
// resampled by footprint, stored as coverage<<24 pixels (the format the
// multibyte blitters consume), with COLOR_SG2_TRANSPARENT for zero coverage.
// Resampling happens once per letter instead of once per pixel per frame.
typedef struct {
    int letter_id;          // -1 when the slot is free
    const color_t *source;  // source glyph data the entry was built from
    int x_scale;
    int y_scale;
    int width;
    int height;
    color_t pixels[MEDIUM_GREEN_MAX_PIXELS];
} medium_green_scaled_glyph;

static medium_green_scaled_glyph medium_green_cache[MEDIUM_GREEN_CACHE_SIZE];

static int medium_green_next_slot;

// The pre-scaled glyph for one letter, or 0 when it cannot fit the cache
// buffer. Cache entries are validated against the source data pointer and
// the scale percents, so a font reload (new glyph buffers) simply misses.
static const medium_green_scaled_glyph *medium_green_prescaled(
    int letter_id, const image *img, const color_t *data, int x_scale, int y_scale,
    int light_stroke)
{
    // Round to the nearest integer pixel so a glyph keeps its true width as
    // long as that is the closest fit; text.c measures advances the same way.
    int out_w = (img->width * x_scale + 50) / 100;
    int out_h = (img->height * y_scale + 50) / 100;
    if (out_w < 1 || out_h < 1 ||
        out_w * out_h > MEDIUM_GREEN_MAX_PIXELS ||
        img->width * img->height > MEDIUM_GREEN_MAX_PIXELS) {
        return 0;
    }

    for (int i = 0; i < MEDIUM_GREEN_CACHE_SIZE; i++) {
        const medium_green_scaled_glyph *g = &medium_green_cache[i];
        if (g->letter_id == letter_id && g->source == data &&
            g->x_scale == x_scale && g->y_scale == y_scale) {
            return g;
        }
    }

    // Decode the source glyph into a plain pixel grid, matching
    // convert_image()'s stored forms: raw pixels, or RLE runs of (control,
    // pixels | 255, skip).
    color_t grid[MEDIUM_GREEN_MAX_PIXELS];
    const color_t *src_grid = data;
    int total_pixels = img->width * img->height;
    if (img->draw.is_fully_compressed) {
        for (int i = 0; i < total_pixels; i++) {
            grid[i] = COLOR_SG2_TRANSPARENT;
        }
        // The stream interleaves control bytes with pixels (convert_compressed's
        // in-memory form), so its entry count is unrelated to width*height —
        // the row/x structure alone bounds it, like draw_compressed().
        const color_t *src = data;
        for (int row = 0; row < img->height; row++) {
            int xp = 0;
            while (xp < img->width) {
                color_t run = *src++;
                if (run == 255) {
                    xp += *src++;
                } else {
                    for (int i = 0; i < run; i++, xp++) {
                        if (xp < img->width) {
                            grid[row * img->width + xp] = *src;
                        }
                        src++;
                    }
                }
            }
        }
        src_grid = grid;
    }

    // Reuse the oldest/first candidate slot.
    medium_green_scaled_glyph *slot = &medium_green_cache[medium_green_next_slot];
    medium_green_next_slot = (medium_green_next_slot + 1) % MEDIUM_GREEN_CACHE_SIZE;

    int idx = 0;
    for (int oy = 0; oy < out_h; oy++) {
        for (int ox = 0; ox < out_w; ox++, idx++) {
            int cov = medium_green_sample_coverage(
                src_grid, img->width, img->height, ox, oy, out_w, out_h,
                light_stroke);
            slot->pixels[idx] = cov > 0 ? (color_t)(cov << 24) : COLOR_SG2_TRANSPARENT;
        }
    }
    slot->letter_id = letter_id;
    slot->source = data;
    slot->x_scale = x_scale;
    slot->y_scale = y_scale;
    slot->width = out_w;
    slot->height = out_h;
    return slot;
}
#endif

#define FOOTPRINT_WIDTH 58
#define FOOTPRINT_HEIGHT 30

typedef enum {
    DRAW_TYPE_SET,
    DRAW_TYPE_AND,
    DRAW_TYPE_NONE,
    DRAW_TYPE_BLEND,
    DRAW_TYPE_BLEND_ALPHA
} draw_type;

static const int FOOTPRINT_X_START_PER_HEIGHT[] = {
    28, 26, 24, 22, 20, 18, 16, 14, 12, 10, 8, 6, 4, 2, 0,
    0, 2, 4, 6, 8, 10, 12, 14, 16, 18, 20, 22, 24, 26, 28
};

static const int FOOTPRINT_OFFSET_PER_HEIGHT[] = {
    0, 2, 8, 18, 32, 50, 72, 98, 128, 162, 200, 242, 288, 338, 392, 450,
    508, 562, 612, 658, 700, 738, 772, 802, 828, 850, 868, 882, 892, 898
};

static void draw_uncompressed(
    const image *img, const color_t *data, int x_offset, int y_offset, color_t color, draw_type type)
{
    const clip_info *clip = graphics_get_clip_info(x_offset, y_offset, img->width, img->height);
    if (!clip->is_visible) {
        return;
    }
    data += img->width * clip->clipped_pixels_top;
    for (int y = clip->clipped_pixels_top; y < img->height - clip->clipped_pixels_bottom; y++) {
        data += clip->clipped_pixels_left;
        color_t *dst = graphics_get_pixel(x_offset + clip->clipped_pixels_left, y_offset + y);
        int x_max = img->width - clip->clipped_pixels_right;
        if (type == DRAW_TYPE_NONE) {
            if (img->draw.type == IMAGE_TYPE_WITH_TRANSPARENCY || img->draw.is_external) { // can be transparent
                for (int x = clip->clipped_pixels_left; x < x_max; x++, dst++) {
                    if (*data != COLOR_SG2_TRANSPARENT) {
                        *dst = *data;
                    }
                    data++;
                }
            } else {
                int num_pixels = x_max - clip->clipped_pixels_left;
                memcpy(dst, data, num_pixels * sizeof(color_t));
                data += num_pixels;
            }
        } else if (type == DRAW_TYPE_SET) {
            for (int x = clip->clipped_pixels_left; x < x_max; x++, dst++) {
                if (*data != COLOR_SG2_TRANSPARENT) {
                    *dst = color;
                }
                data++;
            }
        } else if (type == DRAW_TYPE_AND) {
            for (int x = clip->clipped_pixels_left; x < x_max; x++, dst++) {
                if (*data != COLOR_SG2_TRANSPARENT) {
                    *dst = *data & color;
                }
                data++;
            }
        } else if (type == DRAW_TYPE_BLEND) {
            for (int x = clip->clipped_pixels_left; x < x_max; x++, dst++) {
                if (*data != COLOR_SG2_TRANSPARENT) {
                    *dst &= color;
                }
                data++;
            }
        } else if (type == DRAW_TYPE_BLEND_ALPHA) {
            for (int x = clip->clipped_pixels_left; x < x_max; x++, dst++) {
                if (*data != COLOR_SG2_TRANSPARENT) {
                    color_t alpha = COMPONENT(*data, 24);
                    if (alpha == 255) {
                        *dst = color;
                    } else {
                        color_t s = color;
                        color_t d = *dst;
                        *dst = MIX_RB(s, d, alpha) | MIX_G(s, d, alpha);
                    }
                }
                data++;
            }
        }
        data += clip->clipped_pixels_right;
    }
}

static void draw_compressed(const image *img, const color_t *data, int x_offset, int y_offset, int height)
{
    const clip_info *clip = graphics_get_clip_info(x_offset, y_offset, img->width, height);
    if (!clip->is_visible) {
        return;
    }
    int unclipped = clip->clip_x == CLIP_NONE;

    for (int y = 0; y < height - clip->clipped_pixels_bottom; y++) {
        int x = 0;
        while (x < img->width) {
            color_t b = *data;
            data++;
            if (b == 255) {
                // transparent pixels to skip
                x += *data;
                data++;
            } else if (y < clip->clipped_pixels_top) {
                data += b;
                x += b;
            } else {
                // number of concrete pixels
                const color_t *pixels = data;
                data += b;
                color_t *dst = graphics_get_pixel(x_offset + x, y_offset + y);
                if (unclipped) {
                    x += b;
                    memcpy(dst, pixels, b * sizeof(color_t));
                } else {
                    while (b) {
                        if (x >= clip->clipped_pixels_left && x < img->width - clip->clipped_pixels_right) {
                            *dst = *pixels;
                        }
                        dst++;
                        x++;
                        pixels++;
                        b--;
                    }
                }
            }
        }
    }
}

static void draw_compressed_set(
    const image *img, const color_t *data, int x_offset, int y_offset, int height, color_t color)
{
    const clip_info *clip = graphics_get_clip_info(x_offset, y_offset, img->width, height);
    if (!clip->is_visible) {
        return;
    }
    int unclipped = clip->clip_x == CLIP_NONE;

    for (int y = 0; y < height - clip->clipped_pixels_bottom; y++) {
        int x = 0;
        while (x < img->width) {
            color_t b = *data;
            data++;
            if (b == 255) {
                // transparent pixels to skip
                x += *data;
                data++;
            } else if (y < clip->clipped_pixels_top) {
                data += b;
                x += b;
            } else {
                data += b;
                color_t *dst = graphics_get_pixel(x_offset + x, y_offset + y);
                if (unclipped) {
                    x += b;
                    while (b) {
                        *dst = color;
                        dst++;
                        b--;
                    }
                } else {
                    while (b) {
                        if (x >= clip->clipped_pixels_left && x < img->width - clip->clipped_pixels_right) {
                            *dst = color;
                        }
                        dst++;
                        x++;
                        b--;
                    }
                }
            }
        }
    }
}

static void draw_compressed_and(
    const image *img, const color_t *data, int x_offset, int y_offset, int height, color_t color)
{
    const clip_info *clip = graphics_get_clip_info(x_offset, y_offset, img->width, height);
    if (!clip->is_visible) {
        return;
    }
    int unclipped = clip->clip_x == CLIP_NONE;

    for (int y = 0; y < height - clip->clipped_pixels_bottom; y++) {
        int x = 0;
        while (x < img->width) {
            color_t b = *data;
            data++;
            if (b == 255) {
                // transparent pixels to skip
                x += *data;
                data++;
            } else if (y < clip->clipped_pixels_top) {
                data += b;
                x += b;
            } else {
                // number of concrete pixels
                const color_t *pixels = data;
                data += b;
                color_t *dst = graphics_get_pixel(x_offset + x, y_offset + y);
                if (unclipped) {
                    x += b;
                    while (b) {
                        *dst = *pixels & color;
                        dst++;
                        pixels++;
                        b--;
                    }
                } else {
                    while (b) {
                        if (x >= clip->clipped_pixels_left && x < img->width - clip->clipped_pixels_right) {
                            *dst = *pixels & color;
                        }
                        dst++;
                        x++;
                        pixels++;
                        b--;
                    }
                }
            }
        }
    }
}

static void draw_compressed_blend(
    const image *img, const color_t *data, int x_offset, int y_offset, int height, color_t color)
{
    const clip_info *clip = graphics_get_clip_info(x_offset, y_offset, img->width, height);
    if (!clip->is_visible) {
        return;
    }
    int unclipped = clip->clip_x == CLIP_NONE;

    for (int y = 0; y < height - clip->clipped_pixels_bottom; y++) {
        int x = 0;
        while (x < img->width) {
            color_t b = *data;
            data++;
            if (b == 255) {
                // transparent pixels to skip
                x += *data;
                data++;
            } else if (y < clip->clipped_pixels_top) {
                data += b;
                x += b;
            } else {
                data += b;
                color_t *dst = graphics_get_pixel(x_offset + x, y_offset + y);
                if (unclipped) {
                    x += b;
                    while (b) {
                        *dst &= color;
                        dst++;
                        b--;
                    }
                } else {
                    while (b) {
                        if (x >= clip->clipped_pixels_left && x < img->width - clip->clipped_pixels_right) {
                            *dst &= color;
                        }
                        dst++;
                        x++;
                        b--;
                    }
                }
            }
        }
    }
}

static void draw_compressed_blend_alpha(
    const image *img, const color_t *data, int x_offset, int y_offset, int height, color_t color)
{
    const clip_info *clip = graphics_get_clip_info(x_offset, y_offset, img->width, height);
    if (!clip->is_visible) {
        return;
    }
    color_t alpha = COMPONENT(color, 24);
    if (!alpha) {
        return;
    }
    if (alpha == 255) {
        draw_compressed_set(img, data, x_offset, y_offset, height, color);
        return;
    }
    color_t alpha_dst = 256 - alpha;
    color_t src_rb = (color & 0xff00ff) * alpha;
    color_t src_g = (color & 0x00ff00) * alpha;
    int unclipped = clip->clip_x == CLIP_NONE;

    for (int y = 0; y < height - clip->clipped_pixels_bottom; y++) {
        int x = 0;
        color_t *dst = graphics_get_pixel(x_offset, y_offset + y);
        while (x < img->width) {
            color_t b = *data;
            data++;
            if (b == 255) {
                // transparent pixels to skip
                x += *data;
                dst += *data;
                data++;
            } else if (y < clip->clipped_pixels_top) {
                data += b;
                x += b;
                dst += b;
            } else {
                data += b;
                if (unclipped) {
                    x += b;
                    while (b) {
                        color_t d = *dst;
                        *dst = (((src_rb + (d & 0xff00ff) * alpha_dst) & 0xff00ff00) |
                                ((src_g  + (d & 0x00ff00) * alpha_dst) & 0x00ff0000)) >> 8;
                        b--;
                        dst++;
                    }
                } else {
                    while (b) {
                        if (x >= clip->clipped_pixels_left && x < img->width - clip->clipped_pixels_right) {
                            color_t d = *dst;
                            *dst = (((src_rb + (d & 0xff00ff) * alpha_dst) & 0xff00ff00) |
                                   ((src_g  + (d & 0x00ff00) * alpha_dst) & 0x00ff0000)) >> 8;
                        }
                        dst++;
                        x++;
                        b--;
                    }
                }
            }
        }
    }
}

static void draw_footprint_simple(const color_t *src, int x, int y)
{
    memcpy(graphics_get_pixel(x + 28, y + 0), &src[0], 2 * sizeof(color_t));
    memcpy(graphics_get_pixel(x + 26, y + 1), &src[2], 6 * sizeof(color_t));
    memcpy(graphics_get_pixel(x + 24, y + 2), &src[8], 10 * sizeof(color_t));
    memcpy(graphics_get_pixel(x + 22, y + 3), &src[18], 14 * sizeof(color_t));
    memcpy(graphics_get_pixel(x + 20, y + 4), &src[32], 18 * sizeof(color_t));
    memcpy(graphics_get_pixel(x + 18, y + 5), &src[50], 22 * sizeof(color_t));
    memcpy(graphics_get_pixel(x + 16, y + 6), &src[72], 26 * sizeof(color_t));
    memcpy(graphics_get_pixel(x + 14, y + 7), &src[98], 30 * sizeof(color_t));
    memcpy(graphics_get_pixel(x + 12, y + 8), &src[128], 34 * sizeof(color_t));
    memcpy(graphics_get_pixel(x + 10, y + 9), &src[162], 38 * sizeof(color_t));
    memcpy(graphics_get_pixel(x + 8, y + 10), &src[200], 42 * sizeof(color_t));
    memcpy(graphics_get_pixel(x + 6, y + 11), &src[242], 46 * sizeof(color_t));
    memcpy(graphics_get_pixel(x + 4, y + 12), &src[288], 50 * sizeof(color_t));
    memcpy(graphics_get_pixel(x + 2, y + 13), &src[338], 54 * sizeof(color_t));
    memcpy(graphics_get_pixel(x + 0, y + 14), &src[392], 58 * sizeof(color_t));
    memcpy(graphics_get_pixel(x + 0, y + 15), &src[450], 58 * sizeof(color_t));
    memcpy(graphics_get_pixel(x + 2, y + 16), &src[508], 54 * sizeof(color_t));
    memcpy(graphics_get_pixel(x + 4, y + 17), &src[562], 50 * sizeof(color_t));
    memcpy(graphics_get_pixel(x + 6, y + 18), &src[612], 46 * sizeof(color_t));
    memcpy(graphics_get_pixel(x + 8, y + 19), &src[658], 42 * sizeof(color_t));
    memcpy(graphics_get_pixel(x + 10, y + 20), &src[700], 38 * sizeof(color_t));
    memcpy(graphics_get_pixel(x + 12, y + 21), &src[738], 34 * sizeof(color_t));
    memcpy(graphics_get_pixel(x + 14, y + 22), &src[772], 30 * sizeof(color_t));
    memcpy(graphics_get_pixel(x + 16, y + 23), &src[802], 26 * sizeof(color_t));
    memcpy(graphics_get_pixel(x + 18, y + 24), &src[828], 22 * sizeof(color_t));
    memcpy(graphics_get_pixel(x + 20, y + 25), &src[850], 18 * sizeof(color_t));
    memcpy(graphics_get_pixel(x + 22, y + 26), &src[868], 14 * sizeof(color_t));
    memcpy(graphics_get_pixel(x + 24, y + 27), &src[882], 10 * sizeof(color_t));
    memcpy(graphics_get_pixel(x + 26, y + 28), &src[892], 6 * sizeof(color_t));
    memcpy(graphics_get_pixel(x + 28, y + 29), &src[898], 2 * sizeof(color_t));
}

static void draw_footprint_tile(const color_t *data, int x_offset, int y_offset, color_t color_mask)
{
    if (!color_mask) {
        color_mask = COLOR_MASK_NONE;
    }
    const clip_info *clip = graphics_get_clip_info(x_offset, y_offset, FOOTPRINT_WIDTH, FOOTPRINT_HEIGHT);
    if (!clip->is_visible) {
        return;
    }
    // If the current tile neither clipped nor color masked, just draw it normally
    if (clip->clip_y == CLIP_NONE && clip->clip_x == CLIP_NONE && color_mask == COLOR_MASK_NONE) {
        draw_footprint_simple(data, x_offset, y_offset);
        return;
    }
    int clip_left = clip->clip_x == CLIP_LEFT || clip->clip_x == CLIP_BOTH;
    int clip_right = clip->clip_x == CLIP_RIGHT || clip->clip_x == CLIP_BOTH;
    const color_t *src = &data[FOOTPRINT_OFFSET_PER_HEIGHT[clip->clipped_pixels_top]];
    for (int y = clip->clipped_pixels_top; y < clip->clipped_pixels_top + clip->visible_pixels_y; y++) {
        int x_start = FOOTPRINT_X_START_PER_HEIGHT[y];
        int x_max = 58 - x_start * 2;
        int x_pixel_advance = 0;
        if (clip_left) {
            if (clip->clipped_pixels_left + clip->visible_pixels_x < x_start) {
                src += x_max;
                continue;
            }
            if (clip->clipped_pixels_left > x_start) {
                int pixels_to_reduce = clip->clipped_pixels_left - x_start;
                if (pixels_to_reduce >= x_max) {
                    src += x_max;
                    continue;
                }
                src += pixels_to_reduce;
                x_max -= pixels_to_reduce;
                x_start = clip->clipped_pixels_left;
            }
        }
        if (clip_right) {
            int clip_x = 58 - clip->clipped_pixels_right;
            if (clip_x < x_start) {
                src += x_max;
                continue;
            }
            if (x_start + x_max > clip_x) {
                int temp_x_max = clip_x - x_start;
                x_pixel_advance = x_max - temp_x_max;
                x_max = temp_x_max;
            }
        }
        color_t *buffer = graphics_get_pixel(x_offset + x_start, y_offset + y);
        if (color_mask == COLOR_MASK_NONE) {
            memcpy(buffer, src, x_max * sizeof(color_t));
            src += x_max + x_pixel_advance;
        } else {
            for (int x = 0; x < x_max; x++, buffer++, src++) {
                *buffer = *src & color_mask;
            }
            src += x_pixel_advance;
        }
    }
}

static const color_t *tile_data(const color_t *data, int index)
{
    return &data[900 * index];
}

static void draw_footprint_size1(int image_id, int x, int y, color_t color_mask)
{
    const color_t *data = image_data(image_id);

    draw_footprint_tile(tile_data(data, 0), x, y, color_mask);
}

static void draw_footprint_size2(int image_id, int x, int y, color_t color_mask)
{
    const color_t *data = image_data(image_id);

    int index = 0;
    draw_footprint_tile(tile_data(data, index++), x, y, color_mask);

    draw_footprint_tile(tile_data(data, index++), x - 30, y + 15, color_mask);
    draw_footprint_tile(tile_data(data, index++), x + 30, y + 15, color_mask);

    draw_footprint_tile(tile_data(data, index++), x, y + 30, color_mask);
}

static void draw_footprint_size3(int image_id, int x, int y, color_t color_mask)
{
    const color_t *data = image_data(image_id);

    int index = 0;
    draw_footprint_tile(tile_data(data, index++), x, y, color_mask);

    draw_footprint_tile(tile_data(data, index++), x - 30, y + 15, color_mask);
    draw_footprint_tile(tile_data(data, index++), x + 30, y + 15, color_mask);

    draw_footprint_tile(tile_data(data, index++), x - 60, y + 30, color_mask);
    draw_footprint_tile(tile_data(data, index++), x, y + 30, color_mask);
    draw_footprint_tile(tile_data(data, index++), x + 60, y + 30, color_mask);

    draw_footprint_tile(tile_data(data, index++), x - 30, y + 45, color_mask);
    draw_footprint_tile(tile_data(data, index++), x + 30, y + 45, color_mask);

    draw_footprint_tile(tile_data(data, index++), x, y + 60, color_mask);
}

static void draw_footprint_size4(int image_id, int x, int y, color_t color_mask)
{
    const color_t *data = image_data(image_id);

    int index = 0;
    draw_footprint_tile(tile_data(data, index++), x, y, color_mask);

    draw_footprint_tile(tile_data(data, index++), x - 30, y + 15, color_mask);
    draw_footprint_tile(tile_data(data, index++), x + 30, y + 15, color_mask);

    draw_footprint_tile(tile_data(data, index++), x - 60, y + 30, color_mask);
    draw_footprint_tile(tile_data(data, index++), x, y + 30, color_mask);
    draw_footprint_tile(tile_data(data, index++), x + 60, y + 30, color_mask);

    draw_footprint_tile(tile_data(data, index++), x - 90, y + 45, color_mask);
    draw_footprint_tile(tile_data(data, index++), x - 30, y + 45, color_mask);
    draw_footprint_tile(tile_data(data, index++), x + 30, y + 45, color_mask);
    draw_footprint_tile(tile_data(data, index++), x + 90, y + 45, color_mask);

    draw_footprint_tile(tile_data(data, index++), x - 60, y + 60, color_mask);
    draw_footprint_tile(tile_data(data, index++), x, y + 60, color_mask);
    draw_footprint_tile(tile_data(data, index++), x + 60, y + 60, color_mask);

    draw_footprint_tile(tile_data(data, index++), x - 30, y + 75, color_mask);
    draw_footprint_tile(tile_data(data, index++), x + 30, y + 75, color_mask);

    draw_footprint_tile(tile_data(data, index++), x, y + 90, color_mask);
}

static void draw_footprint_size5(int image_id, int x, int y, color_t color_mask)
{
    const color_t *data = image_data(image_id);

    int index = 0;
    draw_footprint_tile(tile_data(data, index++), x, y, color_mask);

    draw_footprint_tile(tile_data(data, index++), x - 30, y + 15, color_mask);
    draw_footprint_tile(tile_data(data, index++), x + 30, y + 15, color_mask);

    draw_footprint_tile(tile_data(data, index++), x - 60, y + 30, color_mask);
    draw_footprint_tile(tile_data(data, index++), x, y + 30, color_mask);
    draw_footprint_tile(tile_data(data, index++), x + 60, y + 30, color_mask);

    draw_footprint_tile(tile_data(data, index++), x - 90, y + 45, color_mask);
    draw_footprint_tile(tile_data(data, index++), x - 30, y + 45, color_mask);
    draw_footprint_tile(tile_data(data, index++), x + 30, y + 45, color_mask);
    draw_footprint_tile(tile_data(data, index++), x + 90, y + 45, color_mask);

    draw_footprint_tile(tile_data(data, index++), x - 120, y + 60, color_mask);
    draw_footprint_tile(tile_data(data, index++), x - 60, y + 60, color_mask);
    draw_footprint_tile(tile_data(data, index++), x, y + 60, color_mask);
    draw_footprint_tile(tile_data(data, index++), x + 60, y + 60, color_mask);
    draw_footprint_tile(tile_data(data, index++), x + 120, y + 60, color_mask);

    draw_footprint_tile(tile_data(data, index++), x - 90, y + 75, color_mask);
    draw_footprint_tile(tile_data(data, index++), x - 30, y + 75, color_mask);
    draw_footprint_tile(tile_data(data, index++), x + 30, y + 75, color_mask);
    draw_footprint_tile(tile_data(data, index++), x + 90, y + 75, color_mask);

    draw_footprint_tile(tile_data(data, index++), x - 60, y + 90, color_mask);
    draw_footprint_tile(tile_data(data, index++), x, y + 90, color_mask);
    draw_footprint_tile(tile_data(data, index++), x + 60, y + 90, color_mask);

    draw_footprint_tile(tile_data(data, index++), x - 30, y + 105, color_mask);
    draw_footprint_tile(tile_data(data, index++), x + 30, y + 105, color_mask);

    draw_footprint_tile(tile_data(data, index++), x, y + 120, color_mask);
}

void image_draw(int image_id, int x, int y)
{
    const image *img = image_get(image_id);
    const color_t *data = image_data(image_id);
    if (!data) {
        return;
    }

    if (img->draw.is_fully_compressed) {
        draw_compressed(img, data, x, y, img->height);
    } else {
        draw_uncompressed(img, data, x, y, 0, DRAW_TYPE_NONE);
    }
}

void image_draw_enemy(int image_id, int x, int y)
{
    if (image_id <= 0 || image_id >= 801) {
        return;
    }
    const image *img = image_get_enemy(image_id);
    const color_t *data = image_data_enemy(image_id);
    if (data) {
        draw_compressed(img, data, x, y, img->height);
    }
}

void image_draw_masked(int image_id, int x, int y, color_t color_mask)
{
    const image *img = image_get(image_id);
    const color_t *data = image_data(image_id);
    if (!data) {
        return;
    }

    if (img->draw.type == IMAGE_TYPE_ISOMETRIC) {
        log_error("use image_draw_isometric_footprint for isometric!", 0, image_id);
        return;
    }

    if (img->draw.is_fully_compressed) {
        if (!color_mask) {
            draw_compressed(img, data, x, y, img->height);
        } else {
            draw_compressed_and(img, data, x, y, img->height, color_mask);
        }
    } else {
        draw_uncompressed(img, data, x, y,
                              color_mask, color_mask ? DRAW_TYPE_AND : DRAW_TYPE_NONE);
    }
}

void image_draw_blend(int image_id, int x, int y, color_t color)
{
    const image *img = image_get(image_id);
    const color_t *data = image_data(image_id);
    if (!data) {
        return;
    }

    if (img->draw.type == IMAGE_TYPE_ISOMETRIC) {
        return;
    }

    if (img->draw.is_fully_compressed) {
        draw_compressed_blend(img, data, x, y, img->height, color);
    } else {
        draw_uncompressed(img, data, x, y, color, DRAW_TYPE_BLEND);
    }
}

void image_draw_blend_alpha(int image_id, int x, int y, color_t color)
{
    const image *img = image_get(image_id);
    const color_t *data = image_data(image_id);
    if (!data) {
        return;
    }

    if (img->draw.type == IMAGE_TYPE_ISOMETRIC) {
        return;
    }

    if (img->draw.is_fully_compressed) {
        draw_compressed_blend_alpha(img, data, x, y, img->height, color);
    } else {
        draw_uncompressed(img, data, x, y, color, DRAW_TYPE_BLEND_ALPHA);
    }
}

static void draw_multibyte_letter(font_t font, const image *img, const color_t *data, int x, int y, color_t color)
{
    switch (font) {
        case FONT_NORMAL_WHITE:
            draw_uncompressed(img, data, x + 1, y + 1, 0x311c10, DRAW_TYPE_BLEND_ALPHA);
            draw_uncompressed(img, data, x, y, COLOR_WHITE, DRAW_TYPE_BLEND_ALPHA);
            break;
        case FONT_NORMAL_RED:
            draw_uncompressed(img, data, x + 1, y + 1, 0xe7cfad, DRAW_TYPE_BLEND_ALPHA);
            draw_uncompressed(img, data, x, y, 0x731408, DRAW_TYPE_BLEND_ALPHA);
            break;
        case FONT_NORMAL_GREEN:
            draw_uncompressed(img, data, x + 1, y + 1, 0xe7cfad, DRAW_TYPE_BLEND_ALPHA);
            draw_uncompressed(img, data, x, y, 0x180800, DRAW_TYPE_BLEND_ALPHA);
            break;
        case FONT_NORMAL_BLACK:
        case FONT_LARGE_BLACK:
            draw_uncompressed(img, data, x + 1, y + 1, 0xcead9c, DRAW_TYPE_BLEND_ALPHA);
            draw_uncompressed(img, data, x, y, COLOR_BLACK, DRAW_TYPE_BLEND_ALPHA);
            break;
        default: // Plain + brown
            draw_uncompressed(img, data, x, y, color, DRAW_TYPE_BLEND_ALPHA);
            break;
    }
}

void image_draw_letter(font_t font, int letter_id, int x, int y, color_t color)
{
    const image *img = image_letter(letter_id);
    const color_t *data = image_data_letter(letter_id);
    if (!data) {
        return;
    }
#ifdef __3DS__
    if (font == FONT_MEDIUM_GREEN || font == FONT_MEDIUM_WHITE ||
        font == FONT_SMALL_GREEN || font == FONT_SMALL_BLACK || font == FONT_SMALL_WHITE) {
        const font_definition *def = font_definition_for(font);
        int x_scale = def->x_scale_percent > 0 ? def->x_scale_percent : 100;
        int y_scale = def->y_scale_percent > 0 ? def->y_scale_percent : 100;
        // Only FONT_MEDIUM_WHITE has light-on-dark glyphs (the white set);
        // every other scaled font resamples the green set's dark strokes.
        const int light_stroke = font == FONT_MEDIUM_WHITE;
        if (x_scale == 100 && y_scale == 100) {
            // Full size: render exactly as the base font does below (flat
            // raw blit of the embossed bitmap) with no resampling work.
            font = light_stroke ? FONT_NORMAL_WHITE : FONT_NORMAL_GREEN;
        } else {
            // Pre-scaled coverage glyph, resampled once and cached, blitted
            // with the multibyte emboss calls of the base font: green uses a
            // light highlight at (+1,+1) under a dark stroke, white a dark
            // shadow at (+1,+1) under the white stroke. The white set's
            // strokes are light-on-transparent, so its luma ramp is inverted.
            const medium_green_scaled_glyph *g = medium_green_prescaled(
                letter_id, img, data, x_scale, y_scale, light_stroke);
            if (!g) {
                return;
            }
            image scaled_img = {0};
            scaled_img.width = g->width;
            scaled_img.height = g->height;
            const int emboss = 1;
            switch (font) {
                case FONT_MEDIUM_WHITE:
                case FONT_SMALL_WHITE:
                    draw_uncompressed(&scaled_img, g->pixels,
                        x + emboss, y + emboss, 0x311c10, DRAW_TYPE_BLEND_ALPHA);
                    draw_uncompressed(&scaled_img, g->pixels, x, y, COLOR_WHITE,
                        DRAW_TYPE_BLEND_ALPHA);
                    break;
                case FONT_SMALL_BLACK:
                    // Same highlight pass as the green emboss, but a flat
                    // black stroke for spots on light backgrounds.
                    draw_uncompressed(&scaled_img, g->pixels,
                        x + emboss, y + emboss, 0xe7cfad, DRAW_TYPE_BLEND_ALPHA);
                    draw_uncompressed(&scaled_img, g->pixels, x, y, 0x000000,
                        DRAW_TYPE_BLEND_ALPHA);
                    break;
                case FONT_MEDIUM_GREEN:
                case FONT_SMALL_GREEN:
                default:
                    // A color tints the stroke (the file dialog's pressed row)
                    // and switches to the white font's emboss style. Drawing
                    // the green glyphs keeps the metrics identical to the
                    // other rows — the white glyph set has different bitmap
                    // padding (u/g differ by a pixel), which would shift the
                    // letter spacing of the whole line.
                    if (color) {
                        draw_uncompressed(&scaled_img, g->pixels,
                            x + emboss, y + emboss, 0x311c10, DRAW_TYPE_BLEND_ALPHA);
                        draw_uncompressed(&scaled_img, g->pixels, x, y, color,
                            DRAW_TYPE_BLEND_ALPHA);
                    } else {
                        draw_uncompressed(&scaled_img, g->pixels,
                            x + emboss, y + emboss, 0xe7cfad, DRAW_TYPE_BLEND_ALPHA);
                        draw_uncompressed(&scaled_img, g->pixels, x, y, 0x180800, DRAW_TYPE_BLEND_ALPHA);
                    }
                    break;
            }
            return;
        }
    }
#endif
    if (letter_id >= IMAGE_FONT_MULTIBYTE_OFFSET) {
        draw_multibyte_letter(font, img, data, x, y, color);
        return;
    }

    if (img->draw.is_fully_compressed) {
        if (color) {
            draw_compressed_set(img, data, x, y, img->height, color);
        } else {
            draw_compressed(img, data, x, y, img->height);
        }
    } else {
        draw_uncompressed(img, data, x, y,
            color, color ? DRAW_TYPE_SET : DRAW_TYPE_NONE);
    }
}

void image_draw_fullscreen_background(int image_id)
{
    int s_width = screen_width();
    int s_height = screen_height();
    if (s_width > 1024 || s_height > 768) {
        graphics_clear_screen();
    }
    image_draw(image_id, (s_width - 1024) / 2, (s_height - 768) / 2);
}

void image_draw_isometric_footprint(int image_id, int x, int y, color_t color_mask)
{
    const image *img = image_get(image_id);
    if (img->draw.type != IMAGE_TYPE_ISOMETRIC) {
        return;
    }
    switch (img->width) {
        case 58:
            draw_footprint_size1(image_id, x, y, color_mask);
            break;
        case 118:
            draw_footprint_size2(image_id, x, y, color_mask);
            break;
        case 178:
            draw_footprint_size3(image_id, x, y, color_mask);
            break;
        case 238:
            draw_footprint_size4(image_id, x, y, color_mask);
            break;
        case 298:
            draw_footprint_size5(image_id, x, y, color_mask);
            break;
    }
}

void image_draw_isometric_footprint_from_draw_tile(int image_id, int x, int y, color_t color_mask)
{
    const image *img = image_get(image_id);
    if (img->draw.type != IMAGE_TYPE_ISOMETRIC) {
        return;
    }
    switch (img->width) {
        case 58:
            draw_footprint_size1(image_id, x, y, color_mask);
            break;
        case 118:
            draw_footprint_size2(image_id, x + 30, y - 15, color_mask);
            break;
        case 178:
            draw_footprint_size3(image_id, x + 60, y - 30, color_mask);
            break;
        case 238:
            draw_footprint_size4(image_id, x + 90, y - 45, color_mask);
            break;
        case 298:
            draw_footprint_size5(image_id, x + 120, y - 60, color_mask);
            break;
    }
}

void image_draw_isometric_top(int image_id, int x, int y, color_t color_mask)
{
    const image *img = image_get(image_id);
    if (img->draw.type != IMAGE_TYPE_ISOMETRIC) {
        return;
    }
    if (!img->draw.has_compressed_part) {
        return;
    }
    const color_t *data = &image_data(image_id)[img->draw.uncompressed_length];

    int height = img->height;
    switch (img->width) {
        case 58:
            y -= img->height - 30;
            height -= 16;
            break;
        case 118:
            x -= 30;
            y -= img->height - 60;
            height -= 31;
            break;
        case 178:
            x -= 60;
            y -= img->height - 90;
            height -= 46;
            break;
        case 238:
            x -= 90;
            y -= img->height - 120;
            height -= 61;
            break;
        case 298:
            x -= 120;
            y -= img->height - 150;
            height -= 76;
            break;
    }
    if (!color_mask) {
        draw_compressed(img, data, x, y, height);
    } else {
        draw_compressed_and(img, data, x, y, height, color_mask);
    }
}

void image_draw_isometric_top_from_draw_tile(int image_id, int x, int y, color_t color_mask)
{
    const image *img = image_get(image_id);
    if (img->draw.type != IMAGE_TYPE_ISOMETRIC) {
        return;
    }
    if (!img->draw.has_compressed_part) {
        return;
    }
    const color_t *data = &image_data(image_id)[img->draw.uncompressed_length];

    int height = img->height;
    switch (img->width) {
        case 58:
            y -= img->height - 30;
            height -= 16;
            break;
        case 118:
            y -= img->height - 45;
            height -= 31;
            break;
        case 178:
            y -= img->height - 60;
            height -= 46;
            break;
        case 238:
            y -= img->height - 75;
            height -= 61;
            break;
        case 298:
            y -= img->height - 90;
            height -= 76;
            break;
    }
    if (!color_mask) {
        draw_compressed(img, data, x, y, height);
    } else {
        draw_compressed_and(img, data, x, y, height, color_mask);
    }
}

static color_t color_average(const image *img, const color_t *data, int x, int y, unsigned int scale_factor)
{
    x *= scale_factor;
    y *= scale_factor;
    int rb = 0, g = 0;
    int num_colors = 0;
    int num_transparent = 0;
    int max_x = x + scale_factor;
    int max_y = y + scale_factor;
    while (y < max_y) {
        if (y == img->height) {
            break;
        }
        int current_x = x;
        while (current_x < max_x) {
            if (current_x == img->width) {
                break;
            }
            color_t color = data[y * img->width + current_x];
            if (color == COLOR_SG2_TRANSPARENT) {
                num_transparent++;
            } else {
                // Note: keeping the R and B channels on the same int limits scale_factor to a maximum of 16
                rb += color & 0xff00ff;
                g += color & 0xff00;
                num_colors++;
            }
            current_x++;
        }
        y++;
    }
    if (num_transparent > num_colors) {
        return COLOR_SG2_TRANSPARENT;
    }
    return ((rb / num_colors) & 0xff0000) | ((g / num_colors) & 0xff00) | ((rb & 0xffff) / num_colors);
}

void image_draw_scaled_down(int image_id, int x_offset, int y_offset, unsigned int scale_factor)
{
    const image *img = image_get(image_id);
    const color_t *data = image_data(image_id);

    if (!data || img->draw.type == IMAGE_TYPE_ISOMETRIC || img->draw.is_fully_compressed || !scale_factor) {
        return;
    }

    int width = img->width / scale_factor;
    int height = img->height / scale_factor;

    if (!width || !height) {
        return;
    }

    const clip_info *clip = graphics_get_clip_info(x_offset, y_offset, width, height);
    if (!clip->is_visible) {
        return;
    }
    for (int y = clip->clipped_pixels_top; y < height - clip->clipped_pixels_bottom; y++) {
        color_t *dst = graphics_get_pixel(x_offset + clip->clipped_pixels_left, y_offset + y);
        int x_max = width - clip->clipped_pixels_right;

        for (int x = clip->clipped_pixels_left; x < x_max; x++, dst++) {
            *dst = color_average(img, data, x, y, scale_factor);
        }
    }
}
