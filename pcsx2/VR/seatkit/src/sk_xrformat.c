/* SPDX-FileCopyrightText: 2026 Patrick Carey
 * SPDX-License-Identifier: MIT
 */
#pragma STDC FP_CONTRACT OFF

#include "seatkit/sk_xrformat.h"

#include <stdio.h>
#include <string.h>

typedef struct sk_xrformat_cand {
    int64_t format;
    sk_rung rung;
    int srgb;
    int needs_little_endian;
} sk_xrformat_cand;

static const sk_xrformat_cand sk_srgb_class[] = {
    {SK_VK_R8G8B8A8_SRGB, SK_RUNG_RAW_COPY, 1, 0},
    {SK_VK_A8B8G8R8_SRGB_PACK32, SK_RUNG_RAW_COPY, 1, 1},
};
static const sk_xrformat_cand sk_unorm_class[] = {
    {SK_VK_R8G8B8A8_UNORM, SK_RUNG_RAW_COPY, 0, 0},
    {SK_VK_A8B8G8R8_UNORM_PACK32, SK_RUNG_RAW_COPY, 0, 1},
    {SK_VK_B8G8R8A8_UNORM, SK_RUNG_BLIT_SWIZZLE, 0, 0},
};

static int sk_offered(const int64_t *offered, size_t count, int64_t format)
{
    size_t i;
    for (i = 0; i < count; i++) {
        if (offered[i] == format)
            return 1;
    }
    return 0;
}

static int sk_try_class(const sk_xrformat_cand *c, size_t n, const int64_t *offered, size_t count, int little_endian,
                        sk_xrformat_choice *out)
{
    size_t i;
    for (i = 0; i < n; i++) {
        if (c[i].needs_little_endian && !little_endian)
            continue;
        if (!sk_offered(offered, count, c[i].format))
            continue;
        out->format = c[i].format;
        out->rung = c[i].rung;
        out->srgb = c[i].srgb;
        return 1;
    }
    return 0;
}

int sk_host_is_little_endian(void)
{
    const uint32_t probe = 1;
    uint8_t first = 0;
    memcpy(&first, &probe, 1);
    return first == 1;
}

sk_xrformat_choice sk_xrformat_choose(const int64_t *offered, size_t count, int prefer_unorm, int little_endian)
{
    sk_xrformat_choice c;
    const size_t n_srgb = sizeof(sk_srgb_class) / sizeof(sk_srgb_class[0]);
    const size_t n_unorm = sizeof(sk_unorm_class) / sizeof(sk_unorm_class[0]);
    int unorm_first = prefer_unorm ? 1 : 0;

    c.format = 0;
    c.rung = SK_RUNG_UNSUPPORTED;
    c.srgb = 0;
    c.shader_encode_would_help = 0;
    if (!offered || count == 0)
        return c;


    c.shader_encode_would_help = sk_offered(offered, count, SK_VK_B8G8R8A8_SRGB);

    if (unorm_first) {
        if (sk_try_class(sk_unorm_class, n_unorm, offered, count, little_endian, &c))
            return c;
        if (sk_try_class(sk_srgb_class, n_srgb, offered, count, little_endian, &c))
            return c;
    } else {
        if (sk_try_class(sk_srgb_class, n_srgb, offered, count, little_endian, &c))
            return c;
        if (sk_try_class(sk_unorm_class, n_unorm, offered, count, little_endian, &c))
            return c;
    }

    c.format = 0;
    c.rung = SK_RUNG_UNSUPPORTED;
    c.srgb = 0;
    return c;
}

const char *sk_xrformat_name(int64_t format, char *buffer, size_t buffer_size)
{
    switch (format) {
    case SK_VK_R8G8B8A8_UNORM: return "VK_FORMAT_R8G8B8A8_UNORM";
    case SK_VK_R8G8B8A8_SRGB: return "VK_FORMAT_R8G8B8A8_SRGB";
    case SK_VK_B8G8R8A8_UNORM: return "VK_FORMAT_B8G8R8A8_UNORM";
    case SK_VK_B8G8R8A8_SRGB: return "VK_FORMAT_B8G8R8A8_SRGB";
    case SK_VK_A8B8G8R8_UNORM_PACK32: return "VK_FORMAT_A8B8G8R8_UNORM_PACK32";
    case SK_VK_A8B8G8R8_SRGB_PACK32: return "VK_FORMAT_A8B8G8R8_SRGB_PACK32";
    default: break;
    }
    if (!buffer || buffer_size == 0)
        return "VkFormat ?";
    snprintf(buffer, buffer_size, "VkFormat %lld", (long long)format);
    return buffer;
}

const char *sk_xrformat_rung_name(sk_rung rung)
{
    switch (rung) {
    case SK_RUNG_RAW_COPY: return "RawCopy";
    case SK_RUNG_BLIT_SWIZZLE: return "BlitSwizzle";
    case SK_RUNG_SHADER_ENCODE: return "ShaderEncode";
    case SK_RUNG_UNSUPPORTED: return "Unsupported";
    }
    return "?";
}
