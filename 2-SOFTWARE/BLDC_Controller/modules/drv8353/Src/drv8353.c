/*
 * drv8353.c
 *
 *  Created on: 19 août 2022
 *      Author: Martin RYS
 *
 *
 *      API pour driver de moteur BLDC DRV8353 TI
 *      Prevue pour une utilisation en mode 3xPWM
 *
 *      Avant utilisation :
 *      - Definir les pins dans private defines
 *      - Entrer la configuration du driver dans DRV_REGISTER_CONFIG
 *      - Completer les fonctions drv_SPI_TransmitReceive et drv_SPI_Transmit
 *      - Si utillisation sur µcontrôleur autre que ST, remplacer les fonctions d'ecriture sur sortie
 *
 *
 *      /!\ Mise en garde /!\
 *      Pour le moteur roue :
 *      - Rapport cyclique de 5% pour amorcer la rotation
 *      - Rapport cyclique de 15% deja rapide
 *      - Faire varier le rapport cyclique de +-10 MAXIMUM pour ne pas faire tomber le banc de test
 *
 *      Pour le moteur verticalisateur monté sur verticalisateur:
 *      - Rapport cyclique de 5% pour amorcer la rotation (à vide)
 *      - Rapport cyclique de 15% deja rapide car pas de limite haute, il ne faut pas entrer en buté
 *
 */


#include "drv8353.h"
#include <stdlib.h>
#include <spi.h>
#include <main.h>


//----------------------------------------
//			PRIVATE DEFINES
//----------------------------------------
// === ENABLE ===
#define DRV_EN_Pin              ENABLE_Pin
#define DRV_EN_GPIO_Port        ENABLE_GPIO_Port


// === CALIBRATION ===
#define DRV_CAL_Pin             CAL_Pin
#define DRV_CAL_GPIO_Port       CAL_GPIO_Port


// === SPI ===
#define DRV_SPI_HANDLER         &hspi1
#define DRV_SPI_NSS_Pin         SPI_NSS_Pin
#define DRV_SPI_NSS_GPIO_Port   SPI_NSS_GPIO_Port


// === HALL SENSORS ===
#define MTR_HALL_A_Pin          HALL_A_Pin
#define MTR_HALL_A_GPIO_Port    HALL_A_GPIO_Port
#define MTR_HALL_B_Pin          HALL_B_Pin
#define MTR_HALL_B_GPIO_Port    HALL_B_GPIO_Port
#define MTR_HALL_C_Pin          HALL_C_Pin
#define MTR_HALL_C_GPIO_Port    HALL_C_GPIO_Port


// === DUTY CYCLE LIMITS ===
#define Max_DC  30
#define Min_DC  -30


// Table de commutation 6-step pour mode 3xPWM
// Validée expérimentalement - séquence halls : 1→3→2→6→4→5
// Convention: 1=PWM (high-side), 0=low (low-side ON), -1=off (flottant)
//
// Hall   a     b     c     Excitation
//  1:    1    -1     0     A+, C-
//  2:    0     1    -1     B+, A-
//  3:   -1     1     0     B+, C-
//  4:   -1     0     1     C+, B-
//  5:    1     0    -1     A+, B-
//  6:    0    -1     1     C+, A-


typedef struct {
	int8_t a;  // -1=off, 0=low, 1=PWM
	int8_t b;
	int8_t c;
} commutation_t;


static const commutation_t commutation_table[7] = {
    { 0,  0,  0},  // 0: invalid
    { 1, -1,  0},  // 1: A+, C-
    { 0,  1, -1},  // 2: B+, A-
    {-1,  1,  0},  // 3: B+, C-
    {-1,  0,  1},  // 4: C+, B-
    { 1,  0, -1},  // 5: A+, B-
    { 0, -1,  1},  // 6: C+, A-
};


static uint32_t current_duty = 0;
static volatile uint8_t force_mode = 0;


//----------------------------------------
//			PRIVATE PROTOTYPES
//----------------------------------------
void drv_sleep();
HAL_StatusTypeDef drv_wake();
HAL_StatusTypeDef drv_configuration();
HAL_StatusTypeDef drv_SPI_Transmit(uint8_t *pData);
HAL_StatusTypeDef drv_SPI_TransmitReceive(uint8_t *pTxData, uint8_t *pRxData);
void drv_setAllLow();


//----------------------------------------
//			PRIVATE DEFINITIONS
//----------------------------------------
#define SPI_DRV_WRITE 0x0000
#define SPI_DRV_READ  0x8000


