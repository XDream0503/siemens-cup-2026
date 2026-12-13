/************************************************************
 * 文件: bsp_spiflash.c
 * 说明: GD25Q40E 外部 SPI Flash 驱动
 *
 * ------------------------------------------------------------------
 * 文件功能：通过 SPI1 读写板载外部 Flash（GD25Q40E，512KB），
 *           用来掉电保存系统参数和审计日志编号。
 *
 * 硬件连接：CS = PB12，SCK = PB13，MISO = PB14，MOSI = PB15，
 *           复用功能 AF5，SPI 主机、模式 0（CPOL=0/CPHA=1EDGE）、
 *           8 位帧、MSB 先发、时钟 = PCLK/16。
 *
 * Flash 的三条铁律（代码里处处体现）：
 *   1) 写之前必须发 WREN（写使能），否则数据写不进去；
 *   2) 每次写/擦之后必须等 BUSY 位清零，期间不能发新命令；
 *   3) 只能按 4KB 扇区擦除、按 256 字节页编程，
 *      跨页写要拆成多次（bsp_spiflash_write 里做了自动拆分）。
 *
 * 本工程只用一个扇区：BSP_SPIFLASH_PARAM_ADDR = 0x0003F000（最后一个扇区），
 * 专门放参数结构体，不和别的数据混用。
 * ------------------------------------------------------------------
 ************************************************************/

#include "bsp_spiflash.h"
#include "systick.h"

/* GD25Q40E 的常用命令码（见数据手册指令表） */
#define FLASH_CMD_WRITE_ENABLE         0x06U   /* 写使能 */
#define FLASH_CMD_READ_STATUS          0x05U   /* 读状态寄存器 */
#define FLASH_CMD_READ_ID              0x9FU   /* 读 JEDEC ID */
#define FLASH_CMD_READ_DATA            0x03U   /* 读数据 */
#define FLASH_CMD_PAGE_PROGRAM         0x02U   /* 页编程（写） */
#define FLASH_CMD_SECTOR_ERASE         0x20U   /* 4KB 扇区擦除 */

#define FLASH_STATUS_BUSY              0x01U        /* 状态寄存器 bit0：忙标志 */
#define FLASH_SPI_TIMEOUT              0x0000FFFFUL /* 单字节收发的轮询上限 */
#define FLASH_BUSY_TIMEOUT             0x000FFFFFUL /* 等待擦写完成的轮询上限 */

/* 片选：低有效 */
#define FLASH_CS_LOW()                 gpio_bit_reset(BSP_SPIFLASH_GPIO, BSP_SPIFLASH_CS_PIN)
#define FLASH_CS_HIGH()                gpio_bit_set(BSP_SPIFLASH_GPIO, BSP_SPIFLASH_CS_PIN)

/* 本次操作是否发生过超时/错误，1 表示出错，供上层判断返回值 */
static uint8_t g_flash_error = 0;

/*-------------------------------------------------------------------------------------------------------------------
 * 函数简介     SPI 收发一个字节
 * 参数说明     dat             要发送的字节
 * 返回参数     同时收到的字节；超时返回 0xFF
 * 使用示例     r = spiflash_transfer(0xFF);
 * 详细说明     SPI 是全双工：发一个字节的同时收一个字节。
 *              先等 TBE（发送缓冲空）写数据，再等 RBNE（接收缓冲非空）读数据，
 *              两处都带轮询上限，超时就置错误标志并返回 0xFF，
 *              避免 Flash 没接好时整个系统卡死。
 *-----------------------------------------------------------------------------------------------------------------*/
static uint8_t spiflash_transfer(uint8_t dat)
{
    uint32_t retry = FLASH_SPI_TIMEOUT;

    while((RESET == spi_i2s_flag_get(BSP_SPIFLASH_SPI, SPI_FLAG_TBE)) && (retry > 0U)) {
        retry--;
    }
    if(0U == retry) {
        g_flash_error = 1;
        return 0xFFU;
    }
    spi_i2s_data_transmit(BSP_SPIFLASH_SPI, dat);

    retry = FLASH_SPI_TIMEOUT;
    while((RESET == spi_i2s_flag_get(BSP_SPIFLASH_SPI, SPI_FLAG_RBNE)) && (retry > 0U)) {
        retry--;
    }
    if(0U == retry) {
        g_flash_error = 1;
        return 0xFFU;
    }
    return (uint8_t)spi_i2s_data_receive(BSP_SPIFLASH_SPI);
}

