#ifndef GRAPHICS_FONT_H
#define GRAPHICS_FONT_H

#include "core/encoding.h"

#include <stdint.h>

typedef enum {
    FONT_NORMAL_PLAIN,
    FONT_NORMAL_BLACK,
    FONT_NORMAL_WHITE,
    FONT_NORMAL_RED,
    FONT_LARGE_PLAIN,
    FONT_LARGE_BLACK,
    FONT_LARGE_BROWN,
    FONT_SMALL_PLAIN,
    FONT_NORMAL_GREEN,
    FONT_NORMAL_BROWN,
    // A ~60%-scaled FONT_NORMAL_GREEN for the 3DS bottom screen, reusing the
    // green glyph bitmaps but drawn and measured smaller so dialogs fit more
    // lines and characters. Desktop ignores it; see font_definition.scale.
    FONT_MEDIUM_GREEN,
    // FONT_MEDIUM_GREEN's sibling for the white font: reuses the white glyph
    // bitmaps at the same bottom-screen scale, rendered with the white font's
    // emboss (dark shadow at +1,+1, white stroke on top) so highlighted rows
    // match the rest of the dialog. Desktop ignores it.
    FONT_MEDIUM_WHITE,
    // Even skinnier FONT_NORMAL_GREEN-bitmap variants at a stronger squeeze
    // (see font.c's SMALL_X_SCALE) for bottom-screen spots where even the
    // medium font does not fit. GREEN matches FONT_MEDIUM_GREEN's emboss
    // (and color tinting), BLACK draws the stroke in flat black, WHITE uses
    // FONT_MEDIUM_WHITE's emboss. Desktop ignores them.
    FONT_SMALL_GREEN,
    FONT_SMALL_BLACK,
    FONT_SMALL_WHITE,
    FONT_TYPES_MAX
} font_t;

typedef struct {
    font_t font;
    int image_offset;
    int multibyte_image_offset;
    int space_width;
    int letter_spacing;
    int line_height;
    // Glyph draw/measurement scale in percent per axis (100 = unscaled). A
    // scaled font reuses another font's glyph bitmaps but draws and measures
    // them smaller; glyph advance and height are computed as base * scale /
    // 100. The axes are independent because the 3DS bottom screen scrolls
    // vertically but is width-constrained: FONT_MEDIUM_GREEN squeezes width
    // only (x_scale < 100, y_scale = 100) to fit more characters per line
    // while keeping full-height, legible letters.
    // Only non-100 for fonts like FONT_MEDIUM_GREEN on the 3DS bottom screen.
    int x_scale_percent;
    int y_scale_percent;

    /**
    * Returns the height offset for the specified character
    * @param c Character
    * @param image_height Height of the letter image
    * @param line_height Line height for the font
    * @return Offset to subtract from y coordinate
    */
    int (*image_y_offset)(uint8_t c, int image_height, int line_height);
} font_definition;

/**
 * Sets the encoding for font drawing functions
 * @param encoding Encoding to use
 */
void font_set_encoding(encoding_type encoding);

/**
 * Gets the font definition for the specified font
 * @param font Font
 * @return Font definition
 */
const font_definition *font_definition_for(font_t font);

/**
 * Checks whether the font has a glyph for the passed character
 * @param character Character to check
 * @return Boolean true if this character can be drawn on the screen, false otherwise
 */
int font_can_display(const uint8_t *character);

/**
 * Gets the letter ID for the specified character and font
 * @param def Font definition
 * @param str Character string
 * @param num_bytes Out: number of bytes consumed by letter
 * @return Letter ID to feed into image_letter(), or -1 if c is no letter
 */
int font_letter_id(const font_definition *def, const uint8_t *str, int *num_bytes);

#endif // GRAPHICS_FONT_H
