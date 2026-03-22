/* USER CODE BEGIN Header */
/**
 ******************************************************************************
 * @file           : main.c
 * @brief          : Main program body
 ******************************************************************************
 * @attention
 *
 * Copyright (c) 2023 STMicroelectronics.
 * All rights reserved.
 *
 * This software is licensed under terms that can be found in the LICENSE file
 * in the root directory of this software component.
 * If no LICENSE file comes with this software, it is provided AS-IS.
 *
 ******************************************************************************
 */
/* USER CODE END Header */
/* Includes ------------------------------------------------------------------*/
#include "main.h"
#include "adc.h"
#include "dma.h"
#include "fdcan.h"
#include "spi.h"
#include "tim.h"
#include "usart.h"
#include "gpio.h"
#include <string.h>
#include <stdio.h>
#include <stdlib.h>
#include "shell.h"

/* Private includes ----------------------------------------------------------*/
/* USER CODE BEGIN Includes */
#include "drv8353.h"

extern uint16_t adc_buffer[4];
extern int32_t adc_filtered[4];
extern volatile uint8_t adc_conv_complete;
void ADC_StartMonitoring(void);

#define CAPTURE_SIZE 256
typedef struct {
	uint32_t timestamp_us;
	int16_t ia, ib, ic;
} capture_t;
extern capture_t capture_buf[CAPTURE_SIZE];
extern volatile uint16_t capture_idx;
extern volatile uint8_t capture_running;
extern volatile uint8_t capture_ready;

/* USER CODE END Includes */

/* Private typedef -----------------------------------------------------------*/

/* Private define ------------------------------------------------------------*/
#define BUFF_MAX 10
/* Private macro -------------------------------------------------------------*/

/* Private variables ---------------------------------------------------------*/
uint8_t RX_char = 0;

hShell_t hShell;

/* Private function prototypes -----------------------------------------------*/
void SystemClock_Config(void);

void ADC_StartMonitoring(void);

/* Private user code ---------------------------------------------------------*/
int __io_putchar(int ch) {
	HAL_UART_Transmit(&huart1, (uint8_t*) &ch, 1, 500);
	return ch;
}

uint8_t SerialTransmit(char *pData, uint16_t Size) {
	HAL_UART_Transmit(&huart1, (uint8_t*) pData, Size, 500);
	return 0;
}

void parseBuffer(char *buffer, int N) {

	char cmd = 0, c = 0;
	int value = 0;
	if (sscanf(&buffer[0], "%c %d%c", &cmd, &value, &c) != 2) {
		printf("Erreur: mauvais nombre d'arguments \r\n");
		printf("cmd : %c   value : %d   c: %c\r\n", cmd, value, c);
		return;
	}

	if (cmd != 'H' || cmd != 'S') {
		printf("Erreur: fonctions possibles : h,  S, C \r\n");
		return;
	}

	if (value < -100 || value > 100) {
		printf("Erreur: le rapport cyclique doit etre entre -100 et 100 \r\n");
		return;
	}

	if (cmd == 'S') {
		//DRV_SetPWM(i);
		printf("PWM : %d", value);
	}

	else if (cmd == 'H') {
		printf("H\t\t help\r\nS [-100 : 100]\t set DC\r\n");
	}
}

void HAL_UART_RxCpltCallback(UART_HandleTypeDef *huart) {
	ShellProcess(&hShell, RX_char);
	HAL_UART_Receive_IT(&huart1, &RX_char, 1);
}

int Set_SetPoint(struct hShellStruct *hShell, int argc, char **argv) {
	if (hShell == NULL || argc != 2)
		return 1;
	char str[50] = { 0 };
	sprintf(str, "DRV PWM set at %d\r\n", atoi(argv[1]));
	SerialTransmit(str, sizeof(str));
	DRV_SetPWM(atoi(argv[1]));
	return 0;
}

