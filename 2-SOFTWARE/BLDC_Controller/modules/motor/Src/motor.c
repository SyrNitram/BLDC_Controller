/*
 * motor.c
 *
 * Self-commissioning : mesure R et L du moteur
 * Calcul automatique en valeurs physiques
 */

#include "motor.h"
#include "board.h"
#include "drv8353.h"
#include "main.h"
#include <stdio.h>
#include <string.h>

/* Scheduler bare-metal (defini dans main.c) */
extern volatile void (*pending_task)(void);
extern uint8_t SerialTransmit(char *pData, uint16_t Size);

/* Parametres moteur globaux */
MotorParams_t motorParams = {0};

/* Constantes self-commissioning */
#define COMMISSIONING_DC          5      /* duty cycle % */
#define COMMISSIONING_SETTLE_MS   500    /* temps stabilisation ms */
#define L_SAMPLES_FIT             10     /* samples pour calcul dI/dt */


int Motor_MeasureRL(struct hShellStruct *hShell, int argc, char **argv) {
    (void) hShell; (void) argc; (void) argv;
    if (pending_task != NULL) {
        SerialTransmit("Task busy\r\n", 11);
        return 1;
    }
    pending_task = Motor_SelfCommissioning;
    return 0;
}


void Motor_SelfCommissioning(void) {
    char str[100];
    int len;

    SerialTransmit("=== Self-commissioning ===\r\n", 28);

    float vbat = Board_GetVbat();
    float v_applied = (float)COMMISSIONING_DC / 100.0f * vbat;

    len = sprintf(str, "Vbat = %ld mV, Duty = %d%%, V_applied = %ld mV\r\n",
        (int32_t)(vbat * 1000.0f), COMMISSIONING_DC,
        (int32_t)(v_applied * 1000.0f));
    SerialTransmit(str, len);

    /* === Mesure R (regime permanent, step 5: A+B-) === */
    /* En step 5 le courant coule dans la phase B (low-side).
       Avec la convention DRV8353 Eq.3, Ib est positif. */
    SerialTransmit("Mesure R (step 5: A+B-)...\r\n", 29);
    DRV_ForceCommutation(5, COMMISSIONING_DC);
    HAL_Delay(COMMISSIONING_SETTLE_MS);

    float Ia = Board_GetCurrent(0);
    float Ib = Board_GetCurrent(1);
    float I_meas = Ib;  /* phase low-side = reference */

    len = sprintf(str, "Ia = %ld mA  Ib = %ld mA (ref=Ib)\r\n",
        (int32_t)(Ia * 1000.0f), (int32_t)(Ib * 1000.0f));
    SerialTransmit(str, len);

    if (I_meas < 0.1f) {
        SerialTransmit("ERREUR: courant trop faible\r\n", 29);
        DRV_ForceCommutation(0, 0);
        return;
    }

    float R_2ph = v_applied / I_meas;

    /* Couper, attendre retour a zero */
    DRV_ForceCommutation(0, 0);
    HAL_Delay(200);

    /* === Mesure L (echelon de tension) === */
    SerialTransmit("Mesure L (echelon)...\r\n", 23);
    capture_idx = 0;
    capture_ready = 0;
    DWT->CYCCNT = 0;
    capture_running = 1;

    DRV_ForceCommutation(5, COMMISSIONING_DC);
    while (capture_running) {}
    DRV_ForceCommutation(0, 0);

    /* Calcul dI/dt sur les premiers samples apres debut de montee.
       On mesure sur la phase B (low-side en step 5).
       Avec convention Eq.3 : Ib positif quand courant coule,
       donc on cherche Ib > seuil (en Amps, pas en ADC brut). */
    int start_idx = -1;
    for (int i = 0; i < CAPTURE_SIZE - L_SAMPLES_FIT; i++) {
        float Ib_i = Board_AdcToAmps(capture_buf[i].ib, 1);
        if (Ib_i > 0.5f) {  /* seuil 500mA */
            start_idx = i;
            break;
        }
    }

    float L_2ph = 0.0f;
    if (start_idx >= 0 && (start_idx + L_SAMPLES_FIT) < CAPTURE_SIZE) {
        float I_start = Board_AdcToAmps(capture_buf[start_idx].ib, 1);
        float I_end   = Board_AdcToAmps(capture_buf[start_idx + L_SAMPLES_FIT].ib, 1);
        float dt = (float)(capture_buf[start_idx + L_SAMPLES_FIT].timestamp_us
                    - capture_buf[start_idx].timestamp_us) * 1e-6f;

        float dI_dt = (I_end - I_start) / dt;
        if (dI_dt > 0.1f) {
            L_2ph = v_applied / dI_dt;
        }
    }

    /* === Stocker resultats === */
    motorParams.R_2ph = R_2ph;
    motorParams.L_2ph = L_2ph;
    motorParams.R     = R_2ph / 2.0f;
    motorParams.L     = L_2ph / 2.0f;
    motorParams.Vbat  = vbat;
    motorParams.I_dc  = I_meas;
    motorParams.valid  = (L_2ph > 0.0f) ? 1 : 0;

    /* === Afficher resultats === */
    SerialTransmit("\r\n=== Resultats ===\r\n", 21);
    len = sprintf(str, "R = %ld mOhm/phase (%ld mOhm 2ph)\r\n",
        (int32_t)(motorParams.R * 1000.0f),
        (int32_t)(motorParams.R_2ph * 1000.0f));
    SerialTransmit(str, len);
    len = sprintf(str, "L = %ld uH/phase (%ld uH 2ph)\r\n",
        (int32_t)(motorParams.L * 1e6f),
        (int32_t)(motorParams.L_2ph * 1e6f));
    SerialTransmit(str, len);
    len = sprintf(str, "Tau = %ld us\r\n",
        (int32_t)(motorParams.L_2ph / motorParams.R_2ph * 1e6f));
    SerialTransmit(str, len);
    len = sprintf(str, "I_dc = %ld mA, Vbat = %ld mV\r\n",
        (int32_t)(motorParams.I_dc * 1000.0f),
        (int32_t)(motorParams.Vbat * 1000.0f));
    SerialTransmit(str, len);
    len = sprintf(str, "Valid = %d\r\n", motorParams.valid);
    SerialTransmit(str, len);

    /* Dump les 30 premiers samples pour verification */
    SerialTransmit("\r\nt_us,Ia,Ib,Ic\r\n", 17);
    int n = (capture_idx < 30) ? capture_idx : 30;
    for (int i = 0; i < n; i++) {
        len = sprintf(str, "%lu,%d,%d,%d\r\n",
            capture_buf[i].timestamp_us, capture_buf[i].ia,
            capture_buf[i].ib, capture_buf[i].ic);
        SerialTransmit(str, len);
    }

    SerialTransmit("Done. Use C for full capture.\r\n", 31);
    capture_ready = 1;
}


