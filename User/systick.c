/*!
    \file    systick.c
    \brief   the systick configuration file

    \version 2020-09-04, V2.0.0, demo for GD32F4xx
*/

/*
    Copyright (c) 2020, GigaDevice Semiconductor Inc.

    Redistribution and use in source and binary forms, with or without modification, 
are permitted provided that the following conditions are met:

    1. Redistributions of source code must retain the above copyright notice, this 
       list of conditions and the following disclaimer.
    2. Redistributions in binary form must reproduce the above copyright notice, 
       this list of conditions and the following disclaimer in the documentation 
       and/or other materials provided with the distribution.
    3. Neither the name of the copyright holder nor the names of its contributors 
       may be used to endorse or promote products derived from this software without 
       specific prior written permission.

    THIS SOFTWARE IS PROVIDED BY THE COPYRIGHT HOLDERS AND CONTRIBUTORS "AS IS" 
AND ANY EXPRESS OR IMPLIED WARRANTIES, INCLUDING, BUT NOT LIMITED TO, THE IMPLIED 
WARRANTIES OF MERCHANTABILITY AND FITNESS FOR A PARTICULAR PURPOSE ARE DISCLAIMED. 
IN NO EVENT SHALL THE COPYRIGHT HOLDER OR CONTRIBUTORS BE LIABLE FOR ANY DIRECT, 
INDIRECT, INCIDENTAL, SPECIAL, EXEMPLARY, OR CONSEQUENTIAL DAMAGES (INCLUDING, BUT 
NOT LIMITED TO, PROCUREMENT OF SUBSTITUTE GOODS OR SERVICES; LOSS OF USE, DATA, OR 
PROFITS; OR BUSINESS INTERRUPTION) HOWEVER CAUSED AND ON ANY THEORY OF LIABILITY, 
WHETHER IN CONTRACT, STRICT LIABILITY, OR TORT (INCLUDING NEGLIGENCE OR OTHERWISE) 
ARISING IN ANY WAY OUT OF THE USE OF THIS SOFTWARE, EVEN IF ADVISED OF THE POSSIBILITY 
OF SUCH DAMAGE.
*/

/*==============================================================================
 * 文件功能：1ms 系统节拍（SysTick）
 *
 *   SysTick 是 Cortex-M 内核自带的 24 位递减计数器，这里配置成每 1ms 产生
 *   一次中断。中断服务函数在 User/gd32f4xx_it.c 的 SysTick_Handler() 里，
 *   它调用本文件的 delay_decrement()：
 *       - 让 system_ms 自增 1（全局毫秒时间戳）
 *       - 如果正在做 delay_1ms() 延时，把延时计数减 1
 *
 *   本工程用到它的地方：
 *       - delay_1ms()      ：TF 卡上电、命令之间需要的毫秒级等待
 *       - systick_get_ms() ：按键消抖(30ms)、LED1 闪烁(500ms 翻转)、
 *                            采样周期(5/10/15s)全部靠它计时
 *
 *   注意：如果 SysTick 没跑起来，delay_1ms() 会一直卡住，
 *         所以初始化顺序里 systick_config() 必须排在最前面。
 *============================================================================*/

#include "gd32f4xx.h"
#include "systick.h"

/* delay：剩余延时毫秒数，由 SysTick 中断逐毫秒减 1，减到 0 延时结束 */
volatile static uint32_t delay;
/* system_ms：上电以来的毫秒计数，溢出后自然回绕（比较时用减法即可处理回绕） */
volatile static uint32_t system_ms;

/*!
    \brief      configure systick
    \param[in]  none
    \param[out] none
    \retval     none

    中文说明：把 SysTick 配置成 1ms 一次中断。
              重装载值 = SystemCoreClock / 1000，即 168MHz 时每 168000 个
              内核时钟计一次，正好 1ms。配置失败（返回非 0）说明重装载值
              超出 24 位范围，此时死循环停机，便于调试时发现时钟配置错误。
              中断优先级设为 0（最高），保证毫秒计数不会被其他中断拖慢。
*/
void systick_config(void)
{
    system_ms = 0U;

    /* setup systick timer for 1000Hz interrupts */
    if (SysTick_Config(SystemCoreClock / 1000U)){
        /* capture error */
        while (1){
        }
    }
    /* configure the systick handler priority */
    NVIC_SetPriority(SysTick_IRQn, 0x00U);
}

/*!
    \brief      delay a time in milliseconds
    \param[in]  count: count in milliseconds
    \param[out] none
    \retval     none

    中文说明：阻塞式毫秒延时。把要延时的毫秒数写入 delay，
              然后原地等待，直到 SysTick 中断把它减到 0。
              只能用于"必须等硬件稳定"的场合（例如 TF 卡上电、命令间隔），
              业务主循环里不要用它，否则采样和按键响应会被拖慢。
*/
void delay_1ms(uint32_t count)
{
    delay = count;

    while(0U != delay){
    }
}

/*!
    \brief      delay decrement
    \param[in]  none
    \param[out] none
    \retval     none

    中文说明：SysTick 中断服务程序调用（见 gd32f4xx_it.c 的 SysTick_Handler）。
              每 1ms 执行一次：毫秒计数 +1；若有未完成的延时，延时计数 -1。
              函数名沿用 GD32 官方例程，实际作用是"毫秒心跳"。
*/
void delay_decrement(void)
{
    system_ms++;

    if (0U != delay){
        delay--;
    }
}

/*!
    \brief      get milliseconds since systick_config
    \param[in]  none
    \param[out] none
    \retval     millisecond counter

    中文说明：读取上电以来的毫秒数，是全局的软件时间戳。
              业务里统一用 (now - last) >= 间隔 的写法比较时间，
              这样即使计数溢出回绕，减法结果依然正确。
*/
uint32_t systick_get_ms(void)
{
    return system_ms;
}
