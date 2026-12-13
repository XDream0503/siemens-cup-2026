/************************************************************
 * 版权：2025CIMC Copyright。
 * 文件：led.c
 * 作者: Lingyu Meng
 * 平台: 2025CIMC IHD-V04
 * 版本: Lingyu Meng     2025/2/16     V0.01    original
 *
 * 文件功能：4 颗板载 LED 的初始化。
 *   LED1 = PA4  采样运行指示（采样时 500ms 翻转一次电平）
 *   LED2 = PA5  超阈值报警（工程值 > limit 时点亮）
 *   LED3 = PA6  预留
 *   LED4 = PA7  预留
 *   高电平点亮，低电平熄灭（宏定义见 LED.h）。
 *
 * 说明：亮灭动作不用函数，直接用 LED.h 里的 LEDx_ON()/LEDx_OFF() 宏，
 *       省一次函数调用，也方便在中断里使用。本文件只负责上电初始化。
 ************************************************************/

/************************* 头文件 *************************/

#include "LED.h"

/************************ 全局变量定义 ************************/


/************************************************************
 * Function :       LED_Init
 * Comment  :       用于初始化LED端口
 * Parameter:       null
 * Return   :       null
 * Author   :       Lingyu Meng
 * Date     :       2025-02-30 V0.1 original
 *
 * 中文说明：打开 GPIOA 时钟，把 PA4~PA7 配成推挽输出，
 *           并全部输出低电平（上电默认全灭），
 *           避免上电瞬间四颗灯同时亮造成误解。
 ************************************************************/

void LED_Init(void)
{

	rcu_periph_clock_enable(RCU_GPIOA);    // 初始化GPIO_A总线时钟

	//初始化LED1端口
	gpio_mode_set(GPIOA, GPIO_MODE_OUTPUT, GPIO_PUPD_NONE, GPIO_PIN_4);   			// GPIO模式设置为输出
    gpio_output_options_set(GPIOA, GPIO_OTYPE_PP, GPIO_OSPEED_50MHZ, GPIO_PIN_4);   // 输出参数设置：推挽、50MHz
	gpio_bit_reset(GPIOA, GPIO_PIN_4);  											// 引脚初始电平为低电平（灯灭）

	//初始化LED2~4端口（批量初始化端口）
	gpio_mode_set(GPIOA, GPIO_MODE_OUTPUT, GPIO_PUPD_NONE, GPIO_PIN_5|GPIO_PIN_6|GPIO_PIN_7);   			// GPIO模式设置为输出
    gpio_output_options_set(GPIOA, GPIO_OTYPE_PP, GPIO_OSPEED_50MHZ, GPIO_PIN_5|GPIO_PIN_6|GPIO_PIN_7);     // 输出参数设置
	gpio_bit_reset(GPIOA, GPIO_PIN_5|GPIO_PIN_6|GPIO_PIN_7);  										     	// 引脚初始电平为低电平（灯灭）


}



/****************************End*****************************/
