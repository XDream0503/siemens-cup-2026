/************************************************************
 * 文件: bsp_tfcard.c
 * 说明: TF 卡 SDIO 轮询驱动
 *
 * ------------------------------------------------------------------
 * 文件功能：用 SDIO 外设（4 线模式）驱动 TF 卡，向上提供"按扇区读写"的
 *           接口，FatFs 的 diskio.c 就是调用这里完成文件系统读写。
 *
 * 引脚（与板载原理图一致，复用功能 AF12）：
 *   D0 = PC8, D1 = PC9, D2 = PC10, D3 = PC11,
 *   CLK = PC12, CMD = PD2, 卡检测 CD = PE2（低电平表示有卡）
 *
 * 初始化流程（SD 协议规定的顺序，不能乱）：
 *   CMD0  -> 复位进 idle 状态
 *   CMD8  -> 查询卡是否支持 2.7~3.6V（区分 v1/v2 卡）
 *   ACMD41-> 循环发送直到卡退出忙（同时确定是 SDSC 还是 SDHC）
 *   CMD2  -> 取 CID
 *   CMD3  -> 取 RCA（卡的相对地址）
 *   CMD9  -> 取 CSD（从这里解析容量）
 *   CMD7  -> 选中卡
 *   CMD16 -> 设置块长度 512（SDHC 卡不用设）
 *   ACMD6 -> 切 4 线
 *   最后把时钟提上去
 *
 * 全部使用轮询（不开 SDIO 中断），每个等待都带超时计数，
 * 无卡或卡无响应时超时返回。
 * ------------------------------------------------------------------
 ************************************************************/

#include "bsp_tfcard.h"
#include "systick.h"

/* SD 命令号（见 SD 物理层规范） */
#define SD_CMD_GO_IDLE_STATE            0U    /* CMD0  复位 */
#define SD_CMD_SEND_IF_COND             8U    /* CMD8  电压/版本查询 */
#define SD_CMD_ALL_SEND_CID             2U    /* CMD2  取 CID */
#define SD_CMD_SET_REL_ADDR             3U    /* CMD3  取 RCA */
#define SD_CMD_SEND_CSD                 9U    /* CMD9  取 CSD（容量信息） */
#define SD_CMD_SELECT_CARD              7U    /* CMD7  选中卡 */
#define SD_CMD_SET_BLOCKLEN             16U   /* CMD16 设置块长度 */
#define SD_CMD_READ_SINGLE_BLOCK        17U   /* CMD17 读单块 */
#define SD_CMD_WRITE_SINGLE_BLOCK       24U   /* CMD24 写单块 */
#define SD_CMD_STOP_TRANSMISSION        12U   /* CMD12 停止传输 */
#define SD_CMD_APP_CMD                  55U   /* CMD55 下一条是 ACMD */
#define SD_ACMD_SD_SEND_OP_COND         41U   /* ACMD41 初始化并查询忙状态 */
#define SD_ACMD_SET_BUS_WIDTH           6U    /* ACMD6 设置总线宽度 */

/* OCR 寄存器相关位 */
#define SD_OCR_BUSY                     0x80000000UL  /* bit31=1 表示上电完成 */
#define SD_OCR_HCS                      0x40000000UL  /* bit30=1 表示 SDHC/SDXC（按块寻址） */
#define SD_OCR_VOLTAGE                  0x00FF8000UL  /* 支持的电压范围 2.7~3.6V */
#define SD_R6_RCA_MASK                  0xFFFF0000UL  /* R6 响应里 RCA 在高 16 位 */

/* 需要清理的命令类标志 / 数据类标志 */
#define SDIO_CMD_FLAGS                  (SDIO_FLAG_CCRCERR | SDIO_FLAG_CMDTMOUT | SDIO_FLAG_CMDRECV | SDIO_FLAG_CMDSEND)
#define SDIO_DATA_FLAGS                 (SDIO_FLAG_DTCRCERR | SDIO_FLAG_DTTMOUT | SDIO_FLAG_RXORE | SDIO_FLAG_TXURE | SDIO_FLAG_DTEND | SDIO_FLAG_STBITE)

