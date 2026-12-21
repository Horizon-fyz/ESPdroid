#pragma once

#include "ed_sys.h"

#ifdef __cplusplus
extern "C" {
#endif

void ed_hw_init(void);
void ed_hw_tick(void);
const ed_hw_status_t *ed_hw_status(void);
int ed_hw_activate(int mask);
void ed_hw_deactivate(int mask);
void ed_hw_haptic(int percent, int ms);
int ed_hw_sound(int event);
int ed_hw_set_volume(int pct);
void ed_hw_power_off(void);

#ifdef __cplusplus
}
#endif
