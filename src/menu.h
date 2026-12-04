#pragma once
#include <stdint.h>
typedef struct { float ta, vdd, fps; } menu_info_t;
void menu_open(void);
/* handles one event bitmask; returns 0 = menu closed, 1 = still open, 2 = open gallery, 3 = USB drive, 4 = USB stream, 5 = USB webcam, 6 = super-res */
int  menu_event(uint8_t ev, const menu_info_t *info);
