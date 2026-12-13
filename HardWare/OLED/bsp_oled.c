/************************************************************
 * 文件: bsp_oled.c
 * 说明: 板载 OLED 基础驱动，使用软件 I2C
 *
 * ------------------------------------------------------------------
 * 文件功能：驱动板载 0.96 寸 OLED（SSD1306 兼容控制器），
 *           在采样时显示"当前时分秒 + 工程值电压"，空闲时显示 system idle。
 *
 * 硬件连接：SCL = PB8，SDA = PB9，开漏输出，靠外部上拉。
 *           I2C 从机地址 0x78（7 位 0x3C 左移一位）。
 *
 * 采用软件 I2C：每轮采样刷新一帧，速率要求低，由 GPIO 模拟时序。
 *
 * 显示结构：SSD1306 把 128x64 的屏分成 8 页（page），每页 8 行像素。
 *           本驱动只用前 4 页，每页 128 列，写一个字符占 6 列 x 8 行。
 *
 * 字库：只做了工程需要的最小字符集（数字、冒号、点、减号、V、以及
 *       system idle 用到的字母）。每个字符 6 字节，纵向取模，低位在上。
 *       要加新字符就往 g_font 表里加一条，缺字符时按空格显示。
 * ------------------------------------------------------------------
 ************************************************************/

#include "bsp_oled.h"
#include "systick.h"

#define OLED_ADDR        0x78U   /* I2C 从机地址（0x3C << 1） */
#define OLED_CMD         0x00U   /* 控制字节：后面跟的是命令 */
#define OLED_DATA        0x40U   /* 控制字节：后面跟的是显示数据 */
#define OLED_PAGE_NUM    4U      /* 本驱动使用的页数（4 页 = 32 行像素） */

/* 软件 I2C 的引脚操作宏（开漏输出，靠外部上拉拉高） */
#define OLED_SCL_HIGH()  gpio_bit_set(BSP_OLED_GPIO, BSP_OLED_CLK_PIN)
#define OLED_SCL_LOW()   gpio_bit_reset(BSP_OLED_GPIO, BSP_OLED_CLK_PIN)
#define OLED_SDA_HIGH()  gpio_bit_set(BSP_OLED_GPIO, BSP_OLED_DAT_PIN)
#define OLED_SDA_LOW()   gpio_bit_reset(BSP_OLED_GPIO, BSP_OLED_DAT_PIN)

/* 一个字符：ASCII 字符 + 6 列点阵数据（每字节一列，bit0 在上） */
typedef struct {
    char ch;
    uint8_t data[6];
} oled_font6x8_t;

/* 最小字库：数字 0~9、'-'、':'、'.'，以及 system idle 和 V 需要的字母 */
static const oled_font6x8_t g_font[] = {
    {' ', {0x00,0x00,0x00,0x00,0x00,0x00}},
    {'-', {0x08,0x08,0x08,0x08,0x08,0x00}},
    {':', {0x00,0x36,0x36,0x00,0x00,0x00}},
    {'.', {0x00,0x60,0x60,0x00,0x00,0x00}},
    {'0', {0x3E,0x51,0x49,0x45,0x3E,0x00}},
    {'1', {0x00,0x42,0x7F,0x40,0x00,0x00}},
    {'2', {0x42,0x61,0x51,0x49,0x46,0x00}},
    {'3', {0x21,0x41,0x45,0x4B,0x31,0x00}},
    {'4', {0x18,0x14,0x12,0x7F,0x10,0x00}},
    {'5', {0x27,0x45,0x45,0x45,0x39,0x00}},
    {'6', {0x3C,0x4A,0x49,0x49,0x30,0x00}},
    {'7', {0x01,0x71,0x09,0x05,0x03,0x00}},
    {'8', {0x36,0x49,0x49,0x49,0x36,0x00}},
    {'9', {0x06,0x49,0x49,0x29,0x1E,0x00}},
    {'V', {0x1F,0x20,0x40,0x20,0x1F,0x00}},
    {'d', {0x38,0x44,0x44,0x48,0x7F,0x00}},
    {'e', {0x38,0x54,0x54,0x54,0x18,0x00}},
    {'i', {0x00,0x44,0x7D,0x40,0x00,0x00}},
    {'l', {0x00,0x41,0x7F,0x40,0x00,0x00}},
    {'m', {0x7C,0x04,0x18,0x04,0x78,0x00}},
    {'s', {0x48,0x54,0x54,0x54,0x20,0x00}},
    {'t', {0x04,0x3F,0x44,0x40,0x20,0x00}},
    {'y', {0x0C,0x50,0x50,0x50,0x3C,0x00}},
};

