#include "core/io.h"

#include <stdio.h>

#include "core/file.h"

static int io_read_file_into_buffer_internal(
    const char *filepath, int localizable, void *buffer, int max_size, io_read_yield_callback yield_callback)
{
    const char *cased_file = dir_get_file(filepath, localizable);
    if (!cased_file) {
        return 0;
    }
    FILE *fp = file_open(cased_file, "rb");
    if (!fp) {
        return 0;
    }
    fseek(fp, 0, SEEK_END);
    long size = ftell(fp);
    if (size > max_size) {
        size = max_size;
    }
    fseek(fp, 0, SEEK_SET);
    int bytes_read = 0;
    if (yield_callback) {
        while (bytes_read < size) {
            int chunk_size = size - bytes_read;
            if (chunk_size > 32768) {
                chunk_size = 32768;
            }
            int chunk_read = (int) fread((char *) buffer + bytes_read, 1, (size_t) chunk_size, fp);
            bytes_read += chunk_read;
            if (chunk_read < chunk_size) {
                break;
            }
            yield_callback();
        }
    } else {
        bytes_read = (int) fread(buffer, 1, (size_t) size, fp);
    }
    file_close(fp);
    return bytes_read;
}

int io_read_file_into_buffer(const char *filepath, int localizable, void *buffer, int max_size)
{
    return io_read_file_into_buffer_internal(filepath, localizable, buffer, max_size, NULL);
}

int io_read_file_into_buffer_chunked(
    const char *filepath, int localizable, void *buffer, int max_size, io_read_yield_callback yield_callback)
{
    if (!yield_callback) {
        return io_read_file_into_buffer(filepath, localizable, buffer, max_size);
    }
    return io_read_file_into_buffer_internal(filepath, localizable, buffer, max_size, yield_callback);
}

int io_read_file_part_into_buffer(const char *filepath, int localizable, void *buffer, int size, int offset_in_file)
{
    const char *cased_file = dir_get_file(filepath, localizable);
    if (!cased_file) {
        return 0;
    }
    int bytes_read = 0;
    FILE *fp = file_open(cased_file, "rb");
    if (fp) {
        int seek_result = fseek(fp, offset_in_file, SEEK_SET);
        if (seek_result == 0) {
            bytes_read = (int) fread(buffer, 1, (size_t) size, fp);
        }
        file_close(fp);
    }
    return bytes_read;
}

int io_write_buffer_to_file(const char *filepath, const void *buffer, int size)
{
    // Find existing file to overwrite
    const char *cased_file = dir_get_file(filepath, NOT_LOCALIZED);
    if (!cased_file) {
        cased_file = filepath;
    }
    FILE *fp = file_open(cased_file, "wb");
    if (!fp) {
        return 0;
    }
    int bytes_written = (int) fwrite(buffer, 1, (size_t) size, fp);
    file_close(fp);
    return bytes_written;
}