/*-------------------------------------------------------------------------------------------------------------------
 * 函数简介     发送写使能命令
 * 参数说明     void
 * 返回参数     void
 * 使用示例     spiflash_write_enable();
 * 详细说明     Flash 每次写/擦之前都要先发 0x06，内部 WREN 锁存器置位后
 *              才允许下一次编程/擦除，且只对紧接着的一条命令有效。
 *-----------------------------------------------------------------------------------------------------------------*/
static void spiflash_write_enable(void)
{
    FLASH_CS_LOW();
    spiflash_transfer(FLASH_CMD_WRITE_ENABLE);
    FLASH_CS_HIGH();
}

/*-------------------------------------------------------------------------------------------------------------------
 * 函数简介     读状态寄存器
 * 参数说明     void
 * 返回参数     状态寄存器值，bit0 = BUSY
 * 使用示例     status = spiflash_read_status();
 * 详细说明     擦除/写入期间 BUSY 为 1，必须等它清零才能发下一条命令。
 *-----------------------------------------------------------------------------------------------------------------*/
static uint8_t spiflash_read_status(void)
{
    uint8_t status;

    FLASH_CS_LOW();
    spiflash_transfer(FLASH_CMD_READ_STATUS);
    status = spiflash_transfer(0xFFU);   /* 发哑字节换回状态值 */
    FLASH_CS_HIGH();
    return status;
}

/*-------------------------------------------------------------------------------------------------------------------
 * 函数简介     等待 Flash 空闲
 * 参数说明     void
 * 返回参数     1-空闲 0-超时或出错
 * 使用示例     spiflash_wait_idle();
 * 详细说明     轮询 BUSY 位直到清零，带轮询上限，
 *              Flash 未响应时超时返回 0。
 *-----------------------------------------------------------------------------------------------------------------*/
static uint8_t spiflash_wait_idle(void)
{
    uint32_t retry = FLASH_BUSY_TIMEOUT;

    while((spiflash_read_status() & FLASH_STATUS_BUSY) && (retry > 0U)) {
        retry--;
    }
    if((0U == retry) || g_flash_error) {
        g_flash_error = 1;
        return 0;
    }
    return 1;
}

/*-------------------------------------------------------------------------------------------------------------------
 * 函数简介     发送 24 位地址
 * 参数说明     addr            地址
 * 返回参数     void
 * 使用示例     spiflash_send_addr(0x0003F000);
 * 详细说明     Flash 地址是 24 位，高位在前，连发 3 个字节。
 *-----------------------------------------------------------------------------------------------------------------*/
static void spiflash_send_addr(uint32_t addr)
{
    spiflash_transfer((uint8_t)(addr >> 16U));
    spiflash_transfer((uint8_t)(addr >> 8U));
    spiflash_transfer((uint8_t)addr);
}

/*-------------------------------------------------------------------------------------------------------------------
 * 函数简介     页编程（写一页，最多 256 字节）
 * 参数说明     addr            页内起始地址
 * 返回参数     void
 * 使用示例     spiflash_page_program(addr, buff, 256);
 * 详细说明     顺序：写使能 -> CS 拉低 -> 命令 -> 24 位地址 -> 数据 -> CS 拉高
 *              -> 等 BUSY 清零。
 *              调用者必须保证这一页不跨界（bsp_spiflash_write 已经做了拆分）。
 *-----------------------------------------------------------------------------------------------------------------*/
static void spiflash_page_program(uint32_t addr, const uint8_t *buff, uint16_t len)
{
    uint16_t i;

    spiflash_write_enable();
    FLASH_CS_LOW();
    spiflash_transfer(FLASH_CMD_PAGE_PROGRAM);
    spiflash_send_addr(addr);
    for(i = 0; i < len; i++) {
        spiflash_transfer(buff[i]);
    }
    FLASH_CS_HIGH();
    spiflash_wait_idle();
}

