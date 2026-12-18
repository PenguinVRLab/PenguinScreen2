/* SPDX-FileCopyrightText: 2026 Patrick Carey
 * SPDX-License-Identifier: MIT
 */
#ifndef SEATKIT_SK_SEATHOST_H
#define SEATKIT_SK_SEATHOST_H

#include "sk_types.h"

#ifdef __cplusplus
extern "C" {
#endif

typedef struct sk_host_ops {
    uint32_t struct_size;
    uint32_t abi_version;
    void    *user;

    void (*log)(void *user, int level, const char *line);

    int (*seat_runtime)(void *user, int seat, char *dir, size_t dir_n, char *json, size_t json_n);

    const char *application_name;
    const char *engine_name;

    int (*dump_rgba)(void *user, int slot, const char *path, uint32_t w, uint32_t h, const uint32_t *rgba);

    int (*player_camera)(void *user, int player, const sk_pose *head);

    int (*seat_audio_sink)(void *user, int seat, char *name, size_t name_n);

    void (*seat_thread)(void *user, int seat);
} sk_host_ops;

#define SK_STOP_JOIN_TIMEOUT_MS 3000

#ifdef SK_HAVE_SEATS

int  sk_init(const sk_host_ops *ops);
void sk_shutdown(void);

unsigned sk_arm(sk_mode mode, unsigned seat_mask);
unsigned sk_armed_mask(void);
sk_mode  sk_mode_now(void);
void     sk_set_mode(sk_mode mode);

void sk_seats_start(unsigned *started, unsigned *refused_stuck);

unsigned sk_seats_stop(void);

sk_state    sk_seat_state(int seat);
const char *sk_state_name(sk_state s);
unsigned    sk_live_seat_mask(void);
unsigned    sk_up_seat_mask(void);
uint32_t    sk_seat_max_image_width(int seat);
uint32_t    sk_shared_max_image_width(void);

void sk_request_recenter(unsigned seat_mask, int asker);

int  sk_seat_should_run(int seat);
void sk_seat_set_state(int seat, sk_state s);
void sk_seat_set_up(int seat, int up);
void sk_seat_set_max_image_width(int seat, uint32_t w);
int  sk_seat_recenter_pending(int seat);
int  sk_seat_take_recenter(int seat);
int  sk_seat_bind_begin(int seat, const char *runtime_dir);
void sk_seat_bind_end(int seat);
int  sk_seat_bind_phase_wait(int seat);

#define SK_SEAT_HANG_MS 10000
void     sk_seat_heartbeat(int seat);
unsigned sk_seats_check_hung(void);
void     sk_seathost_test_set_hang_ms(long ms);

void sk_seathost_test_set_stop_timeout_ms(long ms);

#else
static inline int      sk_init(const sk_host_ops *ops) { (void)ops; return 0; }
static inline void     sk_shutdown(void) {}
static inline unsigned sk_arm(sk_mode m, unsigned mask) { (void)m; (void)mask; return 0u; }
static inline unsigned sk_armed_mask(void) { return 0u; }
static inline sk_mode  sk_mode_now(void) { return SK_MODE_OFF; }
static inline void     sk_set_mode(sk_mode m) { (void)m; }
static inline void     sk_seats_start(unsigned *s, unsigned *r) { if (s) *s = 0u; if (r) *r = 0u; }
static inline unsigned sk_seats_stop(void) { return 0u; }
static inline sk_state sk_seat_state(int seat) { (void)seat; return SK_STATE_IDLE; }
static inline unsigned sk_live_seat_mask(void) { return 0u; }
static inline unsigned sk_up_seat_mask(void) { return 0u; }
static inline uint32_t sk_seat_max_image_width(int seat) { (void)seat; return 0u; }
static inline uint32_t sk_shared_max_image_width(void) { return 0u; }
static inline void     sk_request_recenter(unsigned mask, int asker) { (void)mask; (void)asker; }
static inline unsigned sk_seats_check_hung(void) { return 0u; }
#endif

size_t sk_runtime_lib_from_manifest(const char *json_path, char *out, size_t out_n);

const char *sk_choose_vulkan_binding(const char *const *offered, size_t count);

typedef struct sk_observation {
    int32_t poll;
    int32_t session_state;
    int     instance_loss;
    int32_t get_system;
    int     socket_seen;
    int     socket_now;
} sk_observation;
const char *sk_runtime_failure(const sk_observation *o);

#ifdef __cplusplus
}
#endif
#endif
