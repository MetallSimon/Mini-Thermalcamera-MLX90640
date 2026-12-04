#pragma once
#include <stdint.h>
void thermal_set_palette(int n);       /* 0 iron, 1 rainbow, 2 white hot, 3 black hot (also builds tables) */
/* prepares a frame (range, markers, labels) from 32x24 temperatures in 0.01 degC */
void thermal_prepare(const int16_t *t, float ta);
void thermal_status(const char *msg, uint16_t col);
void thermal_battery(int pct, int charging);          /* pct < 0 hides the icon */   /* text in the status line (shown on next draw) */
void thermal_draw(void);               /* draws the prepared frame to the LCD (320x240) */
int  thermal_save_bmp(void);           /* saves the prepared frame as IMG_nnnn.BMP: >0 number, <0 error */
void fmt_temp(int16_t v, char *b);
void thermal_set_labels(int16_t lo, int16_t hi, int16_t centre, float ta);
void thermal_overlay_row(int y, uint16_t *row);           /* colour bar, labels, status (x >= 288, y >= 216) */
int  bmp_save(void (*row_fn)(int y, uint16_t *row), uint16_t *rowbuf);   /* IMG_nnnn.BMP, >0 number */
void thermal_maps(const uint8_t **index32x24, const uint16_t **palette);   /* for the UVC encoder */    /* 0.01 degC -> right-aligned "-12.3" (5 chars + 0) */
