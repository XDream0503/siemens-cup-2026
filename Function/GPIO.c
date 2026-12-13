/************************************************************
 * 文件: GPIO.c
 * 说明: 模板预留的 GPIO 扩展文件，当前工程未使用。
 *
 *       本工程所有引脚操作都放在各外设自己的驱动里：
 *         - LED    -> HardWare/LED/LED.h 的 LED1_ON() 等宏
 *         - 按键   -> HardWare/KEY/bsp_key.c
 *         - 串口   -> HardWare/UART/bsp_uart.c
 *         - Flash  -> HardWare/SPIFlash/bsp_spiflash.c
 *         - TF 卡  -> HardWare/TFCard/bsp_tfcard.c
 *         - OLED   -> HardWare/OLED/bsp_oled.c
 *         - ADC    -> HardWare/ADC/bsp_adc.c
 *       所以这里保持为空，仅保留文件以维持 Keil 工程的分组结构。
 *       如果以后需要写零散的 GPIO 测试代码，可以放在本文件里。
 ************************************************************/

#include "Function.h"
#include "GPIO.h"

/****************************End*****************************/