int Print_ADC(struct hShellStruct *hShell, int argc, char **argv) {
	(void) argc;
	(void) argv;
	char str[120] = { 0 };
	sprintf(str, "Brut  Ia=%4d Ib=%4d Ic=%4d Vbat=%4d\r\n"
			"Filtr Ia=%4ld Ib=%4ld Ic=%4ld Vbat=%4ld\r\n", adc_buffer[0],
			adc_buffer[1], adc_buffer[2], adc_buffer[3], adc_filtered[0],
			adc_filtered[1], adc_filtered[2], adc_filtered[3]);
	SerialTransmit(str, strlen(str));
	return 0;
}

int Capture_ADC(struct hShellStruct *hShell, int argc, char **argv) {
	(void) argc;
	(void) argv;
	if (capture_running) {
		SerialTransmit("Capture in progress...\r\n", 23);
		return 1;
	}
	if (capture_ready) {
		// Dump le buffer
		char str[60];
		SerialTransmit("t_us,Ia,Ib,Ic\r\n", 16);
		for (int i = 0; i < CAPTURE_SIZE; i++) {
			int len = sprintf(str, "%lu,%d,%d,%d\r\n",
					capture_buf[i].timestamp_us, capture_buf[i].ia,
					capture_buf[i].ib, capture_buf[i].ic);
			SerialTransmit(str, len);
		}
		capture_ready = 0;
		return 0;
	}
	// Lancer une nouvelle capture
	capture_idx = 0;
	capture_ready = 0;
	DWT->CYCCNT = 0;
	capture_running = 1;
	SerialTransmit("Capture started (256 samples @ 40kHz)\r\n", 39);
	return 0;
}

int Debug_Halls(struct hShellStruct *hShell, int argc, char **argv) {
	(void) argc;
	(void) argv;
	GPIO_PinState hall_A = HAL_GPIO_ReadPin(HALL_A_GPIO_Port, HALL_A_Pin);
	GPIO_PinState hall_B = HAL_GPIO_ReadPin(HALL_B_GPIO_Port, HALL_B_Pin);
	GPIO_PinState hall_C = HAL_GPIO_ReadPin(HALL_C_GPIO_Port, HALL_C_Pin);
	uint8_t state = (hall_A << 2) | (hall_B << 1) | hall_C;
	char str[60];
	int len = sprintf(str, "Hall: A=%d B=%d C=%d -> state=%d\r\n", hall_A,
			hall_B, hall_C, state);
	SerialTransmit(str, len);
	return 0;
}

/**
 * @brief  The application entry point.
 * @retval int
 */
int main(void) {

	/* MCU Configuration--------------------------------------------------------*/
	/* Reset of all peripherals, Initializes the Flash interface and the Systick. */
	HAL_Init();
	/* Configure the system clock */
	SystemClock_Config();
	/* Initialize all configured peripherals */
	MX_GPIO_Init();
	MX_DMA_Init();
	MX_ADC1_Init();
	MX_FDCAN1_Init();
	MX_SPI1_Init();
	MX_TIM1_Init();
	MX_TIM3_Init();
	MX_USART1_UART_Init();
	MX_TIM7_Init();
	MX_TIM6_Init();

	if (HAL_TIM_Base_Start(&htim1) != HAL_OK)
		Error_Handler();

	if (HAL_TIM_PWM_Start(&htim1, TIM_CHANNEL_1) != HAL_OK)
		Error_Handler();
	if (HAL_TIM_PWM_Start(&htim1, TIM_CHANNEL_2) != HAL_OK)
		Error_Handler();
	if (HAL_TIM_PWM_Start(&htim1, TIM_CHANNEL_3) != HAL_OK)
		Error_Handler();

	if (DRV_SetMode(DRV_MODE_SLEEP) != HAL_OK)
		Error_Handler();

	HAL_Delay(1000);

	if (DRV_SetMode(DRV_MODE_OPERATING) != HAL_OK)
		Error_Handler();

	HAL_Delay(3000);

	ShellInit(&hShell, &SerialTransmit);
	ShellAdd(&hShell, 'S', Set_SetPoint, "Set pwm duty cycle [-100 : 100]");
	ShellAdd(&hShell, 'P', Print_ADC, "Print ADC values (raw + filtered)");
	ShellAdd(&hShell, 'C', Capture_ADC, "Capture 256 ADC samples");
	ShellAdd(&hShell, 'D', Debug_Halls, "Debug hall sensors state");

	HAL_UART_Receive_IT(&huart1, &RX_char, 1);
	printf("console started\r\n");

	CoreDebug->DEMCR |= CoreDebug_DEMCR_TRCENA_Msk;
	DWT->CYCCNT = 0;
	DWT->CTRL |= DWT_CTRL_CYCCNTENA_Msk;

	ADC_StartMonitoring();
	printf("ADC+DMA started @ 40kHz\r\n");

	while (1) {

	}
}

