#include "image.h"

#include "core/buffer.h"
#include "core/file.h"
#include "core/io.h"
#include "core/log.h"

#include <stdlib.h>
#include <string.h>

#define HEADER_SIZE 20680
#define ENTRY_SIZE 64

#define MAIN_ENTRIES 10000
#define ENEMY_ENTRIES 801
#define EXTERNAL_FONT_ENTRIES 2000
#define TRAD_CHINESE_FONT_ENTRIES (3 * IMAGE_FONT_MULTIBYTE_TRAD_CHINESE_MAX_CHARS)
#define SIMP_CHINESE_FONT_ENTRIES (3 * IMAGE_FONT_MULTIBYTE_SIMP_CHINESE_MAX_CHARS)
#define KOREAN_FONT_ENTRIES (3 * IMAGE_FONT_MULTIBYTE_KOREAN_MAX_CHARS)
#define JAPANESE_FONT_ENTRIES (3 * IMAGE_FONT_MULTIBYTE_JAPANESE_MAX_CHARS)

#define MAIN_INDEX_SIZE 660680
#define ENEMY_INDEX_OFFSET HEADER_SIZE
#define ENEMY_INDEX_SIZE ENTRY_SIZE * ENEMY_ENTRIES
#define EXTERNAL_FONT_INDEX_OFFSET HEADER_SIZE
#define EXTERNAL_FONT_INDEX_SIZE ENTRY_SIZE * EXTERNAL_FONT_ENTRIES

#define MAIN_DATA_SIZE 30000000
// Arena for decoded external bitmaps cached on first use. Only UI-scale
// graphics (dialogs, buttons, icons, panels) are ever external, so a few
// MiB hold thousands of small images. This is a soft budget: when it fills,
// uncached images fall back to decode-on-draw.
#define EXTERNAL_CACHE_DATA_SIZE 4000000
#define EMPIRE_DATA_SIZE (2000*1000*4)
#define ENEMY_DATA_SIZE 2400000
#define EXTERNAL_FONT_DATA_SIZE 1500000
#define CHINESE_FONT_DATA_SIZE 7200000
#define KOREAN_FONT_DATA_SIZE 7500000
#define JAPANESE_FONT_DATA_SIZE 11000000
#define SCRATCH_DATA_SIZE 12100000

#define CYRILLIC_FONT_BASE_OFFSET 201
#define GREEK_FONT_BASE_OFFSET 1

#define NAME_SIZE 32

enum {
    NO_EXTRA_FONT = 0,
    FULL_CHARSET_IN_FONT = 1,
    MULTIBYTE_IN_FONT = 2
};

static const char MAIN_GRAPHICS_SG2[][NAME_SIZE] = {
    "c3.sg2",
    "c3_north.sg2",
    "c3_south.sg2"
};
static const char MAIN_GRAPHICS_555[][NAME_SIZE] = {
    "c3.555",
    "c3_north.555",
    "c3_south.555"
};
static const char EDITOR_GRAPHICS_SG2[][NAME_SIZE] = {
    "c3map.sg2",
    "c3map_north.sg2",
    "c3map_south.sg2"
};
static const char EDITOR_GRAPHICS_555[][NAME_SIZE] = {
    "c3map.555",
    "c3map_north.555",
    "c3map_south.555"
};
static const char EMPIRE_555[NAME_SIZE] = "The_empire.555";

static const char EXTERNAL_FONTS_SG2[NAME_SIZE] = "C3_fonts.sg2";
static const char EXTERNAL_FONTS_555[NAME_SIZE] = "C3_fonts.555";
static const char CHINESE_FONTS_555[NAME_SIZE] = "rome.555";
static const char CHINESE_FONTS_555_V2[NAME_SIZE] = "rome-v2.555";
static const char KOREAN_FONTS_555[NAME_SIZE] = "korean.555";
static const char KOREAN_FONTS_555_V2[NAME_SIZE] = "korean-v2.555";
static const char JAPANESE_FONTS_555[NAME_SIZE] = "japanese-v2.555";

static const char ENEMY_GRAPHICS_SG2[][NAME_SIZE] = {
    "goths.sg2",
    "Etruscan.sg2",
    "Etruscan.sg2",
    "carthage.sg2",
    "Greek.sg2",
    "Greek.sg2",
    "egyptians.sg2",
    "Persians.sg2",
    "Phoenician.sg2",
    "celts.sg2",
    "celts.sg2",
    "celts.sg2",
    "Gaul.sg2",
    "Gaul.sg2",
    "goths.sg2",
    "goths.sg2",
    "goths.sg2",
    "Phoenician.sg2",
    "North African.sg2",
    "Phoenician.sg2",
};
static const char ENEMY_GRAPHICS_555[][NAME_SIZE] = {
    "goths.555",
    "Etruscan.555",
    "Etruscan.555",
    "carthage.555",
    "Greek.555",
    "Greek.555",
    "egyptians.555",
    "Persians.555",
    "Phoenician.555",
    "celts.555",
    "celts.555",
    "celts.555",
    "Gaul.555",
    "Gaul.555",
    "goths.555",
    "goths.555",
    "goths.555",
    "Phoenician.555",
    "North African.555",
    "Phoenician.555",
};

static const image DUMMY_IMAGE;

static struct {
    int current_climate;
    int is_editor;
    int fonts_enabled;
    int font_base_offset;

