/* SPDX-FileCopyrightText: 2026 Patrick Carey
 * SPDX-License-Identifier: MIT
 */
#pragma STDC FP_CONTRACT OFF

#include "seatkit/sk_castplan.h"

#include <math.h>
#include <string.h>

#define SK_SEAT_BITS 0x1Cu

void sk_cast_fit_to_cap(uint32_t w, uint32_t h, uint32_t max_w, uint32_t max_h, uint32_t *out_w, uint32_t *out_h)
{
    if (w > max_w) {
        const float scale = (float)max_w / (float)w;
        w = max_w;
        h = (uint32_t)((float)h * scale);
    }
    if (h > max_h) {
        const float scale = (float)max_h / (float)h;
        h = max_h;
        w = (uint32_t)((float)w * scale);
    }
    *out_w = (w > 0u) ? w : 1u;
    *out_h = (h > 0u) ? h : 1u;
}

typedef struct sk_pic {
    int       seat;
    int       crop;
    int       viewport;
    uint32_t  eyes;
    sk_rect_i src;
    float     exact[4];
    float     crop_aspect;
    uint32_t  fit_w, fit_h;
    uint32_t  ew, eh;
    int       seat_capped;
    int       budget_capped;
} sk_pic;

static uint32_t sk_guards(uint32_t eyes) { return (eyes == 2u) ? 2u * SK_EYE_GUARD_COLS : 0u; }

static uint64_t sk_pic_bytes(uint32_t eyes, uint32_t ew, uint32_t eh)
{
    return (uint64_t)(eyes * ew + sk_guards(eyes)) * 4u * (uint64_t)eh;
}

static void sk_fit_pic(sk_pic *p, uint32_t cap_w, uint32_t cap_h, uint32_t seat_limit)
{
    const uint32_t guards = sk_guards(p->eyes);
    uint32_t ew = 0u, eh = 0u;
    sk_cast_fit_to_cap((uint32_t)(p->src.x1 - p->src.x0), (uint32_t)(p->src.y1 - p->src.y0), cap_w, cap_h, &ew, &eh);
    if (seat_limit != 0u && p->eyes * ew + guards > seat_limit) {
        const uint32_t room = (seat_limit > guards) ? seat_limit - guards : 0u;
        const uint32_t per_eye = (room / p->eyes) > 0u ? (room / p->eyes) : 1u;
        sk_cast_fit_to_cap(ew, eh, per_eye, cap_h, &ew, &eh);
        p->seat_capped = 1;
    }
    p->fit_w = p->ew = ew;
    p->fit_h = p->eh = eh;
}

static int sk_crop(const sk_cast_inputs *in, int v, sk_pic *p)
{
    const sk_rect_f *r = &in->layout.rect[v];
    const int32_t full_w = (int32_t)(in->view_w ? in->view_w : in->frame_w);
    const int32_t full_h = (int32_t)(in->view_h ? in->view_h : in->frame_h);
    int32_t rx = (int32_t)(r->x * (float)full_w);
    int32_t ry = (int32_t)(r->y * (float)full_h);
    int32_t rw = (int32_t)(r->w * (float)full_w);
    int32_t rh = (int32_t)(r->h * (float)full_h);
    double sx, sy;
    rx += 1;
    ry += 1;
    rw -= 2;
    rh -= 2;
    if (rw < 2 || rh < 2)
        return 0;
    sx = (double)in->frame_w / (double)full_w;
    sy = (double)in->frame_h / (double)full_h;
    p->exact[0] = (float)((double)rx * sx);
    p->exact[1] = (float)((double)ry * sy);
    p->exact[2] = (float)((double)(rx + rw) * sx);
    p->exact[3] = (float)((double)(ry + rh) * sy);
    p->src.x0 = (int32_t)lroundf(p->exact[0]);
    p->src.y0 = (int32_t)lroundf(p->exact[1]);
    p->src.x1 = (int32_t)lroundf(p->exact[2]);
    p->src.y1 = (int32_t)lroundf(p->exact[3]);
    p->crop_aspect = (float)rw / (float)rh;
    p->crop = 1;
    p->viewport = v;
    p->eyes = (in->layered && in->layout.stereo_on) ? 2u : 1u;
    return 1;
}

static void sk_whole(const sk_cast_inputs *in, sk_pic *p)
{
    p->src.x0 = 0;
    p->src.y0 = 0;
    p->src.x1 = (int32_t)in->frame_w;
    p->src.y1 = (int32_t)in->frame_h;
    p->exact[0] = 0.0f;
    p->exact[1] = 0.0f;
    p->exact[2] = (float)in->frame_w;
    p->exact[3] = (float)in->frame_h;
    p->eyes = in->layered ? 2u : 1u;
}

static float sk_shown_aspect(float screen_aspect, uint32_t ew, uint32_t eh)
{
    if (isfinite(screen_aspect) && screen_aspect > 0.0f)
        return screen_aspect;
    return (float)ew / (float)eh;
}