// Seulement read
#define SPI_DRV_FAULT_ST 0x00
#define SPI_DRV_VGS_ST   0x01
// Ecriture et lecture
#define SPI_DRV_CNTR     0x02
#define SPI_DRV_GATE_HS  0x03
#define SPI_DRV_GATE_LS  0x04
#define SPI_DRV_CNTR_OCP 0x05
#define SPI_DRV_CNTR_CSA 0x06


uint16_t DRV_REGISTER_CONFIG[] = {
SPI_DRV_WRITE | (SPI_DRV_CNTR << 11) | 0x0020,      // mode : 3 PWM
SPI_DRV_WRITE | (SPI_DRV_GATE_HS << 11) | 0x0344,    // inchangé
SPI_DRV_WRITE | (SPI_DRV_GATE_LS << 11) | 0x0544,    // inchangé
SPI_DRV_WRITE | (SPI_DRV_CNTR_OCP << 11) | 0x0059,   // inchangé - DEAD_TIME=100ns
SPI_DRV_WRITE | (SPI_DRV_CNTR_CSA << 11) | 0x02C3    // CSA_GAIN=40V/V (bits 7:6 = 11)
};


typedef struct {
	DRV8353_MODE_t mode;
} DRV8353_t;


//----------------------------------------
//			PRIVATE VARIABLES
//----------------------------------------
DRV8353_t DRV8353;


//----------------------------------------
//			PUBLIC FUNCTIONS
//----------------------------------------


/*
 * Applique la commutation 6-step en fonction du hall_state et du duty cycle.
 * L'entrée dc doit etre comprise entre 0 et 100 (rapport cyclique en %).
 * ARR = 4250 → 40 kHz.
 */
void DRV_ApplyPWM(uint32_t dc) {
    current_duty = dc;

    GPIO_PinState hall_A = HAL_GPIO_ReadPin(MTR_HALL_A_GPIO_Port, MTR_HALL_A_Pin);
    GPIO_PinState hall_B = HAL_GPIO_ReadPin(MTR_HALL_B_GPIO_Port, MTR_HALL_B_Pin);
    GPIO_PinState hall_C = HAL_GPIO_ReadPin(MTR_HALL_C_GPIO_Port, MTR_HALL_C_Pin);

    uint8_t hall_state = (hall_A << 2) | (hall_B << 1) | hall_C;
    if (hall_state < 1 || hall_state > 6) {
        TIM1->CCR1 = 0; TIM1->CCR2 = 0; TIM1->CCR3 = 0;
        HAL_GPIO_WritePin(LA_GPIO_Port, LA_Pin, GPIO_PIN_RESET);
        HAL_GPIO_WritePin(LB_GPIO_Port, LB_Pin, GPIO_PIN_RESET);
        HAL_GPIO_WritePin(LC_GPIO_Port, LC_Pin, GPIO_PIN_RESET);
        return;
    }

    commutation_t step = commutation_table[hall_state];
    uint32_t arr = TIM1->ARR;

    TIM1->CCR1 = (step.a == 1) ? (dc * arr / 100) : 0;
    HAL_GPIO_WritePin(LA_GPIO_Port, LA_Pin, (step.a >= 0) ? GPIO_PIN_SET : GPIO_PIN_RESET);

    TIM1->CCR2 = (step.b == 1) ? (dc * arr / 100) : 0;
    HAL_GPIO_WritePin(LB_GPIO_Port, LB_Pin, (step.b >= 0) ? GPIO_PIN_SET : GPIO_PIN_RESET);

    TIM1->CCR3 = (step.c == 1) ? (dc * arr / 100) : 0;
    HAL_GPIO_WritePin(LC_GPIO_Port, LC_Pin, (step.c >= 0) ? GPIO_PIN_SET : GPIO_PIN_RESET);
}


/*
 * Permet de définir le rapport cyclique de la PWM envoyée au driver.
 * L'entrée doit être comprise entre -100 et 100 et correspond au rapport cyclique signé.
 */
void DRV_SetPWM(int32_t dc) {
	dc = abs(dc);
	if (dc > Max_DC)
		dc = Max_DC;
	DRV_ApplyPWM(dc);
}


/*
 * Permet de définir le mode de fonctionnement du DRV8353.
 * Au changement de mode, la valeur du rapport cyclique est remise à 0.
 * En cas de sortie du mode veille (SLEEP), la fonction drv_wake()
 * est appelée pour renvoyer la configuration au DRV8353 via SPI.
 */