/* ===== BEMF estimation vectorielle (alpha-beta) ===== */

#include <math.h>

/* Constantes */
#define BEMF_EMA_ALPHA    0.03125f     /* 1/32 — filtre EMA sur Ea, Eb */
#define OMEGA_EMA_ALPHA   0.0625f      /* 1/16 — filtre EMA sur omega */
#define TS                0.000025f    /* 25 us = 1/40kHz */
#define TWO_PI            6.2831853f
#define SQRT3_INV         0.57735027f  /* 1/sqrt(3) */

/* Etat observateur BEMF */
volatile MotorBEMF_t motorBEMF = {0};

/* Courants precedents pour derivation numerique (repere abc) */
static float I_a_prev = 0.0f;
static float I_b_prev = 0.0f;

/* Angle precedent pour calcul omega */
static float theta_prev = 0.0f;

/* Stats BEMF accumulees entre deux appels de la commande B */
static volatile float bemf_stat_min = 0.0f;
static volatile float bemf_stat_max = 0.0f;
static volatile float bemf_stat_sum = 0.0f;
static volatile uint32_t bemf_stat_n = 0;

extern uint32_t DRV_GetDuty(void);

/* Flag streaming angle (commande A) — mis a 0 par UART RX pour arreter */
volatile uint8_t angle_streaming = 0;