    uint16_t group_image_ids[300];
    char bitmaps[100][200];
    image main[MAIN_ENTRIES];
    image enemy[ENEMY_ENTRIES];
    image *font;
    color_t *main_data;
    color_t *empire_data;
    color_t *enemy_data;
    color_t *font_data;
    uint8_t *tmp_data;
    int startup_data_offset;
    // Cache of decoded external bitmaps (dialog graphics and other small,
    // reused images). External images are otherwise re-read and re-decoded
    // from storage on every draw; caching the first decode turns later draws
    // into a pointer lookup. ext_cache[id] holds the pixel pointer once an
    // external image has been decoded, or null if not yet cached.
    const color_t **ext_cache;
    color_t *ext_data;
    int ext_data_offset;
    int ext_data_capacity;
    image_load_yield_callback load_yield_callback;
    int load_yield_bytes;
} data = {.current_climate = -1};

int image_init(void)
{
    data.startup_data_offset = 1;
    data.enemy_data = (color_t *) malloc(ENEMY_DATA_SIZE);
    data.main_data = (color_t *) malloc(MAIN_DATA_SIZE);
    data.empire_data = (color_t *) malloc(EMPIRE_DATA_SIZE);
    data.tmp_data = (uint8_t *) malloc(SCRATCH_DATA_SIZE);
    if (!data.main_data || !data.empire_data || !data.enemy_data || !data.tmp_data) {
        // Which buffer ran out tells low-memory platforms how much they are short by
        const char *failed = !data.main_data ? "main" :
            !data.empire_data ? "empire" :
            !data.enemy_data ? "enemy" : "scratch";
        log_error("unable to allocate graphics memory", failed, 0);
        free(data.main_data);
        free(data.empire_data);
        free(data.enemy_data);
        free(data.tmp_data);
        return 0;
    }
    // The external-bitmap cache is optional: a platform that is short on
    // memory can leave it null and fall back to re-decoding on every draw.
    data.ext_data_offset = 0;
    data.ext_data_capacity = 0;
    data.ext_cache = 0;
    data.ext_data = (color_t *) malloc(EXTERNAL_CACHE_DATA_SIZE);
    data.ext_cache = (const color_t **) calloc(MAIN_ENTRIES, sizeof(const color_t *));
    if (data.ext_data && data.ext_cache) {
        data.ext_data_capacity = EXTERNAL_CACHE_DATA_SIZE / (int) sizeof(color_t);
    } else {
        log_info("External bitmap cache disabled (low memory)", 0, 0);
        free(data.ext_data);
        free(data.ext_cache);
        data.ext_data = 0;
        data.ext_cache = 0;
    }
    return 1;
}

void image_set_load_yield_callback(image_load_yield_callback callback)
{
    data.load_yield_callback = callback;
    data.load_yield_bytes = 0;
}

static void yield_image_loading(void)
{
    if (data.load_yield_callback) {
        data.load_yield_callback();
        data.load_yield_bytes = 0;
    }
}

static void maybe_yield_image_loading(int bytes)
{
    if (!data.load_yield_callback) {
        return;
    }
    data.load_yield_bytes += bytes;
    if (data.load_yield_bytes >= 32768) {
        yield_image_loading();
    }
}

static int read_image_file(const char *filepath, int localizable, void *buffer, int max_size)
{
    if (data.load_yield_callback) {
        return io_read_file_into_buffer_chunked(
            filepath, localizable, buffer, max_size, yield_image_loading);
    }
    return io_read_file_into_buffer(filepath, localizable, buffer, max_size);
}

typedef struct {
    image_load_progress_callback callback;
    int total_units;
    int completed_units;
    int last_percentage;
} image_progress;

static void init_image_progress(
    image_progress *progress, image_load_progress_callback callback, int total_units)
{
    progress->callback = callback;
    progress->total_units = total_units;
    progress->completed_units = 0;
    progress->last_percentage = 0;
}

static void report_image_progress(image_progress *progress, int completed_units)
{
    if (!progress || !progress->callback || progress->total_units <= 0) {
        return;
    }
    progress->completed_units += completed_units;
    int percentage = progress->completed_units * 100 / progress->total_units;
    if (percentage > progress->last_percentage) {
        progress->last_percentage = percentage;
        progress->callback(percentage);
        yield_image_loading();
    }
}

static void prepare_index(image *images, int size)
{
    int offset = 4;
    for (int i = 1; i < size; i++) {
        image *img = &images[i];
        if (img->draw.is_external) {
            if (!img->draw.offset) {
                img->draw.offset = 1;
            }
        } else {
            img->draw.offset = offset;
            offset += img->draw.data_length;
        }
    }
}

static void read_index_entry(buffer *buf, image *img)
{
    img->draw.offset = buffer_read_i32(buf);
    img->draw.data_length = buffer_read_i32(buf);
    img->draw.uncompressed_length = buffer_read_i32(buf);
    buffer_skip(buf, 8);
    img->width = buffer_read_u16(buf);
    img->height = buffer_read_u16(buf);
    buffer_skip(buf, 6);
    img->num_animation_sprites = buffer_read_u16(buf);
    buffer_skip(buf, 2);
    img->sprite_offset_x = buffer_read_i16(buf);
    img->sprite_offset_y = buffer_read_i16(buf);
    buffer_skip(buf, 10);
    img->animation_can_reverse = buffer_read_i8(buf);
    buffer_skip(buf, 1);
    img->draw.type = buffer_read_u8(buf);
    img->draw.is_fully_compressed = buffer_read_i8(buf);
    img->draw.is_external = buffer_read_i8(buf);
    img->draw.has_compressed_part = buffer_read_i8(buf);
    buffer_skip(buf, 2);
    img->draw.bitmap_id = buffer_read_u8(buf);
    buffer_skip(buf, 1);
    img->animation_speed_id = buffer_read_u8(buf);
    buffer_skip(buf, 5);
}