/* 卡状态（初始化后一直有效） */
static uint16_t g_rca = 0;            /* 卡的相对地址，后续命令都要带 */
static uint8_t g_high_capacity = 0;   /* 1-SDHC/SDXC（按块寻址） 0-SDSC（按字节寻址） */
static uint8_t g_ready = 0;           /* 1-初始化完成，可以读写 */
static uint32_t g_sector_count = 0;   /* 总扇区数（512 字节/扇区） */

/*-------------------------------------------------------------------------------------------------------------------
 * 函数简介     清除命令相关标志
 * 参数说明     void
 * 返回参数     void
 * 使用示例     tfcard_clear_cmd_flags();
 * 详细说明     每发一条命令前先清标志，否则上一次的残留标志会让本次判断出错。
 *-----------------------------------------------------------------------------------------------------------------*/
static void tfcard_clear_cmd_flags(void)
{
    sdio_flag_clear(SDIO_CMD_FLAGS);
}

/*-------------------------------------------------------------------------------------------------------------------
 * 函数简介     清除数据相关标志
 * 参数说明     void
 * 返回参数     void
 * 使用示例     tfcard_clear_data_flags();
 * 详细说明     读写数据块前后都要清，避免 CRC 错/超时标志影响下一次传输。
 *-----------------------------------------------------------------------------------------------------------------*/
static void tfcard_clear_data_flags(void)
{
    sdio_flag_clear(SDIO_DATA_FLAGS);
}

/*-------------------------------------------------------------------------------------------------------------------
 * 函数简介     等待命令响应
 * 参数说明     has_response    1-该命令有响应 0-无响应
 * 参数说明     ignore_crc      1-忽略 CRC 错（初始化早期用）
 * 返回参数     1-成功 0-失败
 * 使用示例     tfcard_wait_cmd(1, 0);
 * 详细说明     轮询三种结果：
 *               CMDTMOUT -> 超时，失败；
 *               CCRCERR  -> CRC 错（ignore_crc=0 时才算失败）；
 *               有响应   -> 有响应等 CMDRECV，无响应等 CMDSEND，成功。
 *              带 0x00FFFFFF 轮询上限，防止卡不响应时死等。
 *-----------------------------------------------------------------------------------------------------------------*/
static uint8_t tfcard_wait_cmd(uint8_t has_response, uint8_t ignore_crc)
{
    uint32_t retry = 0x00FFFFFFUL;

    while(retry--) {
        if(RESET != sdio_flag_get(SDIO_FLAG_CMDTMOUT)) {
            tfcard_clear_cmd_flags();
            return 0;
        }
        if((0U == ignore_crc) && (RESET != sdio_flag_get(SDIO_FLAG_CCRCERR))) {
            tfcard_clear_cmd_flags();
            return 0;
        }
        if(has_response) {
            if(RESET != sdio_flag_get(SDIO_FLAG_CMDRECV)) {
                tfcard_clear_cmd_flags();
                return 1;
            }
        } else {
            if(RESET != sdio_flag_get(SDIO_FLAG_CMDSEND)) {
                tfcard_clear_cmd_flags();
                return 1;
            }
        }
    }

    tfcard_clear_cmd_flags();
    return 0;
}

/*-------------------------------------------------------------------------------------------------------------------
 * 函数简介     发送一条命令
 * 参数说明     cmd             命令号
 * 参数说明     arg             命令参数
 * 参数说明     resp            响应类型（SDIO_RESPONSETYPE_NO/SHORT/LONG）
 * 参数说明     ignore_crc      1-忽略 CRC 校验
 * 返回参数     1-成功 0-失败
 * 使用示例     tfcard_send_cmd(SD_CMD_GO_IDLE_STATE, 0, SDIO_RESPONSETYPE_NO, 1);
 * 详细说明     先清标志 -> 配置命令与参数 -> 使能命令通路 -> 等响应。
 *-----------------------------------------------------------------------------------------------------------------*/
