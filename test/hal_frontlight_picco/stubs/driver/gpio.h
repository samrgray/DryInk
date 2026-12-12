#pragma once
// Shadows the SDK FrontlightManager host stub, which at the pinned SDK commit
// lacks gpio_set_level() that BoardConfig.h now calls on Picco.
using gpio_num_t = int;
inline void gpio_hold_dis(int) {}
inline void gpio_hold_en(int) {}
inline void gpio_set_level(int, int) {}
