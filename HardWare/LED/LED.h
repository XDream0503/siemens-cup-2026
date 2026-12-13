/************************************************************
 * 版权：2025CIMC Copyright。
 * 文件：led.h
 * 作者: Lingyu Meng
 * 平台: 2025CIMC IHD-V04
 * 版本: Lingyu Meng     2025/2/16     V0.01    original
 *
 * 文件功能：LED 引脚与开关宏。
 *   高电平点亮（gpio_bit_set），低电平熄灭（gpio_bit_reset）。
 *   本工程实际只用到 LED1（运行指示）和 LED2（超限报警），
 *   LED3/LED4 保留宏备用。
 ************************************************************/
#ifndef __LED_H
#define __LED_H

/************************* 头文件 *************************/

#include "HeaderFiles.h"

/************************* 宏定义 *************************/

//定义第一颗LED状态函数：PA4，采样运行时闪烁
#define    LED1_OFF()      gpio_bit_reset(GPIOA, GPIO_PIN_4) 	 // 低电平   关灯
#define    LED1_ON()       gpio_bit_set(GPIOA, GPIO_PIN_4)       // 高电平   开灯

//定义第二颗LED状态函数：PA5，工程值超阈值时点亮
#define    LED2_OFF()      gpio_bit_reset(GPIOA, GPIO_PIN_5) 	 // 低电平   关灯
#define    LED2_ON()       gpio_bit_set(GPIOA, GPIO_PIN_5)       // 高电平   开灯

//定义第三颗LED状态函数：PA6，预留
#define    LED3_OFF()      gpio_bit_reset(GPIOA, GPIO_PIN_6) 	 // 低电平   关灯
#define    LED3_ON()       gpio_bit_set(GPIOA, GPIO_PIN_6)       // 高电平   开灯

//定义第四颗LED状态函数：PA7，预留
#define    LED4_OFF()      gpio_bit_reset(GPIOA, GPIO_PIN_7) 	 // 低电平   关灯
#define    LED4_ON()       gpio_bit_set(GPIOA, GPIO_PIN_7)       // 高电平   开灯

/************************ 变量定义 ************************/


/************************ 函数定义 ************************/

void LED_Init(void);     // LED 初始化：PA4~PA7 推挽输出并置低

#endif


/****************************End*****************************/