static uint8_t tfcard_send_cmd(uint8_t cmd, uint32_t arg, uint32_t resp, uint8_t ignore_crc)
{
    tfcard_clear_cmd_flags();
    sdio_command_response_config(cmd, arg, resp);
    sdio_csm_enable();
    return tfcard_wait_cmd(resp != SDIO_RESPONSETYPE_NO, ignore_crc);
}

/*-------------------------------------------------------------------------------------------------------------------
 * 函数简介     发送应用命令（ACMD）
 * 参数说明     acmd            应用命令号
 * 参数说明     arg             参数
 * 参数说明     ignore_crc      1-忽略 CRC
 * 返回参数     1-成功 0-失败
 * 详细说明     ACMD 必须"两条一组"：先发 CMD55（带 RCA 表示"后面是给你的 ACMD"），
 *              紧接着发真正的 ACMD。
 *-----------------------------------------------------------------------------------------------------------------*/
static uint8_t tfcard_app_cmd(uint8_t acmd, uint32_t arg, uint8_t ignore_crc)
{
    if(0 == tfcard_send_cmd(SD_CMD_APP_CMD, ((uint32_t)g_rca) << 16U, SDIO_RESPONSETYPE_SHORT, 0)) {
        return 0;
    }
    return tfcard_send_cmd(acmd, arg, SDIO_RESPONSETYPE_SHORT, ignore_crc);
}

/*-------------------------------------------------------------------------------------------------------------------
 * 函数简介     设置 SDIO 时钟分频
 * 参数说明     div             分频值（越大越慢）
 * 返回参数     void
 * 使用示例     tfcard_set_clock(178);
 * 详细说明     SD 卡初始化阶段必须用低速时钟（<=400kHz），
 *              初始化完成后再提速。改分频要"先关时钟 -> 配分频 -> 开时钟"。
 *-----------------------------------------------------------------------------------------------------------------*/
static void tfcard_set_clock(uint16_t div)
{
    sdio_clock_disable();
    sdio_clock_config(SDIO_SDIOCLKEDGE_RISING, SDIO_CLOCKBYPASS_DISABLE, SDIO_CLOCKPWRSAVE_DISABLE, div);
    sdio_clock_enable();
}

/*-------------------------------------------------------------------------------------------------------------------
 * 函数简介     解析 CSD 寄存器，算出卡容量
 * 参数说明     void
 * 返回参数     void
 * 使用示例     tfcard_parse_csd();
 * 详细说明     CSD 是 128 位寄存器，分在 RESPONSE0~3 里。两种结构：
 *               - CSD v2.0（SDHC/SDXC，csd_structure=1）：
 *                   C_SIZE 单位是 512KB，容量 = (C_SIZE+1) * 1024 扇区；
 *               - CSD v1.0（SDSC，csd_structure=0）：
 *                   容量 = (C_SIZE+1) * 2^(C_SIZE_MULT+2) * 2^READ_BL_LEN，
 *                   再除以 512 得到扇区数。
 *              结果存在 g_sector_count，自检时用来显示"xx KB"。
 *-----------------------------------------------------------------------------------------------------------------*/
static void tfcard_parse_csd(void)
{
    uint32_t csd0;
    uint32_t csd1;
    uint32_t csd2;
    uint8_t csd_structure;
    uint32_t c_size;
    uint32_t c_size_mult;
    uint32_t read_bl_len;
    uint32_t blocknr;
    uint32_t block_len;

    csd0 = sdio_response_get(SDIO_RESPONSE0);
    csd1 = sdio_response_get(SDIO_RESPONSE1);
    csd2 = sdio_response_get(SDIO_RESPONSE2);
    csd_structure = (uint8_t)((csd0 >> 30U) & 0x03U);

    if(1U == csd_structure) {
        /* 高容量卡（SDHC/SDXC） */
        c_size = ((csd1 & 0x0000003FU) << 16U) | ((csd2 >> 16U) & 0x0000FFFFU);
        g_sector_count = (c_size + 1U) * 1024U;
    } else {
        /* 标准容量卡（SDSC） */
        read_bl_len = (csd1 >> 16U) & 0x0FU;
        c_size = ((csd1 & 0x000003FFU) << 2U) | ((csd2 >> 30U) & 0x03U);
        c_size_mult = (csd2 >> 15U) & 0x07U;
        blocknr = (c_size + 1U) << (c_size_mult + 2U);
        block_len = 1UL << read_bl_len;
        g_sector_count = (blocknr * block_len) / BSP_TFCARD_BLOCK_SIZE;
    }
}

