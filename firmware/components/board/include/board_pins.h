#pragma once
#include "driver/gpio.h"

/* Single production pin map. Values are intentionally not overridable per component. */
#define BOARD_KEY_LEFT_GPIO         GPIO_NUM_0
#define BOARD_VBUS_ADC_GPIO         GPIO_NUM_1
#define BOARD_BATTERY_ADC_GPIO      GPIO_NUM_2
#define BOARD_BAT_EN_GPIO            GPIO_NUM_3
#define BOARD_KEY_POWER_GPIO        GPIO_NUM_4
#define BOARD_LCD_DC_GPIO           GPIO_NUM_5
#define BOARD_LCD_TE_GPIO           GPIO_NUM_6
#define BOARD_AMP_WS_GPIO           GPIO_NUM_7
#define BOARD_AMP_DATA_GPIO         GPIO_NUM_8
#define BOARD_SD_D1_GPIO            GPIO_NUM_9
#define BOARD_SD_D2_GPIO            GPIO_NUM_10
#define BOARD_LCD_SCK_GPIO          GPIO_NUM_11
#define BOARD_LCD_MOSI_GPIO         GPIO_NUM_12
#define BOARD_SD_CLK_GPIO           GPIO_NUM_13
#define BOARD_SD_D0_GPIO            GPIO_NUM_14
#define BOARD_SD_D3_GPIO            GPIO_NUM_15
#define BOARD_SD_CD_GPIO            GPIO_NUM_16 /* Schematic net only. Card detect is inactive. */
#define BOARD_TOUCH_INT_GPIO        GPIO_NUM_17
#define BOARD_CHARGER_STATUS_GPIO   GPIO_NUM_18
#define BOARD_USB_DM_GPIO           GPIO_NUM_19
#define BOARD_USB_DP_GPIO           GPIO_NUM_20
#define BOARD_SD_CMD_GPIO           GPIO_NUM_21
#define BOARD_I2C_SDA_GPIO          GPIO_NUM_38
#define BOARD_I2C_SCL_GPIO          GPIO_NUM_39
#define BOARD_LCD_CS_GPIO           GPIO_NUM_40
#define BOARD_PANEL_RESET_GPIO      GPIO_NUM_41
#define BOARD_AMP_BCLK_GPIO          GPIO_NUM_42
#define BOARD_UART_TX_GPIO          GPIO_NUM_43
#define BOARD_UART_RX_GPIO          GPIO_NUM_44
#define BOARD_AMP_EN_GPIO            GPIO_NUM_45
#define BOARD_KEY_RIGHT_GPIO        GPIO_NUM_46
/* U10 LMD2718T261-OA1 only: L/R tied to GND. U9 is not populated. */
#define BOARD_MIC_CLK_GPIO          GPIO_NUM_47
#define BOARD_MIC_DATA_GPIO         GPIO_NUM_48
#define BOARD_I2C_PORT              0
#define BOARD_MIC_I2S_PORT          0
#define BOARD_AMP_I2S_PORT          1