/*-------------------------------------------------------------------------------------------------------------------
 * 函数简介     软件 I2C 的位延时
 * 参数说明     void
 * 返回参数     void
 * 使用示例     oled_delay();
 * 详细说明     空循环约 200 次，在 168MHz 下约 1~2us，
 *              对应 I2C 速率约 200~400kHz，SSD1306 能稳定识别。
 *              用 volatile 防止编译器把空循环优化掉。
 *-----------------------------------------------------------------------------------------------------------------*/
static void oled_delay(void)
{
    volatile uint16_t i;
    /* 168MHz system: ~1us per ~168 cycles, need multiple cycles for I2C timing */
    for(i = 0; i < 200U; i++) {
    }
}

/*-------------------------------------------------------------------------------------------------------------------
 * 函数简介     OLED 上电等待
 * 参数说明     void
 * 返回参数     void
 * 使用示例     oled_power_on_delay();
 * 详细说明     SSD1306 上电后需要等内部稳压稳定，否则第一条命令会丢。
 *              使用空循环延时：本函数在 SysTick 启动前调用，
 *              delay_1ms() 此时不可用。
 *-----------------------------------------------------------------------------------------------------------------*/
static void oled_power_on_delay(void)
{
    volatile uint32_t i;

    /* Do not use delay_1ms() here. If SysTick is not ticking during early
     * board bring-up, delay_1ms() will block before the serial command loop.
     */
    for(i = 0; i < 800000UL; i++) {
    }
}

/*-------------------------------------------------------------------------------------------------------------------
 * 函数简介     I2C 起始信号
 * 参数说明     void
 * 返回参数     void
 * 使用示例     oled_i2c_start();
 * 详细说明     SCL 高电平期间 SDA 由高变低 = 起始。
 *-----------------------------------------------------------------------------------------------------------------*/
static void oled_i2c_start(void)
{
    OLED_SDA_HIGH();
    OLED_SCL_HIGH();
    oled_delay();
    OLED_SDA_LOW();      /* SCL 高时拉低 SDA：起始条件 */
    oled_delay();
    OLED_SCL_LOW();
}

/*-------------------------------------------------------------------------------------------------------------------
 * 函数简介     I2C 停止信号
 * 参数说明     void
 * 返回参数     void
 * 使用示例     oled_i2c_stop();
 * 详细说明     SCL 高电平期间 SDA 由低变高 = 停止。
 *-----------------------------------------------------------------------------------------------------------------*/
static void oled_i2c_stop(void)
{
    OLED_SDA_LOW();
    OLED_SCL_HIGH();
    oled_delay();
    OLED_SDA_HIGH();     /* SCL 高时拉高 SDA：停止条件 */
    oled_delay();
}

/*-------------------------------------------------------------------------------------------------------------------
 * 函数简介     I2C 发送一个字节
 * 参数说明     dat             待发送字节
 * 返回参数     void
 * 使用示例     oled_i2c_write_byte(0x78);
 * 详细说明     MSB 先发：每次把最高位放到 SDA，SCL 打一拍，
 *              8 位发完后补第 9 个时钟（这里不检测 ACK，只负责收尾）。
 *-----------------------------------------------------------------------------------------------------------------*/
static void oled_i2c_write_byte(uint8_t dat)
{
    uint8_t i;

    for(i = 0; i < 8U; i++) {
        if(dat & 0x80U) {
            OLED_SDA_HIGH();
        } else {
            OLED_SDA_LOW();
        }
        oled_delay();
        OLED_SCL_HIGH();
        oled_delay();
        OLED_SCL_LOW();
        dat <<= 1;
    }

    /* 第 9 个时钟：应答位（主机释放 SDA，这里不判断从机是否应答） */
    OLED_SDA_HIGH();
    oled_delay();
    OLED_SCL_HIGH();
    oled_delay();
    OLED_SCL_LOW();
}