static void read_index(buffer *buf, image *images, int size)
{
    for (int i = 0; i < size; i++) {
        read_index_entry(buf, &images[i]);
    }
    prepare_index(images, size);
}

static void read_header(buffer *buf)
{
    buffer_skip(buf, 80); // header integers
    for (int i = 0; i < 300; i++) {
        data.group_image_ids[i] = buffer_read_u16(buf);
    }
    buffer_read_raw(buf, data.bitmaps, 20000);
}

static color_t to_32_bit(uint16_t c)
{
    return ((c & 0x7c00) << 9) | ((c & 0x7000) << 4) |
           ((c & 0x3e0) << 6)  | ((c & 0x380) << 1) |
           ((c & 0x1f) << 3)   | ((c & 0x1c) >> 2);
}

static int convert_uncompressed(buffer *buf, int buf_length, color_t *dst)
{
    int bytes_read = 0;
    while (bytes_read < buf_length) {
        int chunk_length = buf_length - bytes_read;
        if (chunk_length > 32768) {
            chunk_length = 32768;
        }
        int chunk_end = bytes_read + chunk_length;
        for (; bytes_read < chunk_end; bytes_read += 2) {
            *dst++ = to_32_bit(buffer_read_u16(buf));
        }
        if (bytes_read < buf_length) {
            yield_image_loading();
        }
    }
    return buf_length / 2;
}

static int convert_compressed(buffer *buf, int buf_length, color_t *dst)
{
    int dst_length = 0;
    int bytes_since_yield = 0;
    while (buf_length > 0) {
        int bytes_before = buf_length;
        int control = buffer_read_u8(buf);
        if (control == 255) {
            // next byte = transparent pixels to skip
            *dst++ = 255;
            *dst++ = buffer_read_u8(buf);
            dst_length += 2;
            buf_length -= 2;
        } else {
            // control = number of concrete pixels
            *dst++ = control;
            for (int i = 0; i < control; i++) {
                *dst++ = to_32_bit(buffer_read_u16(buf));
            }
            dst_length += control + 1;
            buf_length -= control * 2 + 1;
        }
        bytes_since_yield += bytes_before - buf_length;
        if (bytes_since_yield >= 32768) {
            yield_image_loading();
            bytes_since_yield = 0;
        }
    }
    return dst_length;
}

static int convert_image(image *img, buffer *buf, color_t *dst, int destination_offset)
{
    buffer_set(buf, img->draw.offset);
    int dst_length;
    if (img->draw.is_fully_compressed) {
        dst_length = convert_compressed(buf, img->draw.data_length, dst);
    } else if (img->draw.has_compressed_part) { // isometric tile
        dst_length = convert_uncompressed(buf, img->draw.uncompressed_length, dst);
        dst_length += convert_compressed(buf, img->draw.data_length - img->draw.uncompressed_length,
            dst + dst_length);
    } else {
        dst_length = convert_uncompressed(buf, img->draw.data_length, dst);
    }
    img->draw.offset = destination_offset;
    img->draw.uncompressed_length /= 2;
    return dst_length;
}

static void convert_images(
    image *images, int size, buffer *buf, color_t *dst, image_load_progress_callback progress_callback)
{
    color_t *start_dst = dst;
    long long total_data_size = 0;
    long long converted_data_size = 0;
    int last_progress = 0;
    for (int i = 0; i < size; i++) {
        if (!images[i].draw.is_external) {
            total_data_size += images[i].draw.data_length;
        }
    }
    dst++; // make sure img->offset > 0
    for (int i = 0; i < size; i++) {
        image *img = &images[i];
        if (img->draw.is_external) {
            continue;
        }
        int data_length = img->draw.data_length;
        int img_offset = (int) (dst - start_dst);
        dst += convert_image(img, buf, dst, img_offset);
        if (data_length < 32768) {
            maybe_yield_image_loading(data_length);
        }
        if (progress_callback && total_data_size > 0) {
            converted_data_size += data_length;
            int progress = (int) (converted_data_size * 100 / total_data_size);
            if (progress > last_progress) {
                progress_callback(progress * 95 / 100);
                last_progress = progress;
            }
        }
    }
    if (progress_callback && last_progress < 100) {
        progress_callback(95);
    }
}

static void load_empire(void)
{
    int size = read_image_file(EMPIRE_555, MAY_BE_LOCALIZED, data.tmp_data, EMPIRE_DATA_SIZE);
    if (size != EMPIRE_DATA_SIZE / 2) {
        log_error("unable to load empire data", EMPIRE_555, 0);
        return;
    }
    buffer buf;
    buffer_init(&buf, data.tmp_data, size);
    convert_uncompressed(&buf, size, data.empire_data);
}

static void fix_animation_offsets(void)
{
    data.main[image_group(GROUP_BUILDING_FOUNTAIN_4)].sprite_offset_x -= 1;
    data.main[image_group(GROUP_BUILDING_FOUNTAIN_3)].sprite_offset_x -= 1;
    data.main[image_group(GROUP_BUILDING_LION_HOUSE)].sprite_offset_y -= 1;
    data.main[image_group(GROUP_BUILDING_ENGINEERS_POST)].sprite_offset_y += 1;
}