/*
 * Motor_UpdateBEMF — appelee depuis HAL_ADC_ConvCpltCallback @ 40 kHz
 *
 * 1. Mesure Ia, Ib (Ic = -Ia - Ib par Kirchhoff)
 * 2. Clarke : Ia, Ib → Ialpha, Ibeta
 * 3. Derivation numerique dIalpha/dt, dIbeta/dt
 * 4. Reconstruction tension appliquee Valpha, Vbeta a partir des CCR + Vbat
 * 5. Equation moteur : E = V - R*I - L*dI/dt  (dans le repere alpha-beta)
 * 6. theta = atan2(-Ealpha, Ebeta)   [convention BEMF trapezoidale]
 * 7. omega = d(theta)/dt filtre
 */
void Motor_UpdateBEMF(void) {
    if (!motorParams.valid) return;

    uint32_t duty = DRV_GetDuty();

    /* --- 1. Mesure courants phases (convention DRV8353 Eq.3) --- */
    float Ia = Board_AdcToAmps(adc_buffer[0], 0);
    float Ib = Board_AdcToAmps(adc_buffer[1], 1);
    /* Ic = -Ia - Ib (Kirchhoff, pas besoin de le mesurer) */

    /* --- 2. Clarke (amplitude-invariant) --- */
    /* Ialpha = Ia
       Ibeta  = (Ia + 2*Ib) / sqrt(3) */
    float I_alpha = Ia;
    float I_beta  = (Ia + 2.0f * Ib) * SQRT3_INV;

    /* --- 3. Pre-filtrage courants + derivation numerique dI/dt --- */
    /* EMA (alpha=1/8) sur courants avant derivation pour reduire bruit */
    float Ia_f = I_a_prev + (Ia - I_a_prev) * 0.125f;
    float Ib_f = I_b_prev + (Ib - I_b_prev) * 0.125f;
    float dIa_dt = (Ia_f - I_a_prev) / TS;
    float dIb_dt = (Ib_f - I_b_prev) / TS;
    I_a_prev = Ia_f;
    I_b_prev = Ib_f;

    /* dI_alpha/dt et dI_beta/dt (meme Clarke sur les derivees) */
    float dI_alpha_dt = dIa_dt;
    float dI_beta_dt  = (dIa_dt + 2.0f * dIb_dt) * SQRT3_INV;

    /* --- 4. Reconstruction tension en alpha-beta (6-step) --- */
    /* Lecture etat halls pour determiner la commutation active.
       En 6-step, Vn = duty * Vbat / 2 (neutre virtuel).
       Phase PWM:   V_pn = +Vhalf
       Phase LOW:   V_pn = -Vhalf
       Phase FLOAT: V_pn = 0  (pas de courant => pas de chute) */
    GPIO_PinState hA = HAL_GPIO_ReadPin(HALL_A_GPIO_Port, HALL_A_Pin);
    GPIO_PinState hB = HAL_GPIO_ReadPin(HALL_B_GPIO_Port, HALL_B_Pin);
    GPIO_PinState hC = HAL_GPIO_ReadPin(HALL_C_GPIO_Port, HALL_C_Pin);
    uint8_t hall = (hA << 2) | (hB << 1) | hC;

    /* Table commutation : 1=PWM (high), 0=LOW (low-side ON), -1=FLOAT */
    static const int8_t comm[7][3] = {
        { 0,  0,  0},  /* 0: invalid */
        { 1, -1,  0},  /* 1: A+, C- */
        { 0,  1, -1},  /* 2: B+, A- */
        {-1,  1,  0},  /* 3: B+, C- */
        {-1,  0,  1},  /* 4: C+, B- */
        { 1,  0, -1},  /* 5: A+, B- */
        { 0, -1,  1},  /* 6: C+, A- */
    };

    float V_alpha, V_beta;

    if (duty == 0 || hall < 1 || hall > 6) {
        V_alpha = 0.0f;
        V_beta  = 0.0f;
    } else {
        float vbat = Board_AdcToVbat(adc_buffer[3]);
        float Vhalf = (float)duty / 100.0f * vbat * 0.5f;

        float Va_pn = (comm[hall][0] == 1) ?  Vhalf :
                      (comm[hall][0] == 0) ? -Vhalf : 0.0f;
        float Vb_pn = (comm[hall][1] == 1) ?  Vhalf :
                      (comm[hall][1] == 0) ? -Vhalf : 0.0f;

        /* Clarke (amplitude-invariant) */
        V_alpha = Va_pn;
        V_beta  = (Va_pn + 2.0f * Vb_pn) * SQRT3_INV;
    }

    /* --- 5. Equation moteur : E = V - R*I - L*dI/dt --- */
    /* On utilise R et L par phase (pas 2ph) car on est en alpha-beta
       qui est equivalent a une phase. */
    float E_alpha = V_alpha - motorParams.R * I_alpha - motorParams.L * dI_alpha_dt;
    float E_beta  = V_beta  - motorParams.R * I_beta  - motorParams.L * dI_beta_dt;

    /* --- Filtre EMA sur E_alpha, E_beta --- */
    float ea_filt = motorBEMF.e_alpha + (E_alpha - motorBEMF.e_alpha) * BEMF_EMA_ALPHA;
    float eb_filt = motorBEMF.e_beta  + (E_beta  - motorBEMF.e_beta)  * BEMF_EMA_ALPHA;

    /* --- 6. Estimation angle theta --- */
    /* Convention PMSM/BLDC : theta = atan2(-E_alpha, E_beta)
       Car BEMF_alpha = -|E|*sin(theta), BEMF_beta = |E|*cos(theta) */
    float theta = atan2f(-ea_filt, eb_filt);
    if (theta < 0.0f) theta += TWO_PI;  /* ramener dans [0, 2*PI] */

    /* --- 7. Estimation omega (vitesse electrique) --- */
    float dtheta = theta - theta_prev;
    /* Gestion du wrap-around */
    if (dtheta > 3.14159f) dtheta -= TWO_PI;
    if (dtheta < -3.14159f) dtheta += TWO_PI;
    float omega_inst = dtheta / TS;
    float omega_filt = motorBEMF.omega_e + (omega_inst - motorBEMF.omega_e) * OMEGA_EMA_ALPHA;
    theta_prev = theta;

    /* --- 8. Module BEMF --- */
    float mag = sqrtf(ea_filt * ea_filt + eb_filt * eb_filt);

    /* --- Stocker resultats (volatile, lu depuis shell) --- */
    motorBEMF.e_alpha = ea_filt;
    motorBEMF.e_beta  = eb_filt;
    motorBEMF.theta_e = theta;
    motorBEMF.omega_e = omega_filt;
    motorBEMF.bemf_mag = mag;

    /* --- Stats pour commande B --- */
    if (duty > 0) {
        if (bemf_stat_n == 0) {
            bemf_stat_min = mag;
            bemf_stat_max = mag;
            bemf_stat_sum = mag;
        } else {
            if (mag < bemf_stat_min) bemf_stat_min = mag;
            if (mag > bemf_stat_max) bemf_stat_max = mag;
            bemf_stat_sum += mag;
        }
        bemf_stat_n++;
    }
}