static void sk_apply_budget(sk_pic *pics, int n_pics, size_t budget, uint32_t cap_h)
{
    uint64_t total = 0u;
    uint32_t lo = 1u, hi = 1023u, best = 1u;
    int i;
    if (budget == 0u || n_pics == 0)
        return;
    for (i = 0; i < n_pics; i++)
        total += sk_pic_bytes(pics[i].eyes, pics[i].fit_w, pics[i].fit_h);
    if (total <= (uint64_t)budget)
        return;
    while (lo <= hi) {
        const uint32_t mid = (lo + hi) / 2u;
        uint64_t t = 0u;
        for (i = 0; i < n_pics; i++) {
            uint32_t ew = 0u, eh = 0u;
            const uint32_t cw = (uint32_t)((uint64_t)pics[i].fit_w * mid / 1024u);
            const uint32_t ch = (uint32_t)((uint64_t)pics[i].fit_h * mid / 1024u);
            sk_cast_fit_to_cap(pics[i].fit_w, pics[i].fit_h, cw ? cw : 1u, ch ? ch : 1u, &ew, &eh);
            t += sk_pic_bytes(pics[i].eyes, ew, eh);
        }
        if (t <= (uint64_t)budget) {
            best = mid;
            lo = mid + 1u;
        } else {
            hi = mid - 1u;
        }
    }
    for (i = 0; i < n_pics; i++) {
        const uint32_t cw = (uint32_t)((uint64_t)pics[i].fit_w * best / 1024u);
        const uint32_t ch = (uint32_t)((uint64_t)pics[i].fit_h * best / 1024u);
        sk_cast_fit_to_cap(pics[i].fit_w, pics[i].fit_h, cw ? cw : 1u, ch ? ch : 1u, &pics[i].ew, &pics[i].eh);
        if (pics[i].eh > cap_h)
            pics[i].eh = cap_h;
        pics[i].budget_capped = 1;
    }
}

static void sk_set_rect(sk_rect_i *r, int32_t x0, int32_t y0, int32_t x1, int32_t y1)
{
    r->x0 = x0;
    r->y0 = y0;
    r->x1 = x1;
    r->y1 = y1;
}

static void sk_emit(const sk_cast_inputs *in, const sk_pic *p, uint32_t y, sk_cast_plan *out)
{
    sk_cast_part *part = &out->part[p->seat];
    const int32_t g = (int32_t)SK_EYE_GUARD_COLS;
    const int32_t ew = (int32_t)p->ew, eh = (int32_t)p->eh, yy = (int32_t)y;
    const uint32_t row_w = p->eyes * p->ew + sk_guards(p->eyes);
    uint32_t e;
    int k;

    part->kind = p->crop ? SK_CAST_CROP : (p->eyes == 2u ? SK_CAST_WHOLE_STEREO : SK_CAST_WHOLE_MONO);
    part->why = SK_CAST_SENT;
    part->pixel_layout = (p->eyes == 2u) ? SK_PIXELS_SIDE_BY_SIDE : SK_PIXELS_MONO;
    part->eyes = p->eyes;
    part->eye_w = p->ew;
    part->eye_h = p->eh;
    sk_set_rect(&part->in_target, 0, yy, (int32_t)row_w, yy + eh);
    part->viewport = p->crop ? p->viewport : 0;
    part->seat_capped = p->seat_capped;
    part->budget_capped = p->budget_capped;
    part->display_aspect = p->crop ? p->crop_aspect : sk_shown_aspect(in->screen_aspect, p->ew, p->eh);

    for (e = 0u; e < p->eyes; e++) {
        sk_cast_stretch *st = &out->stretch[out->stretch_count++];
        const int32_t x0 = (int32_t)e * ew + ((e == 1u) ? 2 * g : 0);
        st->layer = e;
        st->src = p->src;
        for (k = 0; k < 4; k++)
            st->srcf[k] = p->exact[k];
        sk_set_rect(&st->dst, x0, yy, x0 + ew, yy + eh);
    }
    if (p->eyes == 2u) {
        const int32_t sw = p->src.x1 - p->src.x0;
        int32_t edge = (sw + ew - 1) / ew;
        sk_cast_stretch *st;
        if (edge < 1)
            edge = 1;
        st = &out->stretch[out->stretch_count++];
        st->layer = 0u;
        sk_set_rect(&st->src, p->src.x1 - edge, p->src.y0, p->src.x1, p->src.y1);
        sk_set_rect(&st->dst, ew, yy, ew + g, yy + eh);
        st = &out->stretch[out->stretch_count++];
        st->layer = 1u;
        sk_set_rect(&st->src, p->src.x0, p->src.y0, p->src.x0 + edge, p->src.y1);
        sk_set_rect(&st->dst, ew + g, yy, ew + 2 * g, yy + eh);
        for (k = out->stretch_count - 2; k < (int)out->stretch_count; k++) {
            st = &out->stretch[k];
            st->srcf[0] = (float)st->src.x0;
            st->srcf[1] = (float)st->src.y0;
            st->srcf[2] = (float)st->src.x1;
            st->srcf[3] = (float)st->src.y1;
        }
    }
    if (row_w > out->target_w)
        out->target_w = row_w;
}