int image_load_climate(int climate_id, int is_editor, int force_reload)
{
    return image_load_climate_with_progress(climate_id, is_editor, force_reload, NULL);
}

int image_load_startup_assets(int climate_id, const image_startup_asset *assets, int count)
{
    if (climate_id < 0 || climate_id >= (int) (sizeof(MAIN_GRAPHICS_SG2) / sizeof(MAIN_GRAPHICS_SG2[0])) ||
        !assets || count <= 0) {
        return 0;
    }

    if (MAIN_INDEX_SIZE != read_image_file(
        MAIN_GRAPHICS_SG2[climate_id], MAY_BE_LOCALIZED, data.tmp_data, MAIN_INDEX_SIZE)) {
        return 0;
    }

    buffer buf;
    buffer_init(&buf, data.tmp_data, HEADER_SIZE);
    read_header(&buf);
    buffer_init(&buf, &data.tmp_data[HEADER_SIZE], ENTRY_SIZE * MAIN_ENTRIES);
    read_index(&buf, data.main, MAIN_ENTRIES);

    for (int i = 0; i < count; i++) {
        if (assets[i].group < 0 || assets[i].group >= 300 || assets[i].offset < 0) {
            return 0;
        }
        int image_id = data.group_image_ids[assets[i].group] + assets[i].offset;
        if (image_id < 0 || image_id >= MAIN_ENTRIES) {
            return 0;
        }
        int duplicate = 0;
        for (int j = 0; j < i; j++) {
            if (assets[j].group == assets[i].group && assets[j].offset == assets[i].offset) {
                duplicate = 1;
                break;
            }
        }
        if (duplicate || data.main[image_id].draw.is_external) {
            continue;
        }

        image *img = &data.main[image_id];
        int data_length = img->draw.data_length;
        int source_offset = img->draw.offset;
        if (data_length < 0 || data_length > SCRATCH_DATA_SIZE || source_offset < 0 ||
            data_length != io_read_file_part_into_buffer(
                MAIN_GRAPHICS_555[climate_id], MAY_BE_LOCALIZED, data.tmp_data, data_length, source_offset)) {
            return 0;
        }

        image converted = *img;
        converted.draw.offset = 0;
        buffer_init(&buf, data.tmp_data, data_length);
        int converted_length = convert_image(
            &converted, &buf, &data.main_data[data.startup_data_offset], data.startup_data_offset);
        if (converted_length < 0 || data.startup_data_offset + converted_length > MAIN_DATA_SIZE) {
            return 0;
        }
        *img = converted;
        data.startup_data_offset += converted_length;
    }
    return 1;
}

int image_load_climate_with_progress(
    int climate_id, int is_editor, int force_reload, image_load_progress_callback progress_callback)
{
    if (climate_id == data.current_climate && is_editor == data.is_editor && !force_reload) {
        if (progress_callback) {
            progress_callback(100);
        }
        return 1;
    }

    const char *filename_bmp = is_editor ? EDITOR_GRAPHICS_555[climate_id] : MAIN_GRAPHICS_555[climate_id];
    const char *filename_idx = is_editor ? EDITOR_GRAPHICS_SG2[climate_id] : MAIN_GRAPHICS_SG2[climate_id];

    if (MAIN_INDEX_SIZE != read_image_file(filename_idx, MAY_BE_LOCALIZED, data.tmp_data, MAIN_INDEX_SIZE)) {
        return 0;
    }

    buffer buf;
    buffer_init(&buf, data.tmp_data, HEADER_SIZE);
    read_header(&buf);
    buffer_init(&buf, &data.tmp_data[HEADER_SIZE], ENTRY_SIZE * MAIN_ENTRIES);
    read_index(&buf, data.main, MAIN_ENTRIES);

    int data_size = read_image_file(filename_bmp, MAY_BE_LOCALIZED, data.tmp_data, SCRATCH_DATA_SIZE);
    if (!data_size) {
        return 0;
    }
    buffer_init(&buf, data.tmp_data, data_size);
    convert_images(data.main, MAIN_ENTRIES, &buf, data.main_data, progress_callback);
    // A new climate index renumbers external images, so any cached external
    // pixels are for the previous index and must be dropped.
    if (data.ext_cache) {
        memset(data.ext_cache, 0, MAIN_ENTRIES * sizeof(const color_t *));
    }
    data.ext_data_offset = 0;
    data.current_climate = climate_id;
    data.is_editor = is_editor;

    load_empire();
    if (progress_callback) {
        progress_callback(100);
    }
    if (!is_editor) {
        fix_animation_offsets();
    }
    return 1;
}

static void free_font_memory(void)
{
    free(data.font);
    free(data.font_data);
    data.font = 0;
    data.font_data = 0;
    data.fonts_enabled = NO_EXTRA_FONT;
}

static int alloc_font_memory(int font_entries, int font_data_size)
{
    free_font_memory();
    data.font = (image*) malloc(font_entries * sizeof(image));
    data.font_data = (color_t *) malloc(font_data_size);
    if (!data.font || !data.font_data) {
        free(data.font);
        free(data.font_data);
        return 0;
    }
    memset(data.font, 0, font_entries * sizeof(image));
    return 1;
}

