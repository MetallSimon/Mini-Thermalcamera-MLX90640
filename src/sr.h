#pragma once
#include <stdint.h>
#include "mlx_calc.h"
/* Super-resolution from hand-held micro movement.
 * sr_run: records a burst, processes it and shows the result until the user leaves.
 * It uses the memory of *params as scratch: the caller must re-read the sensor calibration afterwards. */
void sr_run(mlx_params_t *params, int16_t *temps);

/* building blocks (also used by the PC test) */
#define SR_N    40               /* half-frames recorded */
#define SR_S    4                /* upscale factor -> 128 x 96 */
#define SR_W    (32 * SR_S)
#define SR_H    (24 * SR_S)
#define SR_REC  1538             /* record: subpage, flags, 768 x int16 */
typedef struct {
    float dx[SR_N], dy[SR_N], off[SR_N];
    uint8_t ok[SR_N];
    int used;
    float spread;
    int16_t lo, hi;
} sr_info_t;
int  sr_process(void *scratch, uint32_t scratch_size, int16_t *ref, int16_t *cur, sr_info_t *info,
                void (*progress)(int pct));