/*-------------------------------------------------------------------------------------------------------------------
 * 函数简介     扇区号转 SD 命令地址
 * 参数说明     sector          扇区号
 * 返回参数     命令参数地址
 * 使用示例     addr = tfcard_sector_to_addr(0);
 * 详细说明     SDHC/SDXC 的命令地址就是块号（按 512 字节块寻址）；
 *              SDSC 需要换算成字节地址（块号 * 512）。
 *-----------------------------------------------------------------------------------------------------------------*/
static uint32_t tfcard_sector_to_addr(uint32_t sector)
{
    if(g_high_capacity) {
        return sector;
    }
    return sector * BSP_TFCARD_BLOCK_SIZE;
}

//-------------------------------------------------------------------------------------------------------------------
// 函数简介     TF 卡 GPIO 初始化
// 参数说明     void
// 返回参数     void
// 使用示例     bsp_tfcard_gpio_init();
// 详细说明     上电由 sys_app_init() 调用（只配引脚，不初始化卡）。
//              D0~D3、CLK、CMD 配成复用 AF12、上拉、推挽 50MHz；
//              CD（卡检测）配成上拉输入，插卡时被卡座拉低。
//              单独拆出来是为了"上电不插卡也不会卡住"，真正初始化推迟到要写文件时。
//-------------------------------------------------------------------------------------------------------------------
void bsp_tfcard_gpio_init(void)
{
    rcu_periph_clock_enable(RCU_GPIOC);
    rcu_periph_clock_enable(RCU_GPIOD);
    rcu_periph_clock_enable(RCU_GPIOE);
    rcu_periph_clock_enable(RCU_SDIO);

    gpio_af_set(GPIOC, BSP_TFCARD_GPIO_AF, BSP_TFCARD_D0_PIN | BSP_TFCARD_D1_PIN | BSP_TFCARD_D2_PIN | BSP_TFCARD_D3_PIN | BSP_TFCARD_CLK_PIN);
    gpio_af_set(GPIOD, BSP_TFCARD_GPIO_AF, BSP_TFCARD_CMD_PIN);
    gpio_mode_set(GPIOC, GPIO_MODE_AF, GPIO_PUPD_PULLUP, BSP_TFCARD_D0_PIN | BSP_TFCARD_D1_PIN | BSP_TFCARD_D2_PIN | BSP_TFCARD_D3_PIN | BSP_TFCARD_CLK_PIN);
    gpio_output_options_set(GPIOC, GPIO_OTYPE_PP, GPIO_OSPEED_50MHZ, BSP_TFCARD_D0_PIN | BSP_TFCARD_D1_PIN | BSP_TFCARD_D2_PIN | BSP_TFCARD_D3_PIN | BSP_TFCARD_CLK_PIN);
    gpio_mode_set(GPIOD, GPIO_MODE_AF, GPIO_PUPD_PULLUP, BSP_TFCARD_CMD_PIN);
    gpio_output_options_set(GPIOD, GPIO_OTYPE_PP, GPIO_OSPEED_50MHZ, BSP_TFCARD_CMD_PIN);

    /* 卡检测脚：上拉输入，插卡后被卡座接地 */
    gpio_mode_set(BSP_TFCARD_CD_GPIO, GPIO_MODE_INPUT, GPIO_PUPD_PULLUP, BSP_TFCARD_CD_PIN);
}

