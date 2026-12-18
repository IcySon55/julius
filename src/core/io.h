#ifndef CORE_IO_H
#define CORE_IO_H

#include "core/dir.h"

typedef void (*io_read_yield_callback)(void);

/**
 * @file
 * I/O functions.
 */

/**
 * Reads the entire file into the buffer
 * @param filepath File to read
 * @param localizable Whether the file may be localized (see core/dir.h)
 * @param buffer Buffer to read into
 * @param max_size Max size to read
 * @return Number of bytes read
 */
int io_read_file_into_buffer(const char *filepath, int localizable, void *buffer, int max_size);

/**
 * Reads a file in chunks, yielding between chunks
 * @param filepath File to read
 * @param localizable Whether the file may be localized (see core/dir.h)
 * @param buffer Buffer to read into
 * @param max_size Max size to read
 * @param yield_callback Called after each chunk is read
 * @return Number of bytes read
 */
int io_read_file_into_buffer_chunked(
    const char *filepath, int localizable, void *buffer, int max_size, io_read_yield_callback yield_callback);

/**
 * Reads part of the file into the buffer
 * @param filepath File to read
 * @param localizable Whether the file may be localized (see core/dir.h)
 * @param buffer Buffer to read into
 * @param size Number of bytes to read
 * @param offset_in_file Offset into the file to start reading
 */
int io_read_file_part_into_buffer(const char *filepath, int localizable, void *buffer, int size, int offset_in_file);

/**
 * Writes the entire buffer to the file
 * @param filepath File to write
 * @param buffer Buffer to write
 * @param size Number of bytes to write
 * @return Number of bytes written
 */
int io_write_buffer_to_file(const char *filepath, const void *buffer, int size);

#endif // CORE_IO_H
