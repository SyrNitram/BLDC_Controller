/*
 * board.h
 *
 * Abstraction hardware de la carte PCB
 * Constantes de conversion ADC, courant, tension
 * Système de capture
 */


#ifndef BOARD_H
#define BOARD_H


#include <stdint.h>


/* ===== Constantes hardware PCB ===== */


// Shunts de courant
#define BOARD_SHUNT_R         0.002f      // 2 mOhm
#define BOARD_CSA_GAIN        40.0f       // DRV8353 default (reg 0x06)


// ADC
#define BOARD_ADC_VREF        3.3f
#define BOARD_ADC_RES         4096.0f
#define BOARD_ADC_OFFSET      2047        // milieu 12 bits
#define BOARD_CAL_SAMPLES     256       // nombre de samples pour calibration offsets


// Diviseur tension bus
#define BOARD_VBAT_R_HIGH     82000.0f    // 82 kOhm
#define BOARD_VBAT_R_LOW      5000.0f     // 5 kOhm
#define BOARD_VBAT_RATIO      ((BOARD_VBAT_R_HIGH + BOARD_VBAT_R_LOW) / BOARD_VBAT_R_LOW)


// Facteurs de conversion pre-calcules
#define BOARD_I_SCALE         (BOARD_ADC_VREF / (BOARD_ADC_RES * BOARD_SHUNT_R * BOARD_CSA_GAIN))
#define BOARD_VBAT_SCALE      (BOARD_ADC_VREF / BOARD_ADC_RES * BOARD_VBAT_RATIO)




/* ===== Systeme de capture ===== */


#define CAPTURE_SIZE 256


typedef struct {
    uint32_t timestamp_us;
    int16_t ia, ib, ic;
} capture_t;




/* ===== Variables globales (definies dans adc.c) ===== */


extern uint16_t adc_buffer[4];
extern int32_t adc_filtered[4];
extern volatile uint8_t adc_conv_complete;
extern capture_t capture_buf[CAPTURE_SIZE];
extern volatile uint16_t capture_idx;
extern volatile uint8_t capture_running;
extern volatile uint8_t capture_ready;


void ADC_StartMonitoring(void);
/* ===== Calibration offsets ===== */
extern int32_t adc_offsets[3];          // offsets mesures par phase (fallback = BOARD_ADC_OFFSET)
void Board_CalibrateOffsets(void);


/* ===== Fonctions de conversion ===== */


float Board_AdcToAmps(int32_t adc_raw, uint8_t phase);
float Board_AdcToVbat(int32_t adc_raw);
float Board_GetVbat(void);
float Board_GetCurrent(uint8_t phase);


#endif /* BOARD_H */