int Motor_PrintBEMF(struct hShellStruct *hShell, int argc, char **argv) {
    (void) hShell; (void) argc; (void) argv;

    if (!motorParams.valid) {
        SerialTransmit("Run M first (need R, L)\r\n", 25);
        return 1;
    }

    uint32_t duty = DRV_GetDuty();
    float vbat = Board_GetVbat();

    char str[140];
    int len;

    len = sprintf(str, "Duty=%lu%% Vbat=%ldmV\r\n",
        duty, (int32_t)(vbat * 1000.0f));
    SerialTransmit(str, len);

    len = sprintf(str, "Ea=%ld mV  Eb=%ld mV  |E|=%ld mV\r\n",
        (int32_t)(motorBEMF.e_alpha * 1000.0f),
        (int32_t)(motorBEMF.e_beta * 1000.0f),
        (int32_t)(motorBEMF.bemf_mag * 1000.0f));
    SerialTransmit(str, len);

    len = sprintf(str, "theta=%ld deg  omega=%ld rad/s\r\n",
        (int32_t)(motorBEMF.theta_e * 180.0f / 3.14159f),
        (int32_t)(motorBEMF.omega_e));
    SerialTransmit(str, len);

    if (bemf_stat_n > 0) {
        float avg = bemf_stat_sum / (float)bemf_stat_n;
        len = sprintf(str, "|E| stats (N=%lu): min=%ld  max=%ld  moy=%ld mV\r\n",
            bemf_stat_n,
            (int32_t)(bemf_stat_min * 1000.0f),
            (int32_t)(bemf_stat_max * 1000.0f),
            (int32_t)(avg * 1000.0f));
        SerialTransmit(str, len);
    } else {
        SerialTransmit("|E| stats: aucun echantillon (duty=0?)\r\n", 42);
    }

    /* Reset stats pour le prochain appel */
    bemf_stat_n = 0;
    bemf_stat_sum = 0.0f;

    return 0;
}


