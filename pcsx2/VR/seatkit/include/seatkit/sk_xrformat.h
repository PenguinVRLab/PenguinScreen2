/* SPDX-FileCopyrightText: 2026 Patrick Carey
 * SPDX-License-Identifier: MIT
 */
#ifndef SEATKIT_SK_XRFORMAT_H
#define SEATKIT_SK_XRFORMAT_H

#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

#define SK_VK_R8G8B8A8_UNORM 37
#define SK_VK_R8G8B8A8_SRGB 43
#define SK_VK_B8G8R8A8_UNORM 44
#define SK_VK_B8G8R8A8_SRGB 50
#define SK_VK_A8B8G8R8_UNORM_PACK32 51
#define SK_VK_A8B8G8R8_SRGB_PACK32 57

typedef enum sk_rung {
    SK_RUNG_RAW_COPY = 0,
    SK_RUNG_BLIT_SWIZZLE = 1,
    SK_RUNG_SHADER_ENCODE = 2,
    SK_RUNG_UNSUPPORTED = 3
} sk_rung;

typedef struct sk_xrformat_choice {
    int64_t format;
    sk_rung rung;
    int srgb;
    int shader_encode_would_help;
} sk_xrformat_choice;

int sk_host_is_little_endian(void);

sk_xrformat_choice sk_xrformat_choose(const int64_t *offered, size_t count, int prefer_unorm, int little_endian);

const char *sk_xrformat_name(int64_t format, char *buffer, size_t buffer_size);

const char *sk_xrformat_rung_name(sk_rung rung);

static inline uint32_t sk_xrformat_swap_red_blue(uint32_t rgba)
{
    return (rgba & 0xFF00FF00u) | ((rgba & 0x000000FFu) << 16) | ((rgba >> 16) & 0x000000FFu);
}

#ifdef __cplusplus
}
#endif

#endif
