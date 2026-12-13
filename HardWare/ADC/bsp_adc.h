/************************************************************
 * File     : bsp_adc.h
 * Comment  : ADC0 channel driver for CIMC voltage sampling.
 *
 * 文件功能：ADC 采样的引脚与参数宏，以及三个对外函数。
 *   引脚：PC0 = ADC0 通道 10（板载 Ch0 输入）
 *   参考电压 3.3V，12 位满量程 4095
 *
 * 换接线时只改这里的宏即可，业务层不用动。
 ************************************************************/

#ifndef __BSP_ADC_H
#define __BSP_ADC_H

#include "gd32f4xx.h"
#include <stdint.h>

#define BSP_ADC_GPIO_RCU          RCU_GPIOC      // ADC 引脚所在端口的时钟
#define BSP_ADC_GPIO              GPIOC          // 端口
#define BSP_ADC_PIN               GPIO_PIN_0     // PC0
#define BSP_ADC_PERIPH_RCU        RCU_ADC0       // ADC0 时钟
#define BSP_ADC_PERIPH            ADC0           // 使用 ADC0
#define BSP_ADC_CHANNEL           ADC_CHANNEL_10 // PC0 对应通道 10
#define BSP_ADC_REF_VOLTAGE       3.3f           // 参考电压（V）
#define BSP_ADC_FULL_SCALE        4095.0f        // 12 位满量程

void bsp_adc_init(void);            // 初始化 ADC0 + PC0 模拟输入 + 自校准
uint16_t bsp_adc_read_raw(void);    // 读原始码值 0~4095
float bsp_adc_read_voltage(void);   // 读电压值 0~3.3V

#endif

/****************************End*****************************/
