/*!
    \file    gd32f4xx_it.c
    \brief   interrupt service routines
    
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
 * 文件功能：Cortex-M4 内核异常/中断入口表（除 SysTick 外都是空实现）。
 *
 *   这些函数名由启动文件 startup_gd32f450_470.s 中的中断向量表固定引用，
 *   名字不能改，否则链接会报 "undefined symbol"。
 *
 *   本工程只用到 SysTick：它调用 delay_decrement() 维护毫秒节拍。
 *   其余异常（NMI/HardFault/MemManage/BusFault/UsageFault）一旦触发，
 *   会进入 while(1) 停机，方便用调试器看现场；
 *   SVC/DebugMon/PendSV 在本工程没有 RTOS，保持空函数即可。
 *
 *   外设中断（串口、SDIO、ADC 等）本工程全部使用"查询"方式，
 *   没有开启 NVIC 中断，所以这里看不到 USART0_IRQHandler 之类的实现。
 *============================================================================*/

#include "gd32f4xx_it.h"
#include "systick.h"

/*!
    \brief      this function handles NMI exception
    \param[in]  none
    \param[out] none
    \retval     none

    中文说明：不可屏蔽中断。一般由外部看门狗或时钟安全系统(CSS)触发，
              本工程未使用，留空。
*/
void NMI_Handler(void)
{
}

/*!
    \brief      this function handles HardFault exception
    \param[in]  none
    \param[out] none
    \retval     none

    中文说明：硬件错误（非法访问、未对齐访问、除零等）。
              进死循环停机，调试时在 while(1) 处打断点即可看寄存器现场。
*/
void HardFault_Handler(void)
{
    /* if Hard Fault exception occurs, go to infinite loop */
    while (1){
    }
}

/*!
    \brief      this function handles MemManage exception
    \param[in]  none
    \param[out] none
    \retval     none

    中文说明：存储器管理错误（MPU 访问越界）。本工程未启用 MPU，留作保护。
*/
void MemManage_Handler(void)
{
    /* if Memory Manage exception occurs, go to infinite loop */
    while (1){
    }
}

/*!
    \brief      this function handles BusFault exception
    \param[in]  none
    \param[out] none
    \retval     none

    中文说明：总线错误（访问不存在的外设地址等）。停机便于定位。
*/
void BusFault_Handler(void)
{
    /* if Bus Fault exception occurs, go to infinite loop */
    while (1){
    }
}

/*!
    \brief      this function handles UsageFault exception
    \param[in]  none
    \param[out] none
    \retval     none

    中文说明：用法错误（未定义指令、非法的状态切换等）。停机便于定位。
*/
void UsageFault_Handler(void)
{
    /* if Usage Fault exception occurs, go to infinite loop */
    while (1){
    }
}

/*!
    \brief      this function handles SVC exception
    \param[in]  none
    \param[out] none
    \retval     none

    中文说明：系统服务调用，裸机工程不使用，留空。
*/
void SVC_Handler(void)
{
}

/*!
    \brief      this function handles DebugMon exception
    \param[in]  none
    \param[out] none
    \retval     none

    中文说明：调试监控异常，调试器专用，留空。
*/
void DebugMon_Handler(void)
{
}

/*!
    \brief      this function handles PendSV exception
    \param[in]  none
    \param[out] none
    \retval     none

    中文说明：可挂起系统调用，RTOS 做任务切换用；裸机工程留空。
*/
void PendSV_Handler(void)
{
}

/*!
    \brief      this function handles SysTick exception
    \param[in]  none
    \param[out] none
    \retval     none

    中文说明：本工程唯一真正工作的中断，每 1ms 进一次（由 systick_config()
              配置为 SystemCoreClock/1000）。这里只做一件事：调用
              delay_decrement()，让毫秒计数 +1、延时计数 -1。
              中断里不要做耗时操作（不要写 Flash、不要操作 TF 卡）。
*/
void SysTick_Handler(void)
{
    delay_decrement();
}
