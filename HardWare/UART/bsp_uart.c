/************************************************************
 * 文件: bsp_uart.c
 * 说明: USART0 串口驱动
 *
 * ------------------------------------------------------------------
 * 文件功能：串口收发的最底层实现，是整个系统的人机接口。
 *   TX = PA9，RX = PA10，默认 115200-8-N-1。
 *
 * 收：两种读法
 *   bsp_uart_read_line()          阻塞读到一整行（带退格处理），
 *                                 适合上电调试，业务里不用（会卡主循环）。
 *   bsp_uart_read_line_nonblock() 非阻塞，每轮把收到的字节塞进静态缓存，
 *                                 收到 '\r' 或 '\n' 时把整行拷给调用方。
 *                                 主循环用这个，没数据立刻返回。
 *
 * 发：
 *   bsp_uart_write_byte()   发一个字节（等 TBE 空、等 TC 完成）
 *   bsp_uart_write_buffer() 发一段内存
 *   bsp_uart_write_string() 发字符串，自动补 '\r'（把单独的 '\n' 变成 "\r\n"），
 *                           这样串口助手换行显示才正常。
 *
 * 全部使用查询方式，没有开串口中断——命令量小，轮询足够且不占中断资源。
 * ------------------------------------------------------------------
 ************************************************************/

#include "bsp_uart.h"
#include <string.h>

//-------------------------------------------------------------------------------------------------------------------
// 函数简介     串口初始化
// 参数说明     baudrate        波特率，工程用 115200
// 返回参数     void
// 使用示例     bsp_uart_init(115200);
// 详细说明     步骤：开 GPIO 与 USART 时钟 -> PA9/PA10 复用为 USART ->
//              复用功能号 AF7 -> 推挽输出 50MHz -> 复位 USART ->
//              设波特率/8 位数据/1 位停止/无校验 -> 使能收发 -> 使能 USART。
//              注意 GPIO 要设成复用模式（GPIO_MODE_AF），不是普通输出，
//              否则引脚不会由 USART 外设驱动。
//-------------------------------------------------------------------------------------------------------------------
void bsp_uart_init(uint32_t baudrate)
{
    rcu_periph_clock_enable(BSP_UART_GPIO_RCU);
    rcu_periph_clock_enable(BSP_UART_RCU);

    gpio_mode_set(BSP_UART_GPIO, GPIO_MODE_AF, GPIO_PUPD_PULLUP, BSP_UART_TX_PIN | BSP_UART_RX_PIN);
    gpio_af_set(BSP_UART_GPIO, BSP_UART_GPIO_AF, BSP_UART_TX_PIN);
    gpio_af_set(BSP_UART_GPIO, BSP_UART_GPIO_AF, BSP_UART_RX_PIN);
    gpio_output_options_set(BSP_UART_GPIO, GPIO_OTYPE_PP, GPIO_OSPEED_50MHZ, BSP_UART_TX_PIN | BSP_UART_RX_PIN);

    usart_deinit(BSP_UART_PERIPH);
    usart_baudrate_set(BSP_UART_PERIPH, baudrate);
    usart_word_length_set(BSP_UART_PERIPH, USART_WL_8BIT);
    usart_stop_bit_set(BSP_UART_PERIPH, USART_STB_1BIT);
    usart_parity_config(BSP_UART_PERIPH, USART_PM_NONE);
    usart_receive_config(BSP_UART_PERIPH, USART_RECEIVE_ENABLE);
    usart_transmit_config(BSP_UART_PERIPH, USART_TRANSMIT_ENABLE);
    usart_enable(BSP_UART_PERIPH);
}

//-------------------------------------------------------------------------------------------------------------------
// 函数简介     串口发送一个字节
// 参数说明     dat             需要发送的数据
// 返回参数     void
// 使用示例     bsp_uart_write_byte('A');
// 详细说明     先等 TBE（发送缓冲空）再写数据，再等 TC（发送完成）。
//              等 TC 是为了保证函数返回时数据已经真的移出移位寄存器，
//              连续调用时不会因为太快而丢字节。
//-------------------------------------------------------------------------------------------------------------------
void bsp_uart_write_byte(uint8_t dat)
{
    while(RESET == usart_flag_get(BSP_UART_PERIPH, USART_FLAG_TBE)) {
    }
    usart_data_transmit(BSP_UART_PERIPH, dat);
    while(RESET == usart_flag_get(BSP_UART_PERIPH, USART_FLAG_TC)) {
    }
}

//-------------------------------------------------------------------------------------------------------------------
// 函数简介     串口发送数组
// 参数说明     buff            数组首地址
// 参数说明     len             数据长度
// 返回参数     void
// 使用示例     bsp_uart_write_buffer(buff, 10);
// 详细说明     逐字节调用 write_byte，用于发送二进制数据（不处理换行）。
//-------------------------------------------------------------------------------------------------------------------
void bsp_uart_write_buffer(const uint8_t *buff, uint16_t len)
{
    uint16_t i;

    if(0 == buff) {
        return;
    }

    for(i = 0; i < len; i++) {
        bsp_uart_write_byte(buff[i]);
    }
}

