/* SPDX-License-Identifier: GPL-2.0-only */
#pragma once
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#define VESPER_ICON_SZ 56

/* Decodes a baseline JPEG image from memory into a newly allocated dst_w*dst_h RGBA8888 buffer
 * (0xAABBGGRR little-endian, matching Switch framebuffer PIXEL_FORMAT_RGBA_8888).
 * Caller must free() the returned buffer. Returns NULL on failure. */
uint32_t* vesper_jpeg_decode_thumb(const uint8_t* data, size_t size, int dst_w, int dst_h);

/* Loads a JPEG file from disk (e.g. sdmc:/.../icon.jpg) and decodes it to a dst_w*dst_h RGBA8888 thumbnail.
 * Caller must free() the returned buffer. Returns NULL if missing or invalid. */
uint32_t* vesper_jpeg_load_file_thumb(const char* path, int dst_w, int dst_h);