//-------------------------------------------------------------------------------------------------------------------
// 函数简介     查询 TF 卡是否插入
// 参数说明     void
// 返回参数     1-已插入 0-未插入
// 使用示例     if(bsp_tfcard_is_inserted()) { ... }
// 详细说明     读 PE2 电平：低电平表示卡座开关闭合（有卡）。
//              这里每次都重新配一次引脚，防止别的代码改过 PE2 的模式。
//-------------------------------------------------------------------------------------------------------------------
uint8_t bsp_tfcard_is_inserted(void)
{
    rcu_periph_clock_enable(RCU_GPIOE);
    gpio_mode_set(BSP_TFCARD_CD_GPIO, GPIO_MODE_INPUT, GPIO_PUPD_PULLUP, BSP_TFCARD_CD_PIN);
    return (RESET == gpio_input_bit_get(BSP_TFCARD_CD_GPIO, BSP_TFCARD_CD_PIN)) ? 1U : 0U;
}

//-------------------------------------------------------------------------------------------------------------------
// 函数简介     TF 卡初始化
// 参数说明     void
// 返回参数     1-成功 0-失败
// 使用示例     bsp_tfcard_init();
// 详细说明     完整走一遍 SD 协议初始化（见文件头流程说明）。
//              几个细节：
//               1) 先用低速时钟（分频 178，约 400kHz 以下）；
//               2) ACMD41 最多重试 2000 次，每次间隔 1ms，等卡上电完成；
//               3) 从 OCR 的 HCS 位判断是否高容量卡；
//               4) 初始化成功后切 4 线、把时钟提到分频 2。
//              成功返回 1 并把 g_ready 置 1，之后才能调用读写函数。
//-------------------------------------------------------------------------------------------------------------------
uint8_t bsp_tfcard_init(void)
{
    uint32_t i;
    uint32_t resp;

    g_ready = 0;
    g_rca = 0;
    g_high_capacity = 0;
    g_sector_count = 0;

    if(0 == bsp_tfcard_is_inserted()) {
        return 0;                                  /* 没插卡直接返回 */
    }

    bsp_tfcard_gpio_init();
    sdio_deinit();
    sdio_power_state_set(SDIO_POWER_ON);
    tfcard_set_clock(178U);                        /* 初始化阶段低速 */
    sdio_bus_mode_set(SDIO_BUSMODE_1BIT);          /* 先单线，后面再切 4 线 */
    delay_1ms(5);                                  /* 上电稳定 */

    /* CMD0：复位，进入 idle 状态（此时无响应） */
    if(0 == tfcard_send_cmd(SD_CMD_GO_IDLE_STATE, 0, SDIO_RESPONSETYPE_NO, 1)) {
        return 0;
    }
    /* CMD8：告诉卡主机支持 2.7~3.6V（参数 0x1AA），老卡可能不响应，忽略结果 */
    (void)tfcard_send_cmd(SD_CMD_SEND_IF_COND, 0x000001AAUL, SDIO_RESPONSETYPE_SHORT, 0);

    /* ACMD41：循环查询，直到卡返回"上电完成"（OCR bit31=1） */
    for(i = 0; i < 2000U; i++) {
        if(0 == tfcard_app_cmd(SD_ACMD_SD_SEND_OP_COND, SD_OCR_VOLTAGE | SD_OCR_HCS, 1)) {
            delay_1ms(1);
            continue;
        }
        resp = sdio_response_get(SDIO_RESPONSE0);
        if(resp & SD_OCR_BUSY) {
            g_high_capacity = (resp & SD_OCR_HCS) ? 1U : 0U;   /* 判断是否 SDHC */
            break;
        }
        delay_1ms(1);
    }
    if(2000U == i) {
        return 0;                                  /* 超时：卡没起来 */
    }

    /* CMD2：取 CID（长响应） */
    if(0 == tfcard_send_cmd(SD_CMD_ALL_SEND_CID, 0, SDIO_RESPONSETYPE_LONG, 0)) {
        return 0;
    }
    /* CMD3：取 RCA，卡从此有了自己的地址 */
    if(0 == tfcard_send_cmd(SD_CMD_SET_REL_ADDR, 0, SDIO_RESPONSETYPE_SHORT, 0)) {
        return 0;
    }
    g_rca = (uint16_t)((sdio_response_get(SDIO_RESPONSE0) & SD_R6_RCA_MASK) >> 16U);

    /* CMD9：取 CSD 并解析容量 */
    if(0 == tfcard_send_cmd(SD_CMD_SEND_CSD, ((uint32_t)g_rca) << 16U, SDIO_RESPONSETYPE_LONG, 0)) {
        return 0;
    }
    tfcard_parse_csd();

    /* CMD7：选中这张卡，进入传输状态 */
    if(0 == tfcard_send_cmd(SD_CMD_SELECT_CARD, ((uint32_t)g_rca) << 16U, SDIO_RESPONSETYPE_SHORT, 0)) {
        return 0;
    }
    /* SDSC 才需要显式设块长度；SDHC 固定 512 字节块，不用设 */
    if(0 == g_high_capacity) {
        if(0 == tfcard_send_cmd(SD_CMD_SET_BLOCKLEN, BSP_TFCARD_BLOCK_SIZE, SDIO_RESPONSETYPE_SHORT, 0)) {
            return 0;
        }
    }
    /* ACMD6：切 4 线总线，然后真正把 SDIO 切到 4 线并提速 */
    (void)tfcard_app_cmd(SD_ACMD_SET_BUS_WIDTH, 2U, 0);
    sdio_bus_mode_set(SDIO_BUSMODE_4BIT);
    tfcard_set_clock(2U);

    g_ready = 1;
    return 1;
}

