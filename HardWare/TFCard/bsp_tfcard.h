/************************************************************
 * 文件: bsp_tfcard.h
 * 说明: TF 卡 SDIO + FatFs 底层驱动
 *
 * 引脚（AF12）：
 *   D0 = PC8   D1 = PC9   D2 = PC10  D3 = PC11
 *   CLK= PC12  CMD= PD2   CD(卡检测) = PE2（低电平=有卡）
 *
 * 与 FatFs 的关系：
 *   FatFs 的 diskio.c 里 disk_read/disk_write/disk_initialize
 *   最终调用本文件的 bsp_tfcard_read_blocks / write_blocks / init。
 *   一个扇区固定 512 字节，和 FatFs 的 _MAX_SS 一致。
 ************************************************************/

#ifndef __BSP_TFCARD_H
#define __BSP_TFCARD_H

#include "gd32f4xx.h"
#include <stdint.h>

#define BSP_TFCARD_D0_GPIO             GPIOC         // 数据线 D0
#define BSP_TFCARD_D0_PIN              GPIO_PIN_8    // PC8
#define BSP_TFCARD_D1_GPIO             GPIOC         // 数据线 D1
#define BSP_TFCARD_D1_PIN              GPIO_PIN_9    // PC9
#define BSP_TFCARD_D2_GPIO             GPIOC         // 数据线 D2
#define BSP_TFCARD_D2_PIN              GPIO_PIN_10   // PC10
#define BSP_TFCARD_D3_GPIO             GPIOC         // 数据线 D3
#define BSP_TFCARD_D3_PIN              GPIO_PIN_11   // PC11
#define BSP_TFCARD_CLK_GPIO            GPIOC         // 时钟线
#define BSP_TFCARD_CLK_PIN             GPIO_PIN_12   // PC12
#define BSP_TFCARD_CMD_GPIO            GPIOD         // 命令线
#define BSP_TFCARD_CMD_PIN             GPIO_PIN_2    // PD2
#define BSP_TFCARD_CD_GPIO             GPIOE         // 卡检测
#define BSP_TFCARD_CD_PIN              GPIO_PIN_2    // PE2，低电平表示插卡
#define BSP_TFCARD_GPIO_AF             GPIO_AF_12    // SDIO 复用功能号

#define BSP_TFCARD_BLOCK_SIZE          512U          // 一个扇区 512 字节

void bsp_tfcard_gpio_init(void);                                          // 只配置引脚（上电调用）
uint8_t bsp_tfcard_is_inserted(void);                                     // 查卡检测脚
uint8_t bsp_tfcard_init(void);                                            // 完整初始化 SD 卡
uint8_t bsp_tfcard_read_blocks(uint8_t *buff, uint32_t sector, uint8_t count);        // 读扇区
uint8_t bsp_tfcard_write_blocks(const uint8_t *buff, uint32_t sector, uint8_t count); // 写扇区
uint32_t bsp_tfcard_get_sector_count(void);                               // 总扇区数（CSD 解析结果）

#endif

/****************************End*****************************/
