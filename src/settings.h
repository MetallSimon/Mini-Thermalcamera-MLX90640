#pragma once
#include <stdint.h>
typedef struct {
    uint16_t magic;
    uint8_t  palette;      /* 0 iron, 1 rainbow, 2 white hot, 3 black hot */
    uint8_t  range_auto;   /* 1 = auto range */
    int16_t  range_min;    /* degC, manual range */
    int16_t  range_max;
    uint8_t  emis;         /* emissivity x100 */
    uint8_t  refresh;      /* MLX refresh code: 2 = 2 Hz, 3 = 4 Hz, 4 = 8 Hz (per subpage) */
    uint8_t  markers;      /* hot/cold spot markers */
    uint8_t  pad;
    uint16_t bat_div;      /* battery divider ratio x 1000 (calibration), default 1300 */
    uint16_t sum;
} settings_t;
extern settings_t g_set;
void settings_load(void);
void settings_save(void);
