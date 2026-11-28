/* SPDX-License-Identifier: GPL-2.0-only */
#pragma once
#include <stdbool.h>
#include <stddef.h>

/* Converts an IPSwitch .pchtxt file into an IPS32 binary file (<out_dir>/<nsobid>.ips32).
 * - Respects @nsobid-<hex>, @flag offset_shift <val>, @enabled, @disabled, @stop, and // comments.
 * - If <nsobid>.ips32.disabled already exists in out_dir, leaves it untouched (respects user OFF toggle).
 * - Only writes/overwrites <nsobid>.ips32 if missing or older than the .pchtxt source.
 * Returns true if a valid .ips32 (or .ips32.disabled) exists after conversion. */
bool vesper_pchtxt_convert_to_ips32(const char* pchtxt_path, const char* out_dir,
                                    char* out_ips_path, size_t out_ips_len);