//-------------------------------------------------------------------------------------------------------------------
// 函数简介     SPI Flash 初始化
// 参数说明     void
// 返回参数     void
// 使用示例     bsp_spiflash_init();
// 详细说明     步骤：开 GPIOB/SPI1 时钟 -> SCK/MISO/MOSI 复用 AF5 ->
//              推挽 50MHz -> CS 配成普通推挽输出并先拉高（不选中）-> SPI 参数：
//              主机、全双工、8 位、软件 NSS、MSB 先发、模式 0、16 分频。
//              注意 CS 是普通 GPIO 输出，不是硬件 NSS，所以要手动拉高拉低。
//-------------------------------------------------------------------------------------------------------------------
void bsp_spiflash_init(void)
{
    spi_parameter_struct spi_init_struct;

    g_flash_error = 0;

    rcu_periph_clock_enable(BSP_SPIFLASH_GPIO_RCU);
    rcu_periph_clock_enable(BSP_SPIFLASH_SPI_RCU);

    gpio_af_set(BSP_SPIFLASH_GPIO, BSP_SPIFLASH_GPIO_AF, BSP_SPIFLASH_SCK_PIN);
    gpio_af_set(BSP_SPIFLASH_GPIO, BSP_SPIFLASH_GPIO_AF, BSP_SPIFLASH_MISO_PIN);
    gpio_af_set(BSP_SPIFLASH_GPIO, BSP_SPIFLASH_GPIO_AF, BSP_SPIFLASH_MOSI_PIN);
    gpio_mode_set(BSP_SPIFLASH_GPIO, GPIO_MODE_AF, GPIO_PUPD_PULLUP,
                  BSP_SPIFLASH_SCK_PIN | BSP_SPIFLASH_MISO_PIN | BSP_SPIFLASH_MOSI_PIN);
    gpio_output_options_set(BSP_SPIFLASH_GPIO, GPIO_OTYPE_PP, GPIO_OSPEED_50MHZ,
                            BSP_SPIFLASH_SCK_PIN | BSP_SPIFLASH_MISO_PIN | BSP_SPIFLASH_MOSI_PIN);

    /* CS 用普通输出，初始化时先拉高，保证 SPI 配置过程中 Flash 不被选中 */
    gpio_mode_set(BSP_SPIFLASH_GPIO, GPIO_MODE_OUTPUT, GPIO_PUPD_PULLUP, BSP_SPIFLASH_CS_PIN);
    gpio_output_options_set(BSP_SPIFLASH_GPIO, GPIO_OTYPE_PP, GPIO_OSPEED_50MHZ, BSP_SPIFLASH_CS_PIN);
    FLASH_CS_HIGH();

    spi_i2s_deinit(BSP_SPIFLASH_SPI);
    spi_struct_para_init(&spi_init_struct);
    spi_init_struct.device_mode = SPI_MASTER;                        /* 主机 */
    spi_init_struct.trans_mode = SPI_TRANSMODE_FULLDUPLEX;           /* 全双工 */
    spi_init_struct.frame_size = SPI_FRAMESIZE_8BIT;                 /* 8 位帧 */
    spi_init_struct.nss = SPI_NSS_SOFT;                              /* 软件片选 */
    spi_init_struct.endian = SPI_ENDIAN_MSB;                         /* 高位先发 */
    spi_init_struct.clock_polarity_phase = SPI_CK_PL_LOW_PH_1EDGE;   /* 模式 0 */
    spi_init_struct.prescale = SPI_PSC_16;                           /* 时钟 = PCLK/16 */
    spi_init(BSP_SPIFLASH_SPI, &spi_init_struct);
    spi_enable(BSP_SPIFLASH_SPI);
}

//-------------------------------------------------------------------------------------------------------------------
// 函数简介     读取 Flash JEDEC ID
// 参数说明     void
// 返回参数     24bit JEDEC ID，GD25Q40E 常见为 0xC84013；通信失败返回 0
// 使用示例     id = bsp_spiflash_read_id();
// 详细说明     发 0x9F 后连读 3 个字节：厂商 ID + 存储器类型 + 容量。
//              自检命令 test 用它判断 Flash 是否正常（全 0/全 F 视为异常）。
//-------------------------------------------------------------------------------------------------------------------
uint32_t bsp_spiflash_read_id(void)
{
    uint32_t id;

    g_flash_error = 0;
    FLASH_CS_LOW();
    spiflash_transfer(FLASH_CMD_READ_ID);
    id = ((uint32_t)spiflash_transfer(0xFFU) << 16U);
    id |= ((uint32_t)spiflash_transfer(0xFFU) << 8U);
    id |= spiflash_transfer(0xFFU);
    FLASH_CS_HIGH();
    if(g_flash_error) {
        return 0;
    }
    return id;
}

