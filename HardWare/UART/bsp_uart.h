/************************************************************
 * 文件: bsp_uart.h
 * 说明: USART0 串口驱动，写法参考逐飞库的外设封装风格重新实现
 *
 * 引脚：TX = PA9，RX = PA10（复用功能 AF7）
 * 默认：115200-8-N-1
 *
 * 全部查询方式收发，不开中断：
 *   发送 write_byte / write_buffer / write_string
 *   接收 query_byte（查一个字节）/ read_line（阻塞读一行）/
 *        read_line_nonblock（非阻塞读一行，主循环用这个）
 ************************************************************/

#ifndef __BSP_UART_H
#define __BSP_UART_H

#include "gd32f4xx.h"
#include <stdint.h>

#define BSP_UART_PERIPH              USART0        // 使用 USART0
#define BSP_UART_RCU                 RCU_USART0    // USART0 时钟
#define BSP_UART_GPIO_RCU            RCU_GPIOA     // 引脚所在端口时钟
#define BSP_UART_GPIO                GPIOA         // 端口
#define BSP_UART_TX_PIN              GPIO_PIN_9    // PA9  = TX
#define BSP_UART_RX_PIN              GPIO_PIN_10   // PA10 = RX
#define BSP_UART_GPIO_AF             GPIO_AF_7     // PA9/PA10 的复用功能号
#define BSP_UART_DEFAULT_BAUD        115200U       // 默认波特率

void bsp_uart_init(uint32_t baudrate);                          // 初始化 USART0
void bsp_uart_write_byte(uint8_t dat);                          // 发一个字节
void bsp_uart_write_buffer(const uint8_t *buff, uint16_t len);   // 发一段数据
void bsp_uart_write_string(const char *str);                    // 发字符串（自动补 \r）
uint8_t bsp_uart_query_byte(uint8_t *dat);                      // 查一个字节，1-收到 0-没有
uint8_t bsp_uart_read_line(char *buff, uint16_t max_len);       // 阻塞读一行
uint8_t bsp_uart_read_line_nonblock(char *buff, uint16_t max_len); // 非阻塞读一行

#endif

/****************************End*****************************/
