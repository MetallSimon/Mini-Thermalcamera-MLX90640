#pragma once
#include <stdint.h>
/* MLX90640 calibration + temperature calculation (port of the Melexis reference API, Apache-2.0).
 * Hardware independent so it can be tested on a PC. */
typedef struct {
    int16_t kVdd, vdd25;
    float KvPTAT, KtPTAT, alphaPTAT;
    uint16_t vPTAT25;
    int16_t gainEE;
    float tgc, cpKv, cpKta, KsTa;
    uint8_t resolutionEE, calibrationModeEE;
    float ksTo[5];
    int16_t ct[5];
    uint16_t alpha[768]; uint8_t alphaScale;
    int16_t offset[768];
    int8_t kta[768];     uint8_t ktaScale;
    int8_t kv[768];      uint8_t kvScale;
    float cpAlpha[2];
    int16_t cpOffset[2];
    float ilChessC[3];
} mlx_params_t;

void mlx_extract(const uint16_t *ee, mlx_params_t *p);
/* frame: 834 words (768 px + 64 aux + ctrl reg + subpage). Updates only the pixels of that subpage.
 * out: temperatures in 0.01 degC. Returns ambient temperature (degC). */
float mlx_calc(const uint16_t *frame, const mlx_params_t *p, float emissivity, int16_t *out, float *vdd_out);