void HAL_GPIO_EXTI_Callback(uint16_t GPIO_Pin) {
	DRV_UpdateHalls();
}

/**
 * @brief System Clock Configuration
 * @retval None
 */
void SystemClock_Config(void) {
	RCC_OscInitTypeDef RCC_OscInitStruct = { 0 };
	RCC_ClkInitTypeDef RCC_ClkInitStruct = { 0 };

	/** Configure the main internal regulator output voltage
	 */
	HAL_PWREx_ControlVoltageScaling(PWR_REGULATOR_VOLTAGE_SCALE1_BOOST);

	/** Initializes the RCC Oscillators according to the specified parameters
	 * in the RCC_OscInitTypeDef structure.
	 */
	RCC_OscInitStruct.OscillatorType = RCC_OSCILLATORTYPE_HSE;
	RCC_OscInitStruct.HSEState = RCC_HSE_ON;
	RCC_OscInitStruct.PLL.PLLState = RCC_PLL_ON;
	RCC_OscInitStruct.PLL.PLLSource = RCC_PLLSOURCE_HSE;
	RCC_OscInitStruct.PLL.PLLM = RCC_PLLM_DIV4;
	RCC_OscInitStruct.PLL.PLLN = 85;
	RCC_OscInitStruct.PLL.PLLP = RCC_PLLP_DIV2;
	RCC_OscInitStruct.PLL.PLLQ = RCC_PLLQ_DIV2;
	RCC_OscInitStruct.PLL.PLLR = RCC_PLLR_DIV2;
	if (HAL_RCC_OscConfig(&RCC_OscInitStruct) != HAL_OK) {
		Error_Handler();
	}

	/** Initializes the CPU, AHB and APB buses clocks
	 */
	RCC_ClkInitStruct.ClockType = RCC_CLOCKTYPE_HCLK | RCC_CLOCKTYPE_SYSCLK
			| RCC_CLOCKTYPE_PCLK1 | RCC_CLOCKTYPE_PCLK2;
	RCC_ClkInitStruct.SYSCLKSource = RCC_SYSCLKSOURCE_PLLCLK;
	RCC_ClkInitStruct.AHBCLKDivider = RCC_SYSCLK_DIV1;
	RCC_ClkInitStruct.APB1CLKDivider = RCC_HCLK_DIV1;
	RCC_ClkInitStruct.APB2CLKDivider = RCC_HCLK_DIV1;

	if (HAL_RCC_ClockConfig(&RCC_ClkInitStruct, FLASH_LATENCY_4) != HAL_OK) {
		Error_Handler();
	}
}

/* USER CODE BEGIN 4 */

/* USER CODE END 4 */

/**
 * @brief  This function is executed in case of error occurrence.
 * @retval None
 */
void Error_Handler(void) {
	/* USER CODE BEGIN Error_Handler_Debug */
	/* User can add his own implementation to report the HAL error return state */
	__disable_irq();
	DRV_SetPWM(0);
	while (1) {
	}
	/* USER CODE END Error_Handler_Debug */
}

#ifdef  USE_FULL_ASSERT
/**
 * @brief  Reports the name of the source file and the source line number
 *         where the assert_param error has occurred.
 * @param  file: pointer to the source file name
 * @param  line: assert_param error line source number
 * @retval None
 */
void assert_failed(uint8_t *file, uint32_t line)
{
	/* USER CODE BEGIN 6 */
	/* User can add his own implementation to report the file name and line number,
     ex: printf("Wrong parameters value: file %s on line %d\r\n", file, line) */
	/* USER CODE END 6 */
}
#endif /* USE_FULL_ASSERT */