static int load_external_fonts(int base_offset, image_load_progress_callback progress_callback)
{
    if (!alloc_font_memory(EXTERNAL_FONT_ENTRIES, EXTERNAL_FONT_DATA_SIZE)) {
        return 0;
    }
    if (EXTERNAL_FONT_INDEX_SIZE != io_read_file_part_into_buffer(EXTERNAL_FONTS_SG2, MAY_BE_LOCALIZED,
        data.tmp_data, EXTERNAL_FONT_INDEX_SIZE, EXTERNAL_FONT_INDEX_OFFSET)) {
        return 0;
    }
    buffer buf;
    buffer_init(&buf, data.tmp_data, EXTERNAL_FONT_INDEX_SIZE);
    read_index(&buf, data.font, EXTERNAL_FONT_ENTRIES);

    int data_size = read_image_file(EXTERNAL_FONTS_555, MAY_BE_LOCALIZED, data.tmp_data, SCRATCH_DATA_SIZE);
    if (!data_size) {
        return 0;
    }
    buffer_init(&buf, data.tmp_data, data_size);
    convert_images(data.font, EXTERNAL_FONT_ENTRIES, &buf, data.font_data, progress_callback);

    data.fonts_enabled = FULL_CHARSET_IN_FONT;
    data.font_base_offset = base_offset;
    return 1;
}

static int parse_multibyte_font(
    int num_chars, buffer *input, color_t *pixels, int pixel_offset,
    int char_size, int letter_spacing, int index_offset, image_progress *progress)
{
    for (int i = 0; i < num_chars; i++) {
        image *img = &data.font[index_offset + i];
        img->width = char_size + letter_spacing;
        img->height = char_size;
        img->draw.bitmap_id = 0;
        img->draw.offset = pixel_offset;
        img->draw.uncompressed_length = img->draw.data_length = img->width * img->height;
        for (int row = 0; row < char_size; row++) {
            uint8_t bits = 0;
            for (int col = 0; col < char_size; col++) {
                if (col % 2 == 0) {
                    bits = buffer_read_u8(input);
                }
                if (col < img->width) {
                    uint8_t value = bits & 0xf;
                    if (value == 0) {
                        *pixels = COLOR_SG2_TRANSPARENT;
                    } else {
                        uint32_t color_value = (value * 16 + value);
                        *pixels = color_value << 24;
                    }
                    pixels++;
                    pixel_offset++;
                }
                bits >>= 4;
            }
            for (int s = 0; s < letter_spacing; s++) {
                *pixels = COLOR_SG2_TRANSPARENT;
                pixels++;
                pixel_offset++;
            }
            report_image_progress(progress, 1);
        }
    }
    return pixel_offset;
}

static int parse_chinese_font(
    int num_chars, buffer *input, color_t *pixels, int pixel_offset, int char_size, int index_offset,
    image_progress *progress)
{
    int bytes_per_row = char_size <= 16 ? 2 : 3;
    for (int i = 0; i < num_chars; i++) {
        image *img = &data.font[index_offset + i];
        img->width = char_size + 1;
        img->height = char_size - 1;
        img->draw.bitmap_id = 0;
        img->draw.offset = pixel_offset;
        img->draw.uncompressed_length = img->draw.data_length = img->width * img->height;
        for (int row = 0; row < img->height; row++) {
            unsigned int bits = buffer_read_u16(input);
            if (bytes_per_row == 3) {
                bits += buffer_read_u8(input) << 16;
            }
            int prev_set = 0;
            for (int col = 0; col < img->width; col++) {
                int set = bits & 1;
                if (set) {
                    *pixels = ALPHA_OPAQUE;
                } else if (prev_set) {
                    *pixels = ALPHA_FONT_SEMI_TRANSPARENT;
                } else {
                    *pixels = COLOR_SG2_TRANSPARENT;
                }
                pixels++;
                pixel_offset++;
                bits >>= 1;
                prev_set = set;
            }
        }
        report_image_progress(progress, 1);
    }
    return pixel_offset;
}

static int load_traditional_chinese_fonts(image_load_progress_callback progress_callback)
{
    if (!alloc_font_memory(TRAD_CHINESE_FONT_ENTRIES, CHINESE_FONT_DATA_SIZE)) {
        return 0;
    }

    int file_version = 2;
    int data_size = read_image_file(CHINESE_FONTS_555_V2, MAY_BE_LOCALIZED, data.tmp_data, SCRATCH_DATA_SIZE);
    if (!data_size) {
        file_version = 1;
        data_size = read_image_file(CHINESE_FONTS_555, MAY_BE_LOCALIZED, data.tmp_data, SCRATCH_DATA_SIZE);
        if (!data_size) {
            log_error("Julius requires extra files for Chinese characters:", CHINESE_FONTS_555_V2, 0);
            return 0;
        }
    }

    buffer input;
    buffer_init(&input, data.tmp_data, data_size);
    color_t *pixels = data.font_data;
    int offset = 0;
    int num_chars = IMAGE_FONT_MULTIBYTE_TRAD_CHINESE_MAX_CHARS;
    image_progress progress;
    init_image_progress(&progress, progress_callback, 3 * num_chars);

    log_info("Parsing Traditional Chinese font", 0, 0);
    if (file_version == 2) {
        // 4-bit font file
        offset = parse_multibyte_font(num_chars, &input, &pixels[offset], offset, 12, 1, 0, &progress);
        offset = parse_multibyte_font(num_chars, &input, &pixels[offset], offset, 15, 1, num_chars, &progress);
        offset = parse_multibyte_font(num_chars, &input, &pixels[offset], offset, 20, 1, num_chars*2, &progress);
    } else if (file_version == 1) {
        // Old 1-bit font file
        offset = parse_chinese_font(num_chars, &input, &pixels[offset], offset, 12, 0, &progress);
        offset = parse_chinese_font(num_chars, &input, &pixels[offset], offset, 16, num_chars, &progress);
        offset = parse_chinese_font(num_chars, &input, &pixels[offset], offset, 20, num_chars * 2, &progress);
    }
    log_info("Done parsing Traditional Chinese font", 0, 0);

    data.fonts_enabled = MULTIBYTE_IN_FONT;
    data.font_base_offset = 0;
    return 1;
}

