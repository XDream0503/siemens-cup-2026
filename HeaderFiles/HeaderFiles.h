/************************************************************
 * 版权：2025CIMC Copyright。
 * 文件：Headerfiles.h
 * 作者: Lingyu Meng
 * 平台: 2025 CIMC IHD V04
 * 版本: Lingyu Meng     2023/2/16     V0.01    original
 *
 * 文件功能：全工程的"总头文件"（汇总头）。
 *           把芯片库、标准外设库、系统节拍、标准 C 库和模板入口
 *           一次性包含进来，业务 .c 文件只要 #include "HeaderFiles.h"
 *           就够用了，不用逐个去记底层头文件名字。
 *
 * 包含顺序说明：
 *   gd32f4xx.h          芯片寄存器定义 + 外设结构体（必须最先）
 *   gd32f4xx_libopt.h   选择要参与编译的标准外设库（ADC/SPI/SDIO/RTC...）
 *   systick.h           1ms 节拍、delay_1ms()、systick_get_ms()
 *   stdio/stdint/string C 标准库，printf 家族与 strlen/memcpy 等
 *   Function.h          模板入口声明（System_Init / UsrFunction）
 ************************************************************/

#ifndef __HEADERFILES_H
#define __HEADERFILES_H

/************************* 头文件 *************************/

#include "gd32f4xx.h"          // 芯片外设寄存器与类型定义
#include "gd32f4xx_libopt.h"   // 标准外设库的裁剪开关
#include "systick.h"           // 毫秒节拍与延时
#include <stdio.h>             // snprintf / vsnprintf
#include <stdint.h>            // uint8_t / uint32_t 等定长类型
#include "string.h"            // strlen / strcmp / memcpy
#include "Function.h"          // 执行函数：System_Init() / UsrFunction()

#endif

/****************************End*****************************/