HAL_StatusTypeDef DRV_SetMode(DRV8353_MODE_t mode) {


	HAL_StatusTypeDef status = HAL_OK;


	if (DRV8353.mode != mode) {


		if (mode < DRV_MODE_SLEEP || mode > DRV_MODE_OPERATING)
			mode = DRV_MODE_SLEEP;


		if (mode == DRV_MODE_SLEEP)
			drv_sleep();


		else if (DRV8353.mode == DRV_MODE_SLEEP)
			status |= drv_wake();


		if (status == HAL_OK)
			DRV8353.mode = mode;


		DRV_ApplyPWM(0);
		DRV_UpdateHalls();
	}
	return status;
}


/*
 * Met à jour la commutation en fonction de l'état des halls.
 * En mode OPERATING : applique la table de commutation avec le duty courant.
 * En mode ALIGN : tous les INLx à 1 (freinage).
 * Sinon : tout à 0.
 */
/*
 * Force une commutation spécifique (bypass halls).
 * Utilisé pour le self-commissioning (moteur à l'arrêt).
 * step : index dans la table (1-6), 0 = tout couper
 * dc : rapport cyclique en % (0-100)
 */
void DRV_ForceCommutation(uint8_t step, uint32_t dc) {
	if (step < 1 || step > 6) {
		force_mode = 0;
		TIM1->CCR1 = 0; TIM1->CCR2 = 0; TIM1->CCR3 = 0;
		HAL_GPIO_WritePin(LA_GPIO_Port, LA_Pin, GPIO_PIN_RESET);
		HAL_GPIO_WritePin(LB_GPIO_Port, LB_Pin, GPIO_PIN_RESET);
		HAL_GPIO_WritePin(LC_GPIO_Port, LC_Pin, GPIO_PIN_RESET);
		return;
	}

	force_mode = 1;

	commutation_t s = commutation_table[step];
	uint32_t arr = TIM1->ARR;

	TIM1->CCR1 = (s.a == 1) ? (dc * arr / 100) : 0;
	HAL_GPIO_WritePin(LA_GPIO_Port, LA_Pin, (s.a >= 0) ? GPIO_PIN_SET : GPIO_PIN_RESET);

	TIM1->CCR2 = (s.b == 1) ? (dc * arr / 100) : 0;
	HAL_GPIO_WritePin(LB_GPIO_Port, LB_Pin, (s.b >= 0) ? GPIO_PIN_SET : GPIO_PIN_RESET);

	TIM1->CCR3 = (s.c == 1) ? (dc * arr / 100) : 0;
	HAL_GPIO_WritePin(LC_GPIO_Port, LC_Pin, (s.c >= 0) ? GPIO_PIN_SET : GPIO_PIN_RESET);
}


void DRV_UpdateHalls() {
	if (force_mode) return;
	if (DRV8353.mode == DRV_MODE_OPERATING) {
		DRV_ApplyPWM(current_duty);
	} else {
		TIM1->CCR1 = 0;
		TIM1->CCR2 = 0;
		TIM1->CCR3 = 0;
		HAL_GPIO_WritePin(LA_GPIO_Port, LA_Pin,
				(DRV8353.mode == DRV_MODE_ALIGN));
		HAL_GPIO_WritePin(LB_GPIO_Port, LB_Pin,
				(DRV8353.mode == DRV_MODE_ALIGN));
		HAL_GPIO_WritePin(LC_GPIO_Port, LC_Pin,
				(DRV8353.mode == DRV_MODE_ALIGN));
	}
}


uint32_t DRV_GetDuty(void) {
    return current_duty;
}


void DRV_FaultResolution() {


	// ｡･ﾟﾟ･(>д<)･ﾟﾟ･｡		(ó﹏ò｡)


}


//----------------------------------------
//			PRIVATE FUNCTIONS
//----------------------------------------


/*
 * Permet de mettre le DRV8353 en veille en abaissant le pin ENABLE à l'état bas
 * dans cet état tous les MOSFET sont éteints, le moteur est donc en roue libre.
 * Tous les registres interne sont effacés, il faudra renvoyer le configuration via
 * SPI après le réveille (déjà inclus dans la fonction drv_Wake() ).
 */
void drv_sleep() {
	HAL_GPIO_WritePin(DRV_EN_GPIO_Port, DRV_EN_Pin, GPIO_PIN_RESET);
	DRV8353.mode = DRV_MODE_SLEEP;
	drv_setAllLow();
	HAL_Delay(2);
}


/*
 * Permet de sortir le DRV8353 du mode veille, au réveille tous les registres sont
 * effacés la configuration est donc renvoyé via SPI.
 * La valeur de la PWM est remise à 0.
 */