static int load_simplified_chinese_fonts(image_load_progress_callback progress_callback)
{
    if (!alloc_font_memory(SIMP_CHINESE_FONT_ENTRIES, CHINESE_FONT_DATA_SIZE)) {
        return 0;
    }

    int file_version = 2;
    int data_size = read_image_file(CHINESE_FONTS_555_V2, MAY_BE_LOCALIZED, data.tmp_data, SCRATCH_DATA_SIZE);
    if (!data_size) {
        file_version = 1;
        data_size = read_image_file(CHINESE_FONTS_555, MAY_BE_LOCALIZED, data.tmp_data, SCRATCH_DATA_SIZE);
        if (!data_size) {
            log_error("Julius requires extra files for Chinese characters:", CHINESE_FONTS_555_V2, 0);
            return 0;
        }
    }

    buffer input;
    buffer_init(&input, data.tmp_data, data_size);
    color_t *pixels = data.font_data;
    int offset = 0;
    int num_chars = IMAGE_FONT_MULTIBYTE_SIMP_CHINESE_MAX_CHARS;
    image_progress progress;
    init_image_progress(&progress, progress_callback, 3 * num_chars);

    log_info("Parsing Simplified Chinese font", 0, 0);
    if (file_version == 2) {
        // 4-bit font file
        offset = parse_multibyte_font(num_chars, &input, &pixels[offset], offset, 12, 1, 0, &progress);
        offset = parse_multibyte_font(num_chars, &input, &pixels[offset], offset, 15, 1, num_chars, &progress);
        offset = parse_multibyte_font(num_chars, &input, &pixels[offset], offset, 20, 1, num_chars*2, &progress);
    } else if (file_version == 1) {
        // Old 1-bit font file
        offset = parse_chinese_font(num_chars, &input, &pixels[offset], offset, 12, 0, &progress);
        offset = parse_chinese_font(num_chars, &input, &pixels[offset], offset, 16, num_chars, &progress);
        offset = parse_chinese_font(num_chars, &input, &pixels[offset], offset, 19, num_chars * 2, &progress);
    }
    log_info("Done parsing Simplified Chinese font", 0, 0);

    data.fonts_enabled = MULTIBYTE_IN_FONT;
    data.font_base_offset = 0;
    return 1;
}

static int parse_korean_font(
    buffer *input, color_t *pixels, int pixel_offset, int char_size, int index_offset, image_progress *progress)
{
    int bytes_per_row = char_size <= 16 ? 2 : 3;
    for (int i = 0; i < IMAGE_FONT_MULTIBYTE_KOREAN_MAX_CHARS; i++) {
        image *img = &data.font[index_offset + i];
        img->width = char_size;
        img->height = char_size;
        img->draw.bitmap_id = 0;
        img->draw.offset = pixel_offset;
        img->draw.uncompressed_length = img->draw.data_length = img->width * img->height;
        for (int row = 0; row < char_size; row++) {
            unsigned int bits = buffer_read_u16(input);
            if (bytes_per_row == 3) {
                bits += buffer_read_u8(input) << 16;
            }
            int prev_set = 0;
            for (int col = 0; col < char_size; col++) {
                int set = bits & 1;
                if (set) {
                    *pixels = ALPHA_OPAQUE;
                } else if (prev_set) {
                    *pixels = ALPHA_FONT_SEMI_TRANSPARENT;
                } else {
                    *pixels = COLOR_SG2_TRANSPARENT;
                }
                pixels++;
                pixel_offset++;
                bits >>= 1;
                prev_set = set;
            }
        }
        report_image_progress(progress, 1);
    }
    return pixel_offset;
}

static int load_korean_fonts(image_load_progress_callback progress_callback)
{
    if (!alloc_font_memory(KOREAN_FONT_ENTRIES, KOREAN_FONT_DATA_SIZE)) {
        return 0;
    }

    int file_version = 2;
    int data_size = read_image_file(KOREAN_FONTS_555_V2, MAY_BE_LOCALIZED, data.tmp_data, SCRATCH_DATA_SIZE);
    if (!data_size) {
        file_version = 1;
        data_size = read_image_file(KOREAN_FONTS_555, MAY_BE_LOCALIZED, data.tmp_data, SCRATCH_DATA_SIZE);
        if (!data_size) {
            log_error("Julius requires extra files for Korean characters:", KOREAN_FONTS_555, 0);
            return 0;
        }
    }

    buffer input;
    buffer_init(&input, data.tmp_data, data_size);
    color_t *pixels = data.font_data;
    int offset = 0;
    int num_chars = IMAGE_FONT_MULTIBYTE_KOREAN_MAX_CHARS;
    image_progress progress;
    init_image_progress(&progress, progress_callback, 3 * num_chars);

    log_info("Parsing Korean font", 0, 0);
    if (file_version == 2) {
        // 4-bit font file
        offset = parse_multibyte_font(num_chars, &input, &pixels[offset], offset, 12, 0, 0, &progress);
        offset = parse_multibyte_font(num_chars, &input, &pixels[offset], offset, 15, 0, num_chars, &progress);
        offset = parse_multibyte_font(num_chars, &input, &pixels[offset], offset, 20, 0, num_chars*2, &progress);
    } else if (file_version == 1) {
        // Old 1-bit font file
        offset = parse_korean_font(&input, &pixels[offset], offset, 12, 0, &progress);
        offset = parse_korean_font(&input, &pixels[offset], offset, 15, num_chars, &progress);
        offset = parse_korean_font(&input, &pixels[offset], offset, 20, num_chars * 2, &progress);
    }
    log_info("Done parsing Korean font", 0, 0);

    data.fonts_enabled = MULTIBYTE_IN_FONT;
    data.font_base_offset = 0;
    return 1;
}

