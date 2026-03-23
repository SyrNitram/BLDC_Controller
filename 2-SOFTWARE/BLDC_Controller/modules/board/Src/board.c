/*
 * board.c
 *
 * Fonctions de conversion ADC -> valeurs physiques
 * Calibration des offsets courant au demarrage
 */


#include "board.h"


/* Offsets mesures par phase (initialises au fallback theorique) */
int32_t adc_offsets[3] =
		{ BOARD_ADC_OFFSET, BOARD_ADC_OFFSET, BOARD_ADC_OFFSET };


void Board_CalibrateOffsets(void) {


	int32_t sum[3] = { 0 };


	for (int n = 0; n < BOARD_CAL_SAMPLES; n++) {


		adc_conv_complete = 0;


		while (!adc_conv_complete) {
		}


		for (int i = 0; i < 3; i++) {


			sum[i] += adc_buffer[i];


		}


	}


	for (int i = 0; i < 3; i++) {


		adc_offsets[i] = sum[i] / BOARD_CAL_SAMPLES;


	}


}


float Board_AdcToAmps(int32_t adc_raw, uint8_t phase) {
    int32_t offset = (phase < 3) ? adc_offsets[phase] : BOARD_ADC_OFFSET;
    /* Convention DRV8353 CSA (datasheet Eq.3) : I = (VREF/2 - Vso) / (G * R)
       => signe inverse : offset - raw, pas raw - offset */
    return (float)(offset - adc_raw) * BOARD_I_SCALE;
}


float Board_AdcToVbat(int32_t adc_raw) {
    return (float)adc_raw * BOARD_VBAT_SCALE;
}


float Board_GetVbat(void) {
    return Board_AdcToVbat(adc_filtered[3]);
}


float Board_GetCurrent(uint8_t phase) {
    if (phase > 2) return 0.0f;
    return Board_AdcToAmps(adc_filtered[phase], phase);
}