//-------------------------------------------------------------------------------------------------------------------
// 函数简介     读取扇区
// 参数说明     buff            接收缓冲区
// 参数说明     sector          起始扇区
// 参数说明     count           扇区数量
// 返回参数     1-成功 0-失败
// 使用示例     bsp_tfcard_read_blocks(buff, 0, 1);
// 详细说明     逐个扇区用 CMD17 读单块（FatFs 一次只请求 1 个扇区，够用）：
//               1) 配置数据长度 512、块传输、方向"到 SDIO"；
//               2) 使能数据通路 -> 发 CMD17 -> 等 RXDTVAL 逐字读走 128 个字；
//               3) 等 DTEND 表示整块收完；
//               4) 关闭数据通路并清标志。
//              读的过程中任何超时/CRC 错/溢出都立即返回失败。
//-------------------------------------------------------------------------------------------------------------------
uint8_t bsp_tfcard_read_blocks(uint8_t *buff, uint32_t sector, uint8_t count)
{
    uint8_t blk;
    uint16_t word_index;
    uint32_t word;
    uint32_t addr;

    if((0 == buff) || (0U == count) || (0 == g_ready)) {
        return 0;
    }

    for(blk = 0; blk < count; blk++) {
        addr = tfcard_sector_to_addr(sector + blk);
        tfcard_clear_data_flags();
        sdio_data_config(0xFFFFFFFFUL, BSP_TFCARD_BLOCK_SIZE, SDIO_DATABLOCKSIZE_512BYTES);
        sdio_data_transfer_config(SDIO_TRANSMODE_BLOCK, SDIO_TRANSDIRECTION_TOSDIO);
        sdio_dsm_enable();
        if(0 == tfcard_send_cmd(SD_CMD_READ_SINGLE_BLOCK, addr, SDIO_RESPONSETYPE_SHORT, 0)) {
            sdio_dsm_disable();
            return 0;
        }

        /* 512 字节 = 128 个 32 位字，按小端拼回字节流 */
        word_index = 0;
        while(word_index < (BSP_TFCARD_BLOCK_SIZE / 4U)) {
            if(RESET != sdio_flag_get(SDIO_FLAG_RXDTVAL)) {
                word = sdio_data_read();
                *buff++ = (uint8_t)(word);
                *buff++ = (uint8_t)(word >> 8U);
                *buff++ = (uint8_t)(word >> 16U);
                *buff++ = (uint8_t)(word >> 24U);
                word_index++;
            } else if((RESET != sdio_flag_get(SDIO_FLAG_DTTMOUT)) ||
                      (RESET != sdio_flag_get(SDIO_FLAG_DTCRCERR)) ||
                      (RESET != sdio_flag_get(SDIO_FLAG_RXORE))) {
                sdio_dsm_disable();
                tfcard_clear_data_flags();
                return 0;
            }
        }

        /* 等数据传输结束标志 */
        while(RESET == sdio_flag_get(SDIO_FLAG_DTEND)) {
            if((RESET != sdio_flag_get(SDIO_FLAG_DTTMOUT)) || (RESET != sdio_flag_get(SDIO_FLAG_DTCRCERR))) {
                sdio_dsm_disable();
                tfcard_clear_data_flags();
                return 0;
            }
        }
        sdio_dsm_disable();
        tfcard_clear_data_flags();
    }

    return 1;
}