static int load_japanese_fonts(image_load_progress_callback progress_callback)
{
    if (!alloc_font_memory(JAPANESE_FONT_ENTRIES, JAPANESE_FONT_DATA_SIZE)) {
        return 0;
    }

    int data_size = read_image_file(JAPANESE_FONTS_555, MAY_BE_LOCALIZED, data.tmp_data, SCRATCH_DATA_SIZE);
    if (!data_size) {
        log_error("Julius requires extra files for Japanese characters:", JAPANESE_FONTS_555, 0);
        return 0;
    }

    buffer input;
    buffer_init(&input, data.tmp_data, data_size);
    color_t *pixels = data.font_data;
    int offset = 0;
    int num_chars = IMAGE_FONT_MULTIBYTE_JAPANESE_MAX_CHARS;
    int num_half_width = 63;
    int num_full_width = num_chars - num_half_width;
    image_progress progress;
    init_image_progress(&progress, progress_callback, 3 * num_chars);

    log_info("Parsing Japanese font", 0, 0);
    // 4-bit font file
    offset = parse_multibyte_font(num_half_width, &input, &pixels[offset], offset, 12, -5, 0, &progress);
    offset = parse_multibyte_font(
        num_full_width, &input, &pixels[offset], offset, 12, 1, num_half_width, &progress);
    offset = parse_multibyte_font(num_half_width, &input, &pixels[offset], offset, 15, -6, num_chars, &progress);
    offset = parse_multibyte_font(
        num_full_width, &input, &pixels[offset], offset, 15, 1, num_chars + num_half_width, &progress);
    offset = parse_multibyte_font(num_half_width, &input, &pixels[offset], offset, 20, -9, num_chars*2, &progress);
    offset = parse_multibyte_font(
        num_full_width, &input, &pixels[offset], offset, 20, 1, num_chars*2 + num_half_width, &progress);
    log_info("Done parsing Japanese font", 0, offset);

    data.fonts_enabled = MULTIBYTE_IN_FONT;
    data.font_base_offset = 0;
    return 1;
}

int image_load_fonts(encoding_type encoding)
{
    return image_load_fonts_with_progress(encoding, NULL);
}

int image_load_fonts_with_progress(encoding_type encoding, image_load_progress_callback progress_callback)
{
    if (progress_callback) {
        progress_callback(0);
    }

    int result;
    if (encoding == ENCODING_CYRILLIC) {
        result = load_external_fonts(CYRILLIC_FONT_BASE_OFFSET, progress_callback);
    } else if (encoding == ENCODING_GREEK) {
        result = load_external_fonts(GREEK_FONT_BASE_OFFSET, progress_callback);
    } else if (encoding == ENCODING_TRADITIONAL_CHINESE) {
        result = load_traditional_chinese_fonts(progress_callback);
    } else if (encoding == ENCODING_SIMPLIFIED_CHINESE) {
        result = load_simplified_chinese_fonts(progress_callback);
    } else if (encoding == ENCODING_KOREAN) {
        result = load_korean_fonts(progress_callback);
    } else if (encoding == ENCODING_JAPANESE) {
        result = load_japanese_fonts(progress_callback);
    } else {
        free_font_memory();
        result = 1;
    }
    if (result && progress_callback) {
        progress_callback(100);
    }
    return result;
}

int image_load_enemy(int enemy_id)
{
    return image_load_enemy_with_progress(enemy_id, NULL);
}

int image_load_enemy_with_progress(int enemy_id, image_load_progress_callback progress_callback)
{
    const char *filename_bmp = ENEMY_GRAPHICS_555[enemy_id];
    const char *filename_idx = ENEMY_GRAPHICS_SG2[enemy_id];

    if (progress_callback) {
        progress_callback(0);
    }
    if (ENEMY_INDEX_SIZE != io_read_file_part_into_buffer(
        filename_idx, MAY_BE_LOCALIZED, data.tmp_data, ENEMY_INDEX_SIZE, ENEMY_INDEX_OFFSET)) {
        return 0;
    }

    buffer buf;
    buffer_init(&buf, data.tmp_data, ENEMY_INDEX_SIZE);
    read_index(&buf, data.enemy, ENEMY_ENTRIES);

    int data_size = read_image_file(filename_bmp, MAY_BE_LOCALIZED, data.tmp_data, SCRATCH_DATA_SIZE);
    if (!data_size) {
        return 0;
    }
    buffer_init(&buf, data.tmp_data, data_size);
    convert_images(data.enemy, ENEMY_ENTRIES, &buf, data.enemy_data, progress_callback);
    if (progress_callback) {
        progress_callback(100);
    }
    return 1;
}

