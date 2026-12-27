#pragma once
#include <stdint.h>
// vk_astc_hdr.c: 16 texels of RGB half floats, row by row, as an ASTC 4x4 HDR block; negative values become 0
void vk_astc_hdr_block(const uint16_t rgb[48], uint8_t out[16]);
