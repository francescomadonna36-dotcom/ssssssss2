#ifndef RR_NOCLIP_H
#define RR_NOCLIP_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "rr_game.h"

void rr_noclip_start(void);
void rr_noclip_stop(void);
void rr_noclip_set_enabled(bool enabled);
void rr_noclip_set_hold(bool on);
bool rr_noclip_is_enabled(void);
bool rr_noclip_is_working(void);
void rr_noclip_get_status(char* out, size_t n);
void rr_noclip_set_speed(float speed, float fast_mult);
void rr_noclip_tick(uint64_t local_char_model, const RR_CAMERA* cam, uint64_t battle_model);

#endif /* RR_NOCLIP_H */