static const color_t *load_external_data(int image_id)
{
    // Serve from the cache when this external image has already been decoded.
    if (data.ext_cache && data.ext_cache[image_id]) {
        return data.ext_cache[image_id];
    }
    image *img = &data.main[image_id];
    char filename[FILE_NAME_MAX] = "555/";
    strcpy(&filename[4], data.bitmaps[img->draw.bitmap_id]);
    file_change_extension(filename, "555");
    int size = io_read_file_part_into_buffer(
        &filename[4], MAY_BE_LOCALIZED, data.tmp_data,
        img->draw.data_length, img->draw.offset - 1
    );
    if (!size) {
        // try in 555 dir
        size = io_read_file_part_into_buffer(
            filename, MAY_BE_LOCALIZED, data.tmp_data,
            img->draw.data_length, img->draw.offset - 1
        );
        if (!size) {
            log_error("unable to load external image",
                      data.bitmaps[img->draw.bitmap_id], image_id);
            return NULL;
        }
    }
    buffer buf;
    buffer_init(&buf, data.tmp_data, size);
    // Decode into the scratch area, then copy the decoded pixels into the
    // persistent cache so later draws skip the storage read and expansion.
    color_t *scratch = (color_t*) &data.tmp_data[4000000];
    int pixel_count;
    // NB: isometric images are never external
    if (img->draw.is_fully_compressed) {
        pixel_count = convert_compressed(&buf, img->draw.data_length, scratch);
    } else {
        pixel_count = convert_uncompressed(&buf, img->draw.data_length, scratch);
    }
    if (!data.ext_data || data.ext_data_offset + pixel_count > data.ext_data_capacity) {
        // Cache is off or full: return the scratch pixels. They are only
        // valid until the next decode, matching the pre-cache behavior.
        return scratch;
    }
    color_t *cached = &data.ext_data[data.ext_data_offset];
    memcpy(cached, scratch, (size_t) pixel_count * sizeof(color_t));
    data.ext_data_offset += pixel_count;
    if (data.ext_cache) {
        data.ext_cache[image_id] = cached;
    }
    return cached;
}

int image_group(int group)
{
    return data.group_image_ids[group];
}

void image_cache_group(int group, int count, image_cache_progress_callback callback)
{
    if (group < 0 || group >= (int) (sizeof(data.group_image_ids) / sizeof(data.group_image_ids[0]))) {
        return;
    }
    int base = data.group_image_ids[group];
    // Tally the bytes of the external images up front so progress can be
    // weighted by real read cost. Inline images cost nothing to cache, so
    // they contribute zero and are skipped by the callback weighting.
    int total = 0;
    for (int i = 0; i < count; i++) {
        int id = base + i;
        if (id < 0 || id >= MAIN_ENTRIES) {
            break;
        }
        const image *img = &data.main[id];
        if (img->draw.is_external) {
            total += img->draw.data_length;
        }
    }
    int done = 0;
    for (int i = 0; i < count; i++) {
        int id = base + i;
        if (id < 0 || id >= MAIN_ENTRIES) {
            break;
        }
        // image_data decodes and caches external images; inline images are
        // already resident, so this only warms the external ones.
        image_data(id);
        if (callback) {
            const image *img = &data.main[id];
            if (img->draw.is_external) {
                done += img->draw.data_length;
            }
            callback(done, total);
        }
    }
}

const image *image_get(int id)
{
    if (id >= 0 && id < MAIN_ENTRIES) {
        return &data.main[id];
    } else {
        return NULL;
    }
}

const image *image_letter(int letter_id)
{
    if (data.fonts_enabled == FULL_CHARSET_IN_FONT) {
        return &data.font[data.font_base_offset + letter_id];
    } else if (data.fonts_enabled == MULTIBYTE_IN_FONT && letter_id >= IMAGE_FONT_MULTIBYTE_OFFSET) {
        return &data.font[data.font_base_offset + letter_id - IMAGE_FONT_MULTIBYTE_OFFSET];
    } else if (letter_id < IMAGE_FONT_MULTIBYTE_OFFSET) {
        return &data.main[data.group_image_ids[GROUP_FONT] + letter_id];
    } else {
        return &DUMMY_IMAGE;
    }
}

const image *image_get_enemy(int id)
{
    if (id >= 0 && id < ENEMY_ENTRIES) {
        return &data.enemy[id];
    } else {
        return NULL;
    }
}

const color_t *image_data(int id)
{
    if (id < 0 || id >= MAIN_ENTRIES) {
        return NULL;
    }
    if (!data.main[id].draw.is_external) {
        return &data.main_data[data.main[id].draw.offset];
    } else if (id == image_group(GROUP_EMPIRE_MAP)) {
        return data.empire_data;
    } else {
        return load_external_data(id);
    }
}

const color_t *image_data_letter(int letter_id)
{
    if (data.fonts_enabled == FULL_CHARSET_IN_FONT) {
        return &data.font_data[data.font[data.font_base_offset + letter_id].draw.offset];
    } else if (data.fonts_enabled == MULTIBYTE_IN_FONT && letter_id >= IMAGE_FONT_MULTIBYTE_OFFSET) {
        return &data.font_data[data.font[data.font_base_offset + letter_id - IMAGE_FONT_MULTIBYTE_OFFSET].draw.offset];
    } else if (letter_id < IMAGE_FONT_MULTIBYTE_OFFSET) {
        int image_id = data.group_image_ids[GROUP_FONT] + letter_id;
        return &data.main_data[data.main[image_id].draw.offset];
    } else {
        return NULL;
    }
}

const color_t *image_data_enemy(int id)
{
    if (data.enemy[id].draw.offset > 0) {
        return &data.enemy_data[data.enemy[id].draw.offset];
    }
    return NULL;
}