int Motor_PrintAngle(struct hShellStruct *hShell, int argc, char **argv) {
    (void) hShell; (void) argc; (void) argv;

    if (!motorParams.valid) {
        SerialTransmit("Run M first (need R, L)\r\n", 25);
        return 1;
    }
    if (pending_task != NULL) {
        SerialTransmit("Task busy\r\n", 11);
        return 1;
    }
    pending_task = Motor_StreamAngle;
    return 0;
}


/*
 * Motor_StreamAngle — streaming continu @ ~20 Hz
 * Affiche theta_BEMF, theta_halls, omega, Ea, Eb en boucle.
 * S'arrete quand angle_streaming est mis a 0 (par HAL_UART_RxCpltCallback).
 */
void Motor_StreamAngle(void) {
    static const int16_t hall_angle_deg[7] = {0, 0, 120, 60, 240, 300, 180};
    char str[120];
    int len;

    angle_streaming = 1;
    SerialTransmit("Streaming angle (any key to stop)...\r\n", 39);

    while (angle_streaming) {
        /* Snapshot BEMF */
        float theta_deg = motorBEMF.theta_e * 180.0f / 3.14159f;
        float omega     = motorBEMF.omega_e;
        float ea        = motorBEMF.e_alpha * 1000.0f;
        float eb        = motorBEMF.e_beta  * 1000.0f;
        float mag       = motorBEMF.bemf_mag * 1000.0f;

        /* Halls */
        GPIO_PinState hA = HAL_GPIO_ReadPin(HALL_A_GPIO_Port, HALL_A_Pin);
        GPIO_PinState hB = HAL_GPIO_ReadPin(HALL_B_GPIO_Port, HALL_B_Pin);
        GPIO_PinState hC = HAL_GPIO_ReadPin(HALL_C_GPIO_Port, HALL_C_Pin);
        uint8_t hall = (hA << 2) | (hB << 1) | hC;
        int16_t hall_deg = (hall >= 1 && hall <= 6) ? hall_angle_deg[hall] : -1;

        len = sprintf(str, "th=%3ld  hall=%3d  w=%5ld  |E|=%4ld  Ea=%5ld Eb=%5ld\r\n",
            (int32_t)theta_deg, hall_deg, (int32_t)omega,
            (int32_t)mag, (int32_t)ea, (int32_t)eb);
        SerialTransmit(str, len);

        HAL_Delay(50);  /* ~20 Hz */
    }

    SerialTransmit("Stopped.\r\n", 10);
}
