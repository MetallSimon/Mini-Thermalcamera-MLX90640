#pragma once
#include <stdint.h>
enum { EV_WL = 1, EV_WR = 2, EV_PRESS = 4, EV_LEFT = 8, EV_LEFT_LONG = 16, EV_RIGHT = 32 };
uint8_t input_poll(void);   /* call often; returns event bitmask */