//-------------------------------------------------------------------------------------------------------------------
// 函数简介     串口发送字符串
// 参数说明     str             字符串首地址
// 返回参数     void
// 使用示例     bsp_uart_write_string("ready\r\n");
// 详细说明     本工程所有文本输出的统一出口。它会做一件小事：
//              遇到 '\n' 且前一个字符不是 '\r' 时，先补一个 '\r'。
//              这样代码里写 "\n" 也能在串口助手里正确换行，
//              不用到处记着写 "\r\n"。
//-------------------------------------------------------------------------------------------------------------------
void bsp_uart_write_string(const char *str)
{
    char prev = '\0';

    if(0 == str) {
        return;
    }

    while('\0' != *str) {
        if(('\n' == *str) && ('\r' != prev)) {
            bsp_uart_write_byte('\r');       /* 自动补回车 */
        }
        prev = *str;
        bsp_uart_write_byte((uint8_t)*str++);
    }
}

//-------------------------------------------------------------------------------------------------------------------
// 函数简介     查询接收一个字节
// 参数说明     dat             接收数据地址
// 返回参数     1-收到数据 0-未收到数据
// 使用示例     if(bsp_uart_query_byte(&dat)) { ... }
// 详细说明     查 RBNE（接收缓冲非空）标志，有数据就读走一个字节。
//              非阻塞，没数据立刻返回 0。
//-------------------------------------------------------------------------------------------------------------------
uint8_t bsp_uart_query_byte(uint8_t *dat)
{
    if(0 == dat) {
        return 0;
    }

    if(RESET != usart_flag_get(BSP_UART_PERIPH, USART_FLAG_RBNE)) {
        *dat = (uint8_t)usart_data_receive(BSP_UART_PERIPH);
        return 1;
    }

    return 0;
}

//-------------------------------------------------------------------------------------------------------------------
// 函数简介     阻塞读取一行串口输入
// 参数说明     buff            接收缓冲区
// 参数说明     max_len         缓冲区长度
// 返回参数     实际接收长度
// 使用示例     bsp_uart_read_line(line, sizeof(line));
// 详细说明     一直等到收到换行为止，所以只能用在调试场合。
//              处理了三种特殊字节：
//                '\r'/'\n'  行结束（空行忽略，继续等）
//                0x08/0x7F  退格/删除，把缓冲区长度减 1
//              超出缓冲区长度的字符直接丢弃，保证不越界。
//-------------------------------------------------------------------------------------------------------------------
uint8_t bsp_uart_read_line(char *buff, uint16_t max_len)
{
    uint8_t dat;
    uint16_t len = 0;

    if((0 == buff) || (max_len < 2U)) {
        return 0;
    }

    while(1) {
        if(0 == bsp_uart_query_byte(&dat)) {
            continue;                        /* 没数据就继续等（阻塞） */
        }

        if(('\r' == dat) || ('\n' == dat)) {
            if(0 == len) {
                continue;                    /* 空行忽略 */
            }
            break;
        }

        if((0x08U == dat) || (0x7FU == dat)) {
            if(len > 0U) {
                len--;                       /* 退格 */
            }
            continue;
        }

        if(len < (max_len - 1U)) {
            buff[len++] = (char)dat;
        }
    }

    buff[len] = '\0';
    return (uint8_t)len;
}

//-------------------------------------------------------------------------------------------------------------------
// 函数简介     非阻塞读取一行串口输入
// 参数说明     buff            接收缓冲区
// 参数说明     max_len         接收缓冲区长度
// 返回参数     0-尚未收到完整行 非0-收到一行的长度
// 使用示例     if(bsp_uart_read_line_nonblock(line, sizeof(line))) { ... }
// 详细说明     这是主循环用的版本，也是"非阻塞主循环"的关键：
//              1) 用函数内的静态缓存 line_cache 攒字节，跨调用保持状态；
//              2) 收到 '\r' 或 '\n' 时，把缓存整行拷到调用方缓冲并返回长度；
//              3) 缓存长度受 sizeof(line_cache)=96 限制，超长部分丢弃；
//              4) 没有完整行时返回 0，调用方立即继续做别的事。
//              注意：line_cache 是 static，全工程只支持一路串口一行输入。
//-------------------------------------------------------------------------------------------------------------------
uint8_t bsp_uart_read_line_nonblock(char *buff, uint16_t max_len)
{
    static char line_cache[96];
    static uint16_t len = 0;
    uint8_t dat;
    uint16_t copy_len;

    if((0 == buff) || (max_len < 2U)) {
        return 0;
    }

    while(0 != bsp_uart_query_byte(&dat)) {
        if(('\r' == dat) || ('\n' == dat)) {
            if(0 == len) {
                continue;                    /* 空行忽略 */
            }
            copy_len = len;
            if(copy_len > (max_len - 1U)) {
                copy_len = (uint16_t)(max_len - 1U);   /* 防止调用方缓冲越界 */
            }
            memcpy(buff, line_cache, copy_len);
            buff[copy_len] = '\0';
            len = 0;                         /* 清空缓存，准备下一行 */
            return (uint8_t)copy_len;
        }

        if((0x08U == dat) || (0x7FU == dat)) {
            if(len > 0U) {
                len--;                       /* 退格 */
            }
            continue;
        }

        if(len < (sizeof(line_cache) - 1U)) {
            line_cache[len++] = (char)dat;
        }
    }

    return 0;                                /* 还没收完整行 */
}

/****************************End*****************************/