//-------------------------------------------------------------------------------------------------------------------
// 函数简介     读取 Flash 数据
// 参数说明     addr            起始地址
// 参数说明     buff            读取缓冲区
// 参数说明     len             读取长度
// 返回参数     1-成功 0-失败
// 使用示例     bsp_spiflash_read(addr, buff, len);
// 详细说明     读命令 0x03 支持连续读、自动地址递增，所以一次 CS 周期内
//              可以把整块数据读完，不需要分页。
//              中途一旦出现收发超时，立即拉高 CS 并返回失败，
//              避免读到半截数据被当成有效参数。
//-------------------------------------------------------------------------------------------------------------------
uint8_t bsp_spiflash_read(uint32_t addr, uint8_t *buff, uint32_t len)
{
    uint32_t i;

    if((0 == buff) || (0U == len)) {
        return 0;
    }

    g_flash_error = 0;
    FLASH_CS_LOW();
    spiflash_transfer(FLASH_CMD_READ_DATA);
    spiflash_send_addr(addr);
    for(i = 0; i < len; i++) {
        buff[i] = spiflash_transfer(0xFFU);   /* 哑字节换数据 */
        if(g_flash_error) {
            FLASH_CS_HIGH();
            return 0;
        }
    }
    FLASH_CS_HIGH();
    return g_flash_error ? 0U : 1U;
}

//-------------------------------------------------------------------------------------------------------------------
// 函数简介     擦除一个 4KB 扇区
// 参数说明     addr            扇区内任意地址（内部会按 4KB 对齐）
// 返回参数     1-成功 0-失败
// 使用示例     bsp_spiflash_erase_sector(BSP_SPIFLASH_PARAM_ADDR);
// 详细说明     Flash 的最小擦除单位是 4KB，不能按字节擦。
//              addr & ~(4096-1) 把地址向下对齐到扇区首地址。
//              擦除后该扇区全部变成 0xFF。
//-------------------------------------------------------------------------------------------------------------------
uint8_t bsp_spiflash_erase_sector(uint32_t addr)
{
    addr &= ~(BSP_SPIFLASH_SECTOR_SIZE - 1U);
    g_flash_error = 0;
    spiflash_write_enable();
    FLASH_CS_LOW();
    spiflash_transfer(FLASH_CMD_SECTOR_ERASE);
    spiflash_send_addr(addr);
    FLASH_CS_HIGH();
    return spiflash_wait_idle();     /* 擦除比写慢，必须等 BUSY 清零 */
}

//-------------------------------------------------------------------------------------------------------------------
// 函数简介     写入 Flash 数据，自动跨页
// 参数说明     addr            起始地址
// 参数说明     buff            写入数据
// 参数说明     len             写入长度
// 返回参数     1-成功 0-失败
// 使用示例     bsp_spiflash_write(addr, buff, len);
// 详细说明     页编程不能跨 256 字节页边界（跨页会在页首回卷覆盖）。
//              这里先算出当前地址在页内的偏移 offset，本次最多写
//              (256 - offset) 字节，然后地址后移、offset 归零，循环直到写完。
//              调用前必须确保目标区域已擦除（写只能把 1 变 0）。
//-------------------------------------------------------------------------------------------------------------------
uint8_t bsp_spiflash_write(uint32_t addr, const uint8_t *buff, uint32_t len)
{
    uint32_t offset;
    uint16_t page_len;

    if((0 == buff) || (0U == len)) {
        return 0;
    }

    offset = addr % BSP_SPIFLASH_PAGE_SIZE;
    while(len > 0U) {
        page_len = (uint16_t)(BSP_SPIFLASH_PAGE_SIZE - offset);
        if(page_len > len) {
            page_len = (uint16_t)len;
        }
        g_flash_error = 0;
        spiflash_page_program(addr, buff, page_len);
        if(g_flash_error) {
            return 0;
        }
        addr += page_len;
        buff += page_len;
        len -= page_len;
        offset = 0U;                 /* 后续都从页首开始 */
    }

    return 1;
}

/****************************End*****************************/