//-------------------------------------------------------------------------------------------------------------------
// 函数简介     写入扇区
// 参数说明     buff            写入缓冲区
// 参数说明     sector          起始扇区
// 参数说明     count           扇区数量
// 返回参数     1-成功 0-失败
// 使用示例     bsp_tfcard_write_blocks(buff, 0, 1);
// 详细说明     和读相反：配置方向"到卡" -> 发 CMD24 -> 使能数据通路 ->
//              等 TFF（发送缓冲空）逐字写入 128 个字 -> 等 DTEND。
//              注意写命令要在数据通路使能之前发出，顺序和读略有不同。
//-------------------------------------------------------------------------------------------------------------------
uint8_t bsp_tfcard_write_blocks(const uint8_t *buff, uint32_t sector, uint8_t count)
{
    uint8_t blk;
    uint16_t word_index;
    uint32_t word;
    uint32_t addr;

    if((0 == buff) || (0U == count) || (0 == g_ready)) {
        return 0;
    }

    for(blk = 0; blk < count; blk++) {
        addr = tfcard_sector_to_addr(sector + blk);
        tfcard_clear_data_flags();
        sdio_data_config(0xFFFFFFFFUL, BSP_TFCARD_BLOCK_SIZE, SDIO_DATABLOCKSIZE_512BYTES);
        sdio_data_transfer_config(SDIO_TRANSMODE_BLOCK, SDIO_TRANSDIRECTION_TOCARD);
        if(0 == tfcard_send_cmd(SD_CMD_WRITE_SINGLE_BLOCK, addr, SDIO_RESPONSETYPE_SHORT, 0)) {
            return 0;
        }
        sdio_dsm_enable();

        for(word_index = 0; word_index < (BSP_TFCARD_BLOCK_SIZE / 4U); word_index++) {
            while(RESET != sdio_flag_get(SDIO_FLAG_TFF)) {
                if((RESET != sdio_flag_get(SDIO_FLAG_DTTMOUT)) ||
                   (RESET != sdio_flag_get(SDIO_FLAG_DTCRCERR)) ||
                   (RESET != sdio_flag_get(SDIO_FLAG_TXURE))) {
                    sdio_dsm_disable();
                    tfcard_clear_data_flags();
                    return 0;
                }
            }
            /* 4 个字节拼成一个 32 位字，小端顺序 */
            word = (uint32_t)buff[0] | ((uint32_t)buff[1] << 8U) | ((uint32_t)buff[2] << 16U) | ((uint32_t)buff[3] << 24U);
            sdio_data_write(word);
            buff += 4;
        }

        /* 等整块写完 */
        while(RESET == sdio_flag_get(SDIO_FLAG_DTEND)) {
            if((RESET != sdio_flag_get(SDIO_FLAG_DTTMOUT)) || (RESET != sdio_flag_get(SDIO_FLAG_DTCRCERR))) {
                sdio_dsm_disable();
                tfcard_clear_data_flags();
                return 0;
            }
        }
        sdio_dsm_disable();
        tfcard_clear_data_flags();
    }

    return 1;
}

//-------------------------------------------------------------------------------------------------------------------
// 函数简介     获取扇区总数
// 参数说明     void
// 返回参数     扇区数量（0 表示还没初始化成功）
// 使用示例     sectors = bsp_tfcard_get_sector_count();
// 详细说明     值来自 CSD 解析，自检命令用它算出卡的 KB 容量显示。
//-------------------------------------------------------------------------------------------------------------------
uint32_t bsp_tfcard_get_sector_count(void)
{
    return g_sector_count;
}

/****************************End*****************************/
