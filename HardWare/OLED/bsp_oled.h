/************************************************************
 * 文件: bsp_oled.h
 * 说明: 板载两线 OLED 基础驱动
 *
 * 引脚：SCL = PB8，SDA = PB9（开漏输出 + 外部上拉，软件模拟 I2C）
 * 屏：0.96 寸 128x64，SSD1306 兼容控制器，从机地址 0x78
 *
 * 本工程只用到前 4 页（32 行像素），字符 6x8：
 *   第 0 行显示时分秒，第 1 行显示工程值电压，空闲时显示 system idle
 ************************************************************/

#ifndef __BSP_OLED_H
#define __BSP_OLED_H

#include "gd32f4xx.h"
#include <stdint.h>

#define BSP_OLED_GPIO_RCU            RCU_GPIOB     // 引脚端口时钟
#define BSP_OLED_GPIO                GPIOB         // 端口
#define BSP_OLED_CLK_PIN             GPIO_PIN_8    // PB8 = SCL
#define BSP_OLED_DAT_PIN             GPIO_PIN_9    // PB9 = SDA

void bsp_oled_init(void);                                              // 初始化引脚并写 SSD1306 配置
void bsp_oled_clear(void);                                             // 清屏（4 页 128 列全 0）
void bsp_oled_show_string(uint8_t row, uint8_t col, const char *str);  // 在指定行列显示字符串
void bsp_oled_show_idle(void);                                         // 清屏并显示 system idle

#endif

/****************************End*****************************/
