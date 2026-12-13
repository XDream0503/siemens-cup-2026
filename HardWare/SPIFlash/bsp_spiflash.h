/************************************************************
 * 文件: bsp_spiflash.h
 * 说明: GD25Q40E 外部 SPI Flash 驱动
 *
 * 引脚：CS = PB12，SCK = PB13，MISO = PB14，MOSI = PB15（AF5）
 * 容量：512KB（4Mbit），页 256 字节，扇区 4KB
 *
 * 参数区固定放在最后一个扇区 0x0003F000，
 * 由 sys_param.c 用来掉电保存变比、阈值、采样周期、日志编号、设备编号。
 ************************************************************/

#ifndef __BSP_SPIFLASH_H
#define __BSP_SPIFLASH_H

#include "gd32f4xx.h"
#include <stdint.h>

#define BSP_SPIFLASH_SPI               SPI1          // 使用 SPI1
#define BSP_SPIFLASH_SPI_RCU           RCU_SPI1      // SPI1 时钟
#define BSP_SPIFLASH_GPIO_RCU          RCU_GPIOB     // 引脚端口时钟
#define BSP_SPIFLASH_GPIO              GPIOB         // 端口
#define BSP_SPIFLASH_CS_PIN            GPIO_PIN_12   // PB12 = CS
#define BSP_SPIFLASH_SCK_PIN           GPIO_PIN_13   // PB13 = SCK
#define BSP_SPIFLASH_MISO_PIN          GPIO_PIN_14   // PB14 = MISO
#define BSP_SPIFLASH_MOSI_PIN          GPIO_PIN_15   // PB15 = MOSI
#define BSP_SPIFLASH_GPIO_AF           GPIO_AF_5     // SPI1 复用功能号

#define BSP_SPIFLASH_PAGE_SIZE         256U          // 页大小：一次最多写 256 字节
#define BSP_SPIFLASH_SECTOR_SIZE       4096U         // 扇区大小：最小擦除单位
#define BSP_SPIFLASH_PARAM_ADDR        0x0003F000UL  // 参数区地址（最后一个扇区）

void bsp_spiflash_init(void);                                             // 初始化 SPI1 与片选
uint32_t bsp_spiflash_read_id(void);                                      // 读 JEDEC ID（自检用）
uint8_t bsp_spiflash_read(uint32_t addr, uint8_t *buff, uint32_t len);    // 连续读
uint8_t bsp_spiflash_write(uint32_t addr, const uint8_t *buff, uint32_t len); // 写（自动跨页）
uint8_t bsp_spiflash_erase_sector(uint32_t addr);                         // 擦除 4KB 扇区

#endif

/****************************End*****************************/
