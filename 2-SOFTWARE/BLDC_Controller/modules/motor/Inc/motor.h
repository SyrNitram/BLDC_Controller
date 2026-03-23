/*
 * motor.h
 *
 * Module moteur : parametres, self-commissioning, estimation angle BEMF
 */

#ifndef MOTOR_H
#define MOTOR_H

#include <stdint.h>
#include "shell.h"

typedef struct {
    float R;          // Resistance par phase (Ohm)
    float L;          // Inductance par phase (Henry)
    float R_2ph;      // Resistance 2 phases serie (Ohm)
    float L_2ph;      // Inductance 2 phases serie (Henry)
    float Vbat;       // Tension bus au moment de la mesure (V)
    float I_dc;       // Courant DC mesure (A)
    uint8_t valid;    // 1 si self-commissioning OK
} MotorParams_t;

extern MotorParams_t motorParams;

/* Shell callback (commande M) - planifie via pending_task */
int Motor_MeasureRL(struct hShellStruct *hShell, int argc, char **argv);

/* Procedure self-commissioning - executee hors IRQ */
void Motor_SelfCommissioning(void);

/* BEMF estimation vectorielle (alpha-beta) + angle */
typedef struct {
    float e_alpha;      // BEMF axe alpha (V)
    float e_beta;       // BEMF axe beta (V)
    float theta_e;      // Angle electrique estime (rad, 0..2*PI)
    float omega_e;      // Vitesse electrique estimee (rad/s)
    float bemf_mag;     // Module BEMF (V)
} MotorBEMF_t;

extern volatile MotorBEMF_t motorBEMF;

void Motor_UpdateBEMF(void);
int Motor_PrintBEMF(struct hShellStruct *hShell, int argc, char **argv);
int Motor_PrintAngle(struct hShellStruct *hShell, int argc, char **argv);

/* Streaming angle continu (commande A) */
extern volatile uint8_t angle_streaming;
void Motor_StreamAngle(void);

#endif /* MOTOR_H */
