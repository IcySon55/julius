#ifndef CORE_IMAGE_H
#define CORE_IMAGE_H

#include "core/encoding.h"
#include "core/image_group.h"
#include "graphics/color.h"

#define IMAGE_FONT_MULTIBYTE_OFFSET 10000
#define IMAGE_FONT_MULTIBYTE_TRAD_CHINESE_MAX_CHARS 2188
#define IMAGE_FONT_MULTIBYTE_SIMP_CHINESE_MAX_CHARS 2130
#define IMAGE_FONT_MULTIBYTE_KOREAN_MAX_CHARS 2350
#define IMAGE_FONT_MULTIBYTE_JAPANESE_MAX_CHARS 3321

enum {
    IMAGE_TYPE_WITH_TRANSPARENCY = 0,
    IMAGE_TYPE_ISOMETRIC = 30
};

/**
 * @file
 * Image functions
 */

/**
 * Image metadata
 */
typedef struct {
    int width;
    int height;
    int num_animation_sprites;
    int sprite_offset_x;
    int sprite_offset_y;
    int animation_can_reverse;
    int animation_speed_id;
    struct {
        int type;
        int is_fully_compressed;
        int is_external;
        int has_compressed_part;
        int bitmap_id;
        int offset;
        int data_length;
        int uncompressed_length;
    } draw;
} image;

typedef struct {
    int group;
    int offset;
} image_startup_asset;

typedef void (*image_load_progress_callback)(int percentage);
typedef void (*image_load_yield_callback)(void);

/**
 * Initializes the image system
 */
int image_init(void);

/**
 * Sets an optional callback to yield while reading and expanding image data
 * @param callback Callback invoked between chunks of image work
 */
void image_set_load_yield_callback(image_load_yield_callback callback);

/**
 * Loads only the specified images from the main graphics index
 * @param climate_id Climate whose graphics contain the assets
 * @param assets Image group and offset pairs to load
 * @param count Number of assets
 * @return boolean true on success, false on failure
 */
int image_load_startup_assets(int climate_id, const image_startup_asset *assets, int count);

/**
 * Loads the image collection for the specified climate
 * @param climate_id Climate to load
 * @param is_editor Whether to load the editor graphics or not
 * @param force_reload Whether to force loading graphics even if climate/editor are the same
 * @return boolean true on success, false on failure
 */
int image_load_climate(int climate_id, int is_editor, int force_reload);

/**
 * Loads the image collection and reports expansion progress
 * @param climate_id Climate to load
 * @param is_editor Whether to load the editor graphics or not
 * @param force_reload Whether to force loading graphics even if climate/editor are the same
 * @param callback Called with expansion progress from 0 to 100
 * @return boolean true on success, false on failure
 */
int image_load_climate_with_progress(
    int climate_id, int is_editor, int force_reload, image_load_progress_callback callback);

/**
 * Loads external fonts file (Cyrillic and Traditional Chinese)
 * @return boolean true on success, false on failure
 */
int image_load_fonts(encoding_type encoding);

/**
 * Loads font graphics and reports progress
 * @param encoding Font encoding to load
 * @param callback Called with expansion progress from 0 to 100
 * @return boolean true on success, false on failure
 */
int image_load_fonts_with_progress(encoding_type encoding, image_load_progress_callback callback);

/**
 * Loads the image collection for the specified enemy
 * @param enemy_id Enemy to load
 * @return boolean true on success, false on failure
 */
int image_load_enemy(int enemy_id);

/**
 * Loads enemy graphics and reports expansion progress
 * @param enemy_id Enemy to load
 * @param callback Called with expansion progress from 0 to 100
 * @return boolean true on success, false on failure
 */
int image_load_enemy_with_progress(int enemy_id, image_load_progress_callback callback);

/**
 * Gets the image id of the first image in the group
 * @param group Image group
 * @return Image id of first image
 */
int image_group(int group);

/**
 * Progress callback for image_cache_group. Work is weighted by the number of
 * bytes each external image costs to read from storage, so the reported total
 * tracks real I/O cost rather than image count (inline images cost nothing).
 * @param done Bytes of external image data decoded so far
 * @param total Total bytes of external image data in the group
 */
typedef void (*image_cache_progress_callback)(int done, int total);

/**
 * Pre-decodes every image in a group into the external-bitmap cache so later
 * draws skip reading and expanding them from storage. No-op for images that
 * are not external, and safe to call for any group. Use during a loading
 * screen to avoid first-use stalls for UI graphics such as dialogs.
 * @param group Image group to cache
 * @param count Number of images in the group to decode, starting at offset 0
 * @param callback Optional progress callback, may be null
 */
void image_cache_group(int group, int count, image_cache_progress_callback callback);

/**
 * Gets an image by id
 * @param id Image ID
 * @return Image
 */
const image *image_get(int id);

/**
 * Gets a letter image by offset within font group
 * @param letter_id Letter offset
 * @return Image
 */
const image *image_letter(int letter_id);

/**
 * Gets an enemy image by id
 * @param id Enemy image ID
 * @return Enemy image
 */
const image *image_get_enemy(int id);

/**
 * Gets image pixel data by id
 * @param id Image ID
 * @return Pointer to data or null, short term use only.
 */
const color_t *image_data(int id);

/**
 * Gets letter image pixel data by id
 * @param letter_id Letter ID
 * @return Pointer to data or null, short term use only.
 */
const color_t *image_data_letter(int letter_id);

/**
 * Gets enemy image pixel data by id
 * @param id Enemy image ID
 * @return Pointer to data or null, short term use only.
 */
const color_t *image_data_enemy(int id);

#endif // CORE_IMAGE_H