/*-------------------------------------------------------------------------------------------------------------------
 * 函数简介     写一个命令或一个显示数据
 * 参数说明     mode            OLED_CMD(0x00) 命令 / OLED_DATA(0x40) 数据
 * 参数说明     dat             内容
 * 返回参数     void
 * 使用示例     oled_write(OLED_CMD, 0xAE);
 * 详细说明     一次完整的 I2C 事务：起始 -> 从机地址 -> 控制字节 -> 数据 -> 停止。
 *              SSD1306 靠控制字节区分"这条是命令还是显存数据"。
 *-----------------------------------------------------------------------------------------------------------------*/
static void oled_write(uint8_t mode, uint8_t dat)
{
    oled_i2c_start();
    oled_i2c_write_byte(OLED_ADDR);
    oled_i2c_write_byte(mode);
    oled_i2c_write_byte(dat);
    oled_i2c_stop();
}

/*-------------------------------------------------------------------------------------------------------------------
 * 函数简介     设置显示位置（页 + 列）
 * 参数说明     page            页号 0~7（本驱动只用 0~3）
 * 参数说明     col             列号 0~127
 * 返回参数     void
 * 使用示例     oled_set_pos(0, 0);
 * 详细说明     SSD1306 的列地址分低 4 位和高 4 位两次写：
 *              0x00|低4位、0x10|高4位，页地址用 0xB0+page。
 *-----------------------------------------------------------------------------------------------------------------*/
static void oled_set_pos(uint8_t page, uint8_t col)
{
    oled_write(OLED_CMD, (uint8_t)(0xB0U + page));
    oled_write(OLED_CMD, (uint8_t)(0x00U + (col & 0x0FU)));
    oled_write(OLED_CMD, (uint8_t)(0x10U + ((col >> 4U) & 0x0FU)));
}

/*-------------------------------------------------------------------------------------------------------------------
 * 函数简介     查字符点阵
 * 参数说明     ch              字符
 * 返回参数     6 字节点阵指针，找不到返回空格的点阵
 * 使用示例     font = oled_get_font('8');
 * 详细说明     线性查表，字库很小（23 条），查表开销可以忽略。
 *-----------------------------------------------------------------------------------------------------------------*/
static const uint8_t *oled_get_font(char ch)
{
    uint16_t i;

    for(i = 0; i < (sizeof(g_font) / sizeof(g_font[0])); i++) {
        if(g_font[i].ch == ch) {
            return g_font[i].data;
        }
    }
    return g_font[0].data;      /* 缺字符按空格显示 */
}

