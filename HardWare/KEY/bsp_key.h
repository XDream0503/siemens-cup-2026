/************************************************************
 * File     : bsp_key.h
 * Comment  : Polling key driver. Change pin macros here if
 *            the external key module is wired differently.
 *
 * 文件功能：4 个按键的引脚宏、有效电平、事件枚举和两个接口。
 *   引脚（与板载原理图一致）：
 *     KEY1 = PA0   启停采样
 *     KEY2 = PC1   采样周期 5s
 *     KEY3 = PC2   采样周期 10s
 *     KEY4 = PC3   采样周期 15s
 *   低电平有效（按下接地），松开时靠内部上拉拉高。
 ************************************************************/

#ifndef __BSP_KEY_H
#define __BSP_KEY_H

#include "gd32f4xx.h"
#include <stdint.h>

#define BSP_KEY1_RCU              RCU_GPIOA     // KEY1 端口时钟
#define BSP_KEY1_GPIO             GPIOA         // KEY1 端口
#define BSP_KEY1_PIN              GPIO_PIN_0    // KEY1 = PA0

#define BSP_KEY2_RCU              RCU_GPIOC     // KEY2 端口时钟
#define BSP_KEY2_GPIO             GPIOC         // KEY2 端口
#define BSP_KEY2_PIN              GPIO_PIN_1    // KEY2 = PC1

#define BSP_KEY3_RCU              RCU_GPIOC     // KEY3 端口时钟
#define BSP_KEY3_GPIO             GPIOC         // KEY3 端口
#define BSP_KEY3_PIN              GPIO_PIN_2    // KEY3 = PC2

#define BSP_KEY4_RCU              RCU_GPIOC     // KEY4 端口时钟
#define BSP_KEY4_GPIO             GPIOC         // KEY4 端口
#define BSP_KEY4_PIN              GPIO_PIN_3    // KEY4 = PC3

#define BSP_KEY_ACTIVE_LEVEL      RESET         // 低电平为按下

/* 按键事件：一次调用只返回一个，NONE 表示本轮没有新按键 */
typedef enum {
    BSP_KEY_EVENT_NONE = 0,     /* 无事件 */
    BSP_KEY_EVENT_KEY1,         /* KEY1 按下 */
    BSP_KEY_EVENT_KEY2,         /* KEY2 按下 */
    BSP_KEY_EVENT_KEY3,         /* KEY3 按下 */
    BSP_KEY_EVENT_KEY4          /* KEY4 按下 */
} bsp_key_event_t;

void bsp_key_init(void);                    // 配置 4 个引脚为上拉输入
bsp_key_event_t bsp_key_get_event(void);    // 轮询 + 消抖，返回"按下"事件

#endif

/****************************End*****************************/