HAL_StatusTypeDef drv_wake() {


	drv_setAllLow(); //SET all INHx and INLx to low before switching mode


	//ENABLE DRV
	HAL_GPIO_WritePin(DRV_EN_GPIO_Port, DRV_EN_Pin, GPIO_PIN_SET);


	HAL_Delay(2); //Wait at least T_WAKE = 1ms for driver to wake up


	if (drv_configuration() != HAL_OK)
		return HAL_ERROR;


	return HAL_OK;
}


/*
 * Permet d'envoyer la configuration au DRV8353 via SPI.
 */
HAL_StatusTypeDef drv_configuration() {
	HAL_StatusTypeDef status = HAL_OK;
	//APPLY SPI CONFIG


	HAL_GPIO_WritePin(DRV_SPI_NSS_GPIO_Port, DRV_SPI_NSS_Pin, GPIO_PIN_SET);
	HAL_Delay(2);


	for (int i = 0; i < sizeof(DRV_REGISTER_CONFIG) / 2; i++) {
		status |= drv_SPI_Transmit((uint8_t*) (DRV_REGISTER_CONFIG + i));
	}


	//CHECK SPI CONFIG
	for (int16_t i = 0; i < sizeof(DRV_REGISTER_CONFIG) / 2; i++) {
		uint16_t DRV_REGISTER_RECEIVE;
		uint16_t DRV_REGISTER_READ = (DRV_REGISTER_CONFIG[i] | (1 << 15))
				& 0xF800;


		status |= drv_SPI_TransmitReceive((uint8_t*) &DRV_REGISTER_READ,
				(uint8_t*) &DRV_REGISTER_RECEIVE);


		if ((DRV_REGISTER_RECEIVE & 0x07FF)
				!= (DRV_REGISTER_CONFIG[i] & 0x07FF)) //5 MSB are dont care bits
			status = HAL_ERROR;
	}


	return status;
}


/*
 * Permet d'envoyer la trame à l'adresse pData en SPI en incluant le contrôle du pin NSS.
 */
HAL_StatusTypeDef drv_SPI_Transmit(uint8_t *pData) {
	HAL_StatusTypeDef status = HAL_OK;
	HAL_GPIO_WritePin(DRV_SPI_NSS_GPIO_Port, DRV_SPI_NSS_Pin, GPIO_PIN_RESET);
	HAL_Delay(1);
	status |= HAL_SPI_Transmit(DRV_SPI_HANDLER, pData, 1, HAL_MAX_DELAY);
	HAL_Delay(1);
	HAL_GPIO_WritePin(DRV_SPI_NSS_GPIO_Port, DRV_SPI_NSS_Pin, GPIO_PIN_SET);
	HAL_Delay(1);


	return status;
}


/*
 * Permet d'envoyer la trame à l'adresse pTxData et de stocker à
 * l'adresse pTxData la trame reçue en SPI en incluant le contrôle du pin NSS.
 */
HAL_StatusTypeDef drv_SPI_TransmitReceive(uint8_t *pTxData, uint8_t *pRxData) {
	HAL_StatusTypeDef status = HAL_OK;
	HAL_GPIO_WritePin(DRV_SPI_NSS_GPIO_Port, DRV_SPI_NSS_Pin, GPIO_PIN_RESET);
	HAL_Delay(1);
	status |= HAL_SPI_TransmitReceive(DRV_SPI_HANDLER, pTxData, pRxData, 1,
	HAL_MAX_DELAY);
	HAL_Delay(1);
	HAL_GPIO_WritePin(DRV_SPI_NSS_GPIO_Port, DRV_SPI_NSS_Pin, GPIO_PIN_SET);
	HAL_Delay(1);


	return status;
}


/*
 * Permet de mettre toute les entrées du driver à 0 (avant de l'activer ou de changer de mode par exemple)
 */
void drv_setAllLow() {
	TIM1->CCR1 = 0;
	TIM1->CCR2 = 0;
	TIM1->CCR3 = 0;
	HAL_GPIO_WritePin(LA_GPIO_Port, LA_Pin, GPIO_PIN_RESET);
	HAL_GPIO_WritePin(LB_GPIO_Port, LB_Pin, GPIO_PIN_RESET);
	HAL_GPIO_WritePin(LC_GPIO_Port, LC_Pin, GPIO_PIN_RESET);
	HAL_GPIO_WritePin(DRV_EN_GPIO_Port, DRV_EN_Pin, GPIO_PIN_RESET);
	HAL_GPIO_WritePin(DRV_CAL_GPIO_Port, DRV_CAL_Pin, GPIO_PIN_RESET);
	current_duty = 0;
}
