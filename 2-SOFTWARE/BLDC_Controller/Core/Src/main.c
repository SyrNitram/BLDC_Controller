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
#include "board.h"
#include "motor.h"


/* USER CODE END Includes */


/* Private typedef -----------------------------------------------------------*/


/* Private define ------------------------------------------------------------*/


/* Private macro -------------------------------------------------------------*/


/* Private variables ---------------------------------------------------------*/
uint8_t RX_char = 0;


hShell_t hShell;


/* Scheduler bare-metal : exécution différée hors IRQ */
volatile void (*pending_task)(void) = NULL;


/* Private function prototypes -----------------------------------------------*/
void SystemClock_Config(void);


/* Private user code ---------------------------------------------------------*/
int __io_putchar(int ch) {
	HAL_UART_Transmit(&huart1, (uint8_t*) &ch, 1, 500);
	return ch;
}


uint8_t SerialTransmit(char *pData, uint16_t Size) {
	HAL_UART_Transmit(&huart1, (uint8_t*) pData, Size, 500);
	return 0;
}


void HAL_UART_RxCpltCallback(UART_HandleTypeDef *huart) {
	if (angle_streaming) {
		angle_streaming = 0;  /* any key stops streaming */
	} else {
		ShellProcess(&hShell, RX_char);
	}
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


int Read_DRV(struct hShellStruct *hShell, int argc, char **argv) {
	(void) argc;
	(void) argv;
	GPIO_PinState fault = HAL_GPIO_ReadPin(nFAULT_GPIO_Port, nFAULT_Pin);
	char str[40];
	int len = sprintf(str, "nFAULT = %d (%s)\r\n", fault,
			fault ? "OK" : "FAULT!");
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
	if (HAL_TIM_PWM_Start(&htim1, TIM_CHANNEL_4) != HAL_OK)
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
	ShellAdd(&hShell, 'R', Read_DRV, "Read DRV8353 fault status");
	ShellAdd(&hShell, 'M', Motor_MeasureRL, "Self-commissioning (measure R and L)");
	ShellAdd(&hShell, 'B', Motor_PrintBEMF, "Print BEMF estimation");
	ShellAdd(&hShell, 'A', Motor_PrintAngle, "Angle: theta, omega, Ea, Eb");


	HAL_UART_Receive_IT(&huart1, &RX_char, 1);
	printf("console started\r\n");


	CoreDebug->DEMCR |= CoreDebug_DEMCR_TRCENA_Msk;
	DWT->CYCCNT = 0;
	DWT->CTRL |= DWT_CTRL_CYCCNTENA_Msk;


	ADC_StartMonitoring();
	printf("ADC+DMA started @ 40kHz\r\n");

	/* Calibration CSA hardware : CAL=1 court-circuite les entrees
	   differentielles des amplis courant du DRV8353.
	   On mesure alors le vrai offset (CSA + ADC) par phase. */
	HAL_GPIO_WritePin(CAL_GPIO_Port, CAL_Pin, GPIO_PIN_SET);
	HAL_Delay(1);  // stabilisation amplis CSA
	Board_CalibrateOffsets();
	HAL_GPIO_WritePin(CAL_GPIO_Port, CAL_Pin, GPIO_PIN_RESET);
	printf("Offsets (CAL): Ia=%ld Ib=%ld Ic=%ld\r\n",
		adc_offsets[0], adc_offsets[1], adc_offsets[2]);
	printf("Vbat = %ld mV\r\n", (int32_t)(Board_GetVbat() * 1000.0f));


	while (1) {
		if (pending_task != NULL) {
			void (*task)(void) = pending_task;
			pending_task = NULL;
			task();
		}
	}
}


void HAL_GPIO_EXTI_Callback(uint16_t GPIO_Pin) {
	if (GPIO_Pin == nFAULT_Pin) {
		DRV_SetPWM(0);
		printf("!! DRV FAULT !!\r\n");
		return;
	}
	DRV_UpdateHalls();
}




/**
  * @brief System Clock Configuration
  * @retval None
  */
void SystemClock_Config(void)
{
	RCC_OscInitTypeDef RCC_OscInitStruct = {0};
	RCC_ClkInitTypeDef RCC_ClkInitStruct = {0};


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
	if (HAL_RCC_OscConfig(&RCC_OscInitStruct) != HAL_OK)
	{
		Error_Handler();
	}


	/** Initializes the CPU, AHB and APB buses clocks
	 */
	RCC_ClkInitStruct.ClockType = RCC_CLOCKTYPE_HCLK|RCC_CLOCKTYPE_SYSCLK
			|RCC_CLOCKTYPE_PCLK1|RCC_CLOCKTYPE_PCLK2;
	RCC_ClkInitStruct.SYSCLKSource = RCC_SYSCLKSOURCE_PLLCLK;
	RCC_ClkInitStruct.AHBCLKDivider = RCC_SYSCLK_DIV1;
	RCC_ClkInitStruct.APB1CLKDivider = RCC_HCLK_DIV1;
	RCC_ClkInitStruct.APB2CLKDivider = RCC_HCLK_DIV1;


	if (HAL_RCC_ClockConfig(&RCC_ClkInitStruct, FLASH_LATENCY_4) != HAL_OK)
	{
		Error_Handler();
	}
}


/* USER CODE BEGIN 4 */


/* USER CODE END 4 */


/**
  * @brief  This function is executed in case of error occurrence.
  * @retval None
  */
void Error_Handler(void)
{
	/* USER CODE BEGIN Error_Handler_Debug */
	/* User can add his own implementation to report the HAL error return state */
	__disable_irq();
	DRV_SetPWM(0);
	while (1)
	{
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