static int sk_nothing(sk_cast_plan *out, int why)
{
    int s;
    for (s = 0; s <= SK_MAX_SEATS; s++) {
        out->part[s].kind = SK_CAST_NONE;
        out->part[s].why = why;
    }
    return 0;
}

int sk_cast_decide(const sk_cast_inputs *in, sk_cast_plan *out)
{
    sk_pic pics[SK_MAX_SEATS];
    int n_pics = 0, s, i;
    unsigned running;
    uint32_t cap_w, cap_h, y = 0u;

    if (!out)
        return 0;
    memset(out, 0, sizeof(*out));
    out->struct_size = (uint32_t)sizeof(sk_cast_plan);
    memset(pics, 0, sizeof(pics));
    if (!in || in->struct_size != (uint32_t)sizeof(sk_cast_inputs))
        return sk_nothing(out, SK_CAST_NOT_ARMED);
    if (in->mode == SK_MODE_OFF || !(in->armed_seat_mask & SK_SEAT_BITS))
        return sk_nothing(out, SK_CAST_NOT_ARMED);
    if (!in->game_running)
        return sk_nothing(out, SK_CAST_NO_GAME);
    if (!in->has_frame || in->frame_w == 0u || in->frame_h == 0u)
        return sk_nothing(out, SK_CAST_NO_FRAME);
    running = in->armed_seat_mask & in->running_seat_mask & SK_SEAT_BITS;
    if (!running)
        return sk_nothing(out, SK_CAST_NO_SEAT);

    cap_w = in->max_eye_w ? in->max_eye_w : SK_CAP_EYE_WIDTH;
    cap_h = in->max_eye_h ? in->max_eye_h : SK_CAP_EYE_HEIGHT;

    if (in->mode == SK_MODE_SPLIT && in->layout.split_active) {
        for (s = 2; s <= SK_MAX_SEATS; s++) {
            sk_cast_part *part = &out->part[s];
            const int v = in->layout.view_of_seat[s];
            sk_pic *p = &pics[n_pics];
            if (!(in->armed_seat_mask & (1u << s))) {
                part->why = SK_CAST_NOT_ARMED;
                continue;
            }
            if (!(running & (1u << s))) {
                part->why = SK_CAST_NO_SEAT;
                continue;
            }
            if (v < 0 || v >= in->layout.views || v >= SK_MAX_VIEWS) {
                part->kind = SK_CAST_NO_VIEW;
                part->why = SK_CAST_NO_VIEW_ROW;
                continue;
            }
            if (!sk_crop(in, v, p)) {
                part->why = SK_CAST_EMPTY_CROP;
                continue;
            }
            p->seat = s;
            sk_fit_pic(p, cap_w, cap_h, in->max_image_w[s]);
            n_pics++;
        }
        out->part[0].why = n_pics ? SK_CAST_SENT : SK_CAST_EMPTY_CROP;
    } else {
        uint32_t limit = 0u;
        for (s = 2; s <= SK_MAX_SEATS; s++) {
            const uint32_t m = in->max_image_w[s];
            if (!(running & (1u << s)) || m == 0u)
                continue;
            if (limit == 0u || m < limit)
                limit = m;
        }
        sk_whole(in, &pics[0]);
        pics[0].seat = 0;
        sk_fit_pic(&pics[0], cap_w, cap_h, limit);
        n_pics = 1;
        out->shared = 1;
    }

    sk_apply_budget(pics, n_pics, in->budget_bytes, cap_h);
    for (i = 0; i < n_pics; i++) {
        sk_emit(in, &pics[i], y, out);
        y += pics[i].eh;
    }
    out->target_h = 0u;
    for (i = 0; i < n_pics; i++) {
        const uint32_t bottom = (uint32_t)out->part[pics[i].seat].in_target.y1;
        if (bottom > out->target_h)
            out->target_h = bottom;
    }
    if (n_pics == 0)
        out->target_w = 0u;
    return n_pics;
}

const char *sk_cast_kind_name(int kind)
{
    switch (kind) {
    case SK_CAST_WHOLE_MONO: return "whole mono";
    case SK_CAST_WHOLE_STEREO: return "whole stereo";
    case SK_CAST_CROP: return "crop";
    case SK_CAST_NO_VIEW: return "no view";
    case SK_CAST_NONE:
    default: return "none";
    }
}

const char *sk_cast_why_name(int why)
{
    switch (why) {
    case SK_CAST_SENT: return "sent";
    case SK_CAST_NO_GAME: return "no game";
    case SK_CAST_NO_FRAME: return "no frame";
    case SK_CAST_EMPTY_CROP: return "empty crop";
    case SK_CAST_NO_VIEW_ROW: return "no view at this player count";
    case SK_CAST_NO_SEAT: return "no seat running";
    case SK_CAST_NOT_ARMED:
    default: return "not armed";
    }
}