//-------------------------------------------------------------------------------------------------------------------
// 函数简介     OLED 初始化
// 参数说明     void
// 返回参数     void
// 使用示例     bsp_oled_init();
// 详细说明     先配 PB8/PB9 为开漏输出并拉高总线，等电源稳定，
//              再按 SSD1306 手册写一串初始化命令（下面每条都有注释），
//              最后清屏。
//-------------------------------------------------------------------------------------------------------------------
void bsp_oled_init(void)
{
    rcu_periph_clock_enable(BSP_OLED_GPIO_RCU);
    gpio_mode_set(BSP_OLED_GPIO, GPIO_MODE_OUTPUT, GPIO_PUPD_PULLUP, BSP_OLED_CLK_PIN | BSP_OLED_DAT_PIN);
    gpio_output_options_set(BSP_OLED_GPIO, GPIO_OTYPE_OD, GPIO_OSPEED_50MHZ, BSP_OLED_CLK_PIN | BSP_OLED_DAT_PIN);
    OLED_SCL_HIGH();
    OLED_SDA_HIGH();

    oled_power_on_delay();
    oled_write(OLED_CMD, 0xAE);   /* 关闭显示（配置期间先关，避免花屏） */
    oled_write(OLED_CMD, 0x20);   /* 设置内存寻址模式 */
    oled_write(OLED_CMD, 0x02);   /* 页寻址模式（按页写，适合本驱动的定位方式） */
    oled_write(OLED_CMD, 0xB0);   /* 页起始地址 = 第 0 页 */
    oled_write(OLED_CMD, 0xC8);   /* COM 扫描方向：从下往上（屏幕正装） */
    oled_write(OLED_CMD, 0x00);   /* 列低 4 位地址 = 0 */
    oled_write(OLED_CMD, 0x10);   /* 列高 4 位地址 = 0 */
    oled_write(OLED_CMD, 0x40);   /* 显示起始行 = 0 */
    oled_write(OLED_CMD, 0x81);   /* 设置对比度 */
    oled_write(OLED_CMD, 0x7F);   /* 对比度值 0x7F（中等亮度） */
    oled_write(OLED_CMD, 0xA1);   /* 段重映射：左右方向（屏幕正装） */
    oled_write(OLED_CMD, 0xA6);   /* 正常显示（非反白） */
    oled_write(OLED_CMD, 0xA8);   /* 设置多路复用率 */
    oled_write(OLED_CMD, 0x1F);   /* 1/32 duty（本屏只用 32 行） */
    oled_write(OLED_CMD, 0xA4);   /* 显示跟随 RAM 内容（不用全亮测试模式） */
    oled_write(OLED_CMD, 0xD3);   /* 设置显示偏移 */
    oled_write(OLED_CMD, 0x00);   /* 偏移 0 行 */
    oled_write(OLED_CMD, 0xD5);   /* 设置时钟分频/振荡频率 */
    oled_write(OLED_CMD, 0x80);   /* 默认分频 */
    oled_write(OLED_CMD, 0xD9);   /* 设置预充电周期 */
    oled_write(OLED_CMD, 0xF1);   /* 预充电值 */
    oled_write(OLED_CMD, 0xDA);   /* 设置 COM 引脚硬件配置 */
    oled_write(OLED_CMD, 0x02);   /* 按顺序 COM 引脚配置 */
    oled_write(OLED_CMD, 0xDB);   /* 设置 VCOMH 电压 */
    oled_write(OLED_CMD, 0x40);   /* VCOMH 电压档位 */
    oled_write(OLED_CMD, 0x8D);   /* 电荷泵设置 */
    oled_write(OLED_CMD, 0x14);   /* 打开电荷泵（不打开屏幕不亮） */
    oled_write(OLED_CMD, 0xAF);   /* 打开显示 */
    bsp_oled_clear();
}

//-------------------------------------------------------------------------------------------------------------------
// 函数简介     OLED 清屏
// 参数说明     void
// 返回参数     void
// 使用示例     bsp_oled_clear();
// 详细说明     逐页、逐列写 0x00，把 4 页 128 列的显存全部清零。
//              一帧要写 512 个字节，软件 I2C 下约 10ms 左右，可接受。
//-------------------------------------------------------------------------------------------------------------------
void bsp_oled_clear(void)
{
    uint8_t page;
    uint8_t col;

    for(page = 0; page < OLED_PAGE_NUM; page++) {
        oled_set_pos(page, 0);
        for(col = 0; col < 128U; col++) {
            oled_write(OLED_DATA, 0x00);
        }
    }
}

//-------------------------------------------------------------------------------------------------------------------
// 函数简介     OLED 显示字符串
// 参数说明     row             行，0-7（本驱动只用 0~3）
// 参数说明     col             列，0-127
// 返回参数     void
// 使用示例     bsp_oled_show_string(0, 0, "system idle");
// 详细说明     从 (row, col) 开始逐字符写 6 列点阵，每写一个字符列号 +6。
//              列号到 122 就停，防止写超 128 列导致换行错位。
//              注意：本函数不清屏，覆盖显示前请先调用 bsp_oled_clear()。
//-------------------------------------------------------------------------------------------------------------------
void bsp_oled_show_string(uint8_t row, uint8_t col, const char *str)
{
    uint8_t i;
    const uint8_t *font;

    if(0 == str) {
        return;
    }

    oled_set_pos(row, col);
    while(('\0' != *str) && (col < 122U)) {
        font = oled_get_font(*str++);
        for(i = 0; i < 6U; i++) {
            oled_write(OLED_DATA, font[i]);
        }
        col = (uint8_t)(col + 6U);
    }
}

//-------------------------------------------------------------------------------------------------------------------
// 函数简介     显示系统空闲状态
// 参数说明     void
// 返回参数     void
// 使用示例     bsp_oled_show_idle();
// 详细说明     上电完成、停止采样、执行 oled 命令时显示，
//              用来告诉操作者"系统在线但没在采样"。
//-------------------------------------------------------------------------------------------------------------------
void bsp_oled_show_idle(void)
{
    bsp_oled_clear();
    bsp_oled_show_string(0, 0, "system idle");
}

/****************************End*****************************/
