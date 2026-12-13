/************************************************************
 * File     : sys_sample.c
 * Comment  : Sampling state machine, OLED display and TF sample storage.
 *
 * ------------------------------------------------------------------
 * 文件功能：第三、四、五、六问的主体——数据采集、超限判断、加密输出、
 *           TF 卡落盘、OLED 实时显示、按键控制。
 *
 * 一次采样（sample_make_one_record）按顺序做这些事：
 *   1) 读 RTC 取当前时间；
 *   2) 读 ADC（PC0）得到原始电压，再乘变比 ratio 得到工程值 Ch0；
 *   3) 和阈值 limit 比较，超限则点亮 LED2；
 *   4) 按模式输出：
 *        普通模式：串口打印 "Time: ... Ch0: ... V"，写 0:/sample/；
 *        加密模式：串口打印 16 字节十六进制串，写 0:/hideData/；
 *      两种模式下只要超限，都额外写 0:/overLimit/；
 *   5) 刷新 OLED（第一行时分秒，第二行工程值）。
 *
 * 时间驱动：
 *   主循环每次都会调用 sys_sample_task()，函数内部用 systick_get_ms()
 *   判断"距上次采样是否已到 period_s 秒"，到点才真正采一次，
 *   没到点立刻返回，所以不会阻塞串口和按键。
 *
 * 文件轮转：
 *   采样文件每写满 10 行就自动新建一个文件，文件名带时间戳
 *   （sampleDataYYYYMMDDhhmmss.txt），避免单个文件无限增长。
 *
 * 三个存储目录：
 *   0:/sample/     普通采样数据
 *   0:/overLimit/  超阈值数据（加密模式下也会写，方便赛后查超限）
 *   0:/hideData/   加密模式下的数据（带明文电压，便于对照解密）
 * ------------------------------------------------------------------
 ************************************************************/

#include "sys_sample.h"
#include "sys_audit.h"
#include "sys_param.h"
#include "sys_rtc.h"
#include "bsp_adc.h"
#include "bsp_key.h"
#include "bsp_oled.h"
#include "bsp_tfcard.h"
#include "bsp_uart.h"
#include "LED.h"
#include "ff.h"
#include "systick.h"
#include <stdio.h>
#include <string.h>
#include <stdarg.h>

#define SAMPLE_LED_BLINK_MS       500UL     /* LED1 电平翻转间隔：500ms 翻转一次，亮灭一个完整周期约 1s */
#define SAMPLE_FILE_MAX_LINES     10U       /* 单个数据文件最多 10 行，第 11 行起换新文件 */
#define SAMPLE_PATH_DIR           "0:/sample"      /* 普通采样数据目录 */
#define SAMPLE_OVERLIMIT_PATH_DIR  "0:/overLimit"  /* 超阈值数据目录 */
#define SAMPLE_HIDEDATA_PATH_DIR   "0:/hideData"   /* 加密数据目录 */

/* 采样模块的全部运行状态集中在一个结构体里，
 * 方便 memset 清零，也方便一眼看清有哪些状态。 */
typedef struct {
    uint8_t running;              /* 1-正在采样 0-已停止 */
    uint8_t period_s;             /* 当前采样周期（秒） */
    uint8_t hide_enabled;         /* 1-加密输出模式 0-普通模式 */
    uint8_t file_ready;           /* 1-TF 卡已挂载、目录已建好 */
    uint8_t file_open;            /* 1-普通采样文件已打开 */
    uint8_t file_line_count;      /* 当前普通采样文件已写行数 */
    uint8_t over_file_open;       /* 1-超限文件已打开 */
    uint8_t over_file_line_count; /* 当前超限文件已写行数 */
    uint8_t hide_file_open;       /* 1-加密文件已打开 */
    uint8_t hide_file_line_count; /* 当前加密文件已写行数 */
    uint32_t last_sample_ms;      /* 上次采样时刻（ms） */
    uint32_t last_led_ms;         /* 上次 LED1 翻转时刻（ms） */
    float last_adc_voltage;       /* 最近一次 ADC 引脚电压（V） */
    float last_channel_voltage;   /* 最近一次工程值（V）= ADC 电压 * ratio */
    FATFS fs;                     /* 采样模块私有的 FatFs 工作区 */
    FIL file;                     /* 普通采样文件对象 */
    FIL over_file;                /* 超限数据文件对象 */
    FIL hide_file;                /* 加密数据文件对象 */
} sample_ctx_t;

static sample_ctx_t g_sample;

/*-------------------------------------------------------------------------------------------------------------------
 * 函数简介     串口格式化打印（内部使用）
 * 参数说明     fmt             printf 风格格式串
 * 参数说明     ...             可变参数
 * 返回参数     void
 * 使用示例     sample_printf("sample period = %us\r\n", period);
 * 详细说明     格式化到 160 字节栈缓冲后整串发出，避免多条输出交错。
 *-----------------------------------------------------------------------------------------------------------------*/
static void sample_printf(const char *fmt, ...)
{
    char buffer[160];
    va_list args;

    va_start(args, fmt);
    (void)vsnprintf(buffer, sizeof(buffer), fmt, args);
    va_end(args);
    bsp_uart_write_string(buffer);
}

/*-------------------------------------------------------------------------------------------------------------------
 * 函数简介     把时间格式化成紧凑串（用于文件名）
 * 参数说明     datetime        时间
 * 参数说明     buff            输出缓冲
 * 参数说明     len             缓冲长度
 * 返回参数     void
 * 使用示例     sample_format_time_compact(&dt, text, sizeof(text));  -> "20250101120030"
 * 详细说明     文件名里不能有冒号和空格，所以用 YYYYMMDDhhmmss 连续数字。
 *-----------------------------------------------------------------------------------------------------------------*/
static void sample_format_time_compact(const sys_datetime_t *datetime, char *buff, uint16_t len)
{
    if((0 == datetime) || (0 == buff) || (0U == len)) {
        return;
    }

    (void)snprintf(buff, len, "%04u%02u%02u%02u%02u%02u",
                   datetime->year, datetime->month, datetime->day,
                   datetime->hour, datetime->minute, datetime->second);
}

/*-------------------------------------------------------------------------------------------------------------------
 * 函数简介     把时间格式化成时分秒（用于 OLED）
 * 参数说明     datetime        时间
 * 参数说明     buff            输出缓冲
 * 参数说明     len             缓冲长度
 * 返回参数     void
 * 使用示例     sample_format_time_hms(&dt, text, sizeof(text));  -> "12:00:30"
 * 详细说明     OLED 一行只有 21 个字符位，显示时分秒最直观。
 *-----------------------------------------------------------------------------------------------------------------*/
static void sample_format_time_hms(const sys_datetime_t *datetime, char *buff, uint16_t len)
{
    if((0 == datetime) || (0 == buff) || (0U == len)) {
        return;
    }

    (void)snprintf(buff, len, "%02u:%02u:%02u",
                   datetime->hour, datetime->minute, datetime->second);
}

/*-------------------------------------------------------------------------------------------------------------------
 * 函数简介     判断闰年
 * 参数说明     year            年份
 * 返回参数     1-闰年 0-平年
 * 使用示例     if(sample_is_leap_year(2024)) { ... }
 * 详细说明     能被 400 整除是闰年；能被 100 整除但不是 400 的倍数不是闰年；
 *              能被 4 整除是闰年。加密时间戳换算要用到。
 *-----------------------------------------------------------------------------------------------------------------*/
static uint8_t sample_is_leap_year(uint16_t year)
{
    if(0U == (year % 400U)) {
        return 1;
    }
    if(0U == (year % 100U)) {
        return 0;
    }
    return (0U == (year % 4U)) ? 1U : 0U;
}

/*-------------------------------------------------------------------------------------------------------------------
 * 函数简介     取某年某月的天数
 * 参数说明     year            年份
 * 参数说明     month           月份 1~12
 * 返回参数     天数，月份非法返回 0
 * 使用示例     days = sample_days_in_month(2025, 2);
 * 详细说明     2 月按闰年返回 29 或 28，其余查表。
 *-----------------------------------------------------------------------------------------------------------------*/
static uint8_t sample_days_in_month(uint16_t year, uint8_t month)
{
    static const uint8_t days[] = {31,28,31,30,31,30,31,31,30,31,30,31};

    if((month < 1U) || (month > 12U)) {
        return 0;
    }
    if((2U == month) && sample_is_leap_year(year)) {
        return 29;
    }
    return days[month - 1U];
}

/*-------------------------------------------------------------------------------------------------------------------
 * 函数简介     把日期时间换算成 Unix 时间戳（北京时间口径）
 * 参数说明     datetime        时间
 * 返回参数     秒数（已减 8 小时，即 UTC 时间）
 * 使用示例     unix = sample_datetime_to_unix(&dt);
 * 详细说明     加密格式要求"Unix 时间戳 = 北京时间减 8 小时"：
 *               1) 从 1970 年逐年累加天数（闰年 366）；
 *               2) 累加当年已过月份的天数；
 *               3) 加上当月已过天数、时分秒；
 *               4) 最后减去 8*3600 秒得到 UTC。
 *              减完可能为负（1970 年初），这里直接夹到 0 防止下溢。
 *-----------------------------------------------------------------------------------------------------------------*/
static uint32_t sample_datetime_to_unix(const sys_datetime_t *datetime)
{
    uint32_t days = 0;
    uint32_t seconds;
    uint16_t year;
    uint8_t month;

    if(0 == datetime) {
        return 0;
    }

    for(year = 1970U; year < datetime->year; year++) {
        days += sample_is_leap_year(year) ? 366UL : 365UL;
    }
    for(month = 1U; month < datetime->month; month++) {
        days += sample_days_in_month(datetime->year, month);
    }
    days += (uint32_t)(datetime->day - 1U);

    seconds = days * 86400UL;
    seconds += (uint32_t)datetime->hour * 3600UL;
    seconds += (uint32_t)datetime->minute * 60UL;
    seconds += datetime->second;

    return (seconds >= (8UL * 3600UL)) ? (seconds - (8UL * 3600UL)) : 0UL;
}

/*-------------------------------------------------------------------------------------------------------------------
 * 函数简介     生成加密数据串（十六进制）
 * 参数说明     datetime        采样时间
 * 参数说明     voltage         工程值电压（V）
 * 参数说明     buff            输出缓冲
 * 参数说明     len             缓冲长度
 * 返回参数     void
 * 使用示例     sample_format_hide_hex(&dt, 25.30f, text, sizeof(text));
 * 详细说明     格式固定 16 个十六进制字符（8 字节）：
 *               UnixTime(4B) + 电压整数部分(2B) + 电压小数部分(2B)
 *               例：6774871E 0019 4CCC
 *               电压按 0.01V 精度先转成整数（voltage*100 四舍五入），
 *               整数部分直接取，小数部分再放大到 0~65535 表示（/100*65536）。
 *               这样 2 个字节就能存下两位小数，且不掉精度。
 *-----------------------------------------------------------------------------------------------------------------*/
static void sample_format_hide_hex(const sys_datetime_t *datetime, float voltage, char *buff, uint16_t len)
{
    uint32_t unix_time;
    uint32_t voltage_x100;
    uint16_t integer_part;
    uint16_t fraction_part;
    uint32_t fraction_scaled;

    if((0 == buff) || (0U == len)) {
        return;
    }

    if(voltage < 0.0f) {
        voltage = 0.0f;                       /* 负电压夹到 0，避免强转出错 */
    }
    voltage_x100 = (uint32_t)(voltage * 100.0f + 0.5f);   /* 转成"百分之一伏"的整数 */
    if(voltage_x100 > 6553599UL) {
        voltage_x100 = 6553599UL;             /* 65535.99V 封顶，防止 uint16 溢出 */
    }

    integer_part = (uint16_t)(voltage_x100 / 100UL);              /* 整数伏 */
    fraction_part = (uint16_t)(voltage_x100 % 100UL);             /* 小数两位 */
    fraction_scaled = (((uint32_t)fraction_part * 65536UL) + 50UL) / 100UL;  /* 放大到 16 位 */

    unix_time = sample_datetime_to_unix(datetime);
    (void)snprintf(buff, len, "%08lX%04X%04X",
                   (unsigned long)unix_time, integer_part, (uint16_t)fraction_scaled);
}

/*-------------------------------------------------------------------------------------------------------------------
 * 函数简介     TF 卡挂载 + 建目录（懒加载）
 * 参数说明     void
 * 返回参数     1-可用 0-不可用
 * 使用示例     if(sample_storage_mount()) { ... }
 * 详细说明     只在第一次写文件时调用：
 *               没插卡 -> 直接失败返回，不阻塞主流程；
 *               插卡 -> 初始化 SDIO -> f_mount 挂载 -> 建 sample/overLimit/hideData
 *               三个目录（已存在不算错）。
 *             挂载成功后 file_ready 置 1，后续不再重复挂载。
 *-----------------------------------------------------------------------------------------------------------------*/
static uint8_t sample_storage_mount(void)
{
    FRESULT res;

    if(g_sample.file_ready) {
        return 1;
    }
    if((0 == bsp_tfcard_is_inserted()) || (0 == bsp_tfcard_init())) {
        return 0;
    }

    res = f_mount(0, &g_sample.fs);
    if(FR_OK != res) {
        return 0;
    }
    res = f_mkdir(SAMPLE_PATH_DIR);
    if((FR_OK != res) && (FR_EXIST != res)) {
        return 0;
    }
    res = f_mkdir(SAMPLE_OVERLIMIT_PATH_DIR);
    if((FR_OK != res) && (FR_EXIST != res)) {
        return 0;
    }
    res = f_mkdir(SAMPLE_HIDEDATA_PATH_DIR);
    if((FR_OK != res) && (FR_EXIST != res)) {
        return 0;
    }

    g_sample.file_ready = 1;
    return 1;
}

/*-------------------------------------------------------------------------------------------------------------------
 * 函数简介     新建普通采样文件
 * 参数说明     datetime        当前时间（用于文件名）
 * 返回参数     1-成功 0-失败
 * 使用示例     sample_storage_open_new_file(&dt);
 * 详细说明     文件名 0:/sample/sampleDataYYYYMMDDhhmmss.txt；
 *              打开方式 FA_CREATE_ALWAYS：同名文件直接覆盖（同一秒内重复创建才会出现）。
 *              如果旧文件还开着，先 f_close 再开新文件，避免句柄泄漏。
 *-----------------------------------------------------------------------------------------------------------------*/
static uint8_t sample_storage_open_new_file(const sys_datetime_t *datetime)
{
    char time_text[20];
    char path[64];
    FRESULT res;

    if(0 == sample_storage_mount()) {
        return 0;
    }
    if(g_sample.file_open) {
        (void)f_close(&g_sample.file);
        g_sample.file_open = 0;
    }

    sample_format_time_compact(datetime, time_text, sizeof(time_text));
    (void)snprintf(path, sizeof(path), SAMPLE_PATH_DIR "/sampleData%s.txt", time_text);
    res = f_open(&g_sample.file, path, FA_WRITE | FA_CREATE_ALWAYS);
    if(FR_OK != res) {
        return 0;
    }

    g_sample.file_open = 1;
    g_sample.file_line_count = 0;
    return 1;
}

/*-------------------------------------------------------------------------------------------------------------------
 * 函数简介     新建超限数据文件
 * 参数说明     datetime        当前时间
 * 返回参数     1-成功 0-失败
 * 使用示例     sample_overlimit_storage_open_new_file(&dt);
 * 详细说明     文件名 0:/overLimit/overLimitYYYYMMDDhhmmss.txt，逻辑同上。
 *-----------------------------------------------------------------------------------------------------------------*/
static uint8_t sample_overlimit_storage_open_new_file(const sys_datetime_t *datetime)
{
    char time_text[20];
    char path[72];
    FRESULT res;

    if(0 == sample_storage_mount()) {
        return 0;
    }
    if(g_sample.over_file_open) {
        (void)f_close(&g_sample.over_file);
        g_sample.over_file_open = 0;
    }

    sample_format_time_compact(datetime, time_text, sizeof(time_text));
    (void)snprintf(path, sizeof(path), SAMPLE_OVERLIMIT_PATH_DIR "/overLimit%s.txt", time_text);
    res = f_open(&g_sample.over_file, path, FA_WRITE | FA_CREATE_ALWAYS);
    if(FR_OK != res) {
        return 0;
    }

    g_sample.over_file_open = 1;
    g_sample.over_file_line_count = 0;
    return 1;
}

/*-------------------------------------------------------------------------------------------------------------------
 * 函数简介     新建加密数据文件
 * 参数说明     datetime        当前时间
 * 返回参数     1-成功 0-失败
 * 使用示例     sample_hidedata_storage_open_new_file(&dt);
 * 详细说明     文件名 0:/hideData/hideDataYYYYMMDDhhmmss.txt，逻辑同上。
 *-----------------------------------------------------------------------------------------------------------------*/
static uint8_t sample_hidedata_storage_open_new_file(const sys_datetime_t *datetime)
{
    char time_text[20];
    char path[72];
    FRESULT res;

    if(0 == sample_storage_mount()) {
        return 0;
    }
    if(g_sample.hide_file_open) {
        (void)f_close(&g_sample.hide_file);
        g_sample.hide_file_open = 0;
    }

    sample_format_time_compact(datetime, time_text, sizeof(time_text));
    (void)snprintf(path, sizeof(path), SAMPLE_HIDEDATA_PATH_DIR "/hideData%s.txt", time_text);
    res = f_open(&g_sample.hide_file, path, FA_WRITE | FA_CREATE_ALWAYS);
    if(FR_OK != res) {
        return 0;
    }

    g_sample.hide_file_open = 1;
    g_sample.hide_file_line_count = 0;
    return 1;
}

/*-------------------------------------------------------------------------------------------------------------------
 * 函数简介     追加一行普通采样数据
 * 参数说明     datetime        采样时间
 * 参数说明     voltage         工程值电压
 * 返回参数     void
 * 使用示例     sample_storage_append(&dt, 25.30f);
 * 详细说明     行格式：2025-01-01 12:00:30,Ch0=25.30V,Ratio=10.00
 *              每写满 10 行自动换新文件；每次写完 f_sync()，
 *              保证拔卡/掉电时已写的数据真的落盘（FatFs 有缓存）。
 *-----------------------------------------------------------------------------------------------------------------*/
static void sample_storage_append(const sys_datetime_t *datetime, float voltage)
{
    char time_text[32];
    char line[96];
    UINT written;

    /* 没开文件或已写满 10 行：先新建文件 */
    if((0 == g_sample.file_open) || (g_sample.file_line_count >= SAMPLE_FILE_MAX_LINES)) {
        if(0 == sample_storage_open_new_file(datetime)) {
            return;
        }
    }

    sys_rtc_format_datetime(datetime, time_text, sizeof(time_text));
    (void)snprintf(line, sizeof(line), "%s,Ch0=%.2fV,Ratio=%.2f\r\n",
                   time_text, voltage, sys_param_get()->ratio);
    if(FR_OK == f_write(&g_sample.file, line, strlen(line), &written)) {
        (void)f_sync(&g_sample.file);      /* 立即同步到卡，防掉电丢数据 */
        g_sample.file_line_count++;
    }
}

/*-------------------------------------------------------------------------------------------------------------------
 * 函数简介     追加一行超限数据
 * 参数说明     datetime        采样时间
 * 参数说明     voltage         工程值电压
 * 返回参数     void
 * 使用示例     sample_overlimit_storage_append(&dt, 31.20f);
 * 详细说明     行格式：2025-01-01 12:00:30,Ch0=31.20V,Limit=30.00,Ratio=10.00,OverLimit
 *              比普通行多了 Limit 和 OverLimit 标记，方便赛后单独统计超限时刻。
 *-----------------------------------------------------------------------------------------------------------------*/
static void sample_overlimit_storage_append(const sys_datetime_t *datetime, float voltage)
{
    char time_text[32];
    char line[128];
    UINT written;

    if((0 == g_sample.over_file_open) || (g_sample.over_file_line_count >= SAMPLE_FILE_MAX_LINES)) {
        if(0 == sample_overlimit_storage_open_new_file(datetime)) {
            return;
        }
    }

    sys_rtc_format_datetime(datetime, time_text, sizeof(time_text));
    (void)snprintf(line, sizeof(line), "%s,Ch0=%.2fV,Limit=%.2f,Ratio=%.2f,OverLimit\r\n",
                   time_text, voltage, sys_param_get()->limit, sys_param_get()->ratio);
    if(FR_OK == f_write(&g_sample.over_file, line, strlen(line), &written)) {
        (void)f_sync(&g_sample.over_file);
        g_sample.over_file_line_count++;
    }
}

/*-------------------------------------------------------------------------------------------------------------------
 * 函数简介     追加一行加密数据
 * 参数说明     datetime        采样时间
 * 参数说明     voltage         工程值电压
 * 参数说明     hide_text       16 位十六进制加密串
 * 参数说明     over_limit      1-同时超限
 * 返回参数     void
 * 使用示例     sample_hidedata_storage_append(&dt, 31.20f, "6774871E001F3333", 1);
 * 详细说明     行格式：2025-01-01 12:00:30,Ch0=31.20V,Hide=6774871E001F3333*
 *              超限时在密文末尾加 '*'，既保留加密格式又能看出哪几行超限。
 *-----------------------------------------------------------------------------------------------------------------*/
static void sample_hidedata_storage_append(const sys_datetime_t *datetime, float voltage, const char *hide_text, uint8_t over_limit)
{
    char time_text[32];
    char line[160];
    UINT written;

    if((0 == hide_text) || ('\0' == hide_text[0])) {
        return;
    }
    if((0 == g_sample.hide_file_open) || (g_sample.hide_file_line_count >= SAMPLE_FILE_MAX_LINES)) {
        if(0 == sample_hidedata_storage_open_new_file(datetime)) {
            return;
        }
    }

    sys_rtc_format_datetime(datetime, time_text, sizeof(time_text));
    (void)snprintf(line, sizeof(line), "%s,Ch0=%.2fV,Hide=%s%s\r\n",
                   time_text, voltage, hide_text, over_limit ? "*" : "");
    if(FR_OK == f_write(&g_sample.hide_file, line, strlen(line), &written)) {
        (void)f_sync(&g_sample.hide_file);
        g_sample.hide_file_line_count++;
    }
}

/*-------------------------------------------------------------------------------------------------------------------
 * 函数简介     在 OLED 上显示时间与电压
 * 参数说明     datetime        当前时间
 * 参数说明     voltage         工程值电压
 * 返回参数     void
 * 使用示例     sample_oled_show(&dt, 25.30f);
 * 详细说明     第一行显示 hh:mm:ss，第二行显示 "xx.xx V"。
 *              每帧先清屏再写，避免旧字符残留。
 *-----------------------------------------------------------------------------------------------------------------*/
static void sample_oled_show(const sys_datetime_t *datetime, float voltage)
{
    char time_text[16];
    char voltage_text[20];

    sample_format_time_hms(datetime, time_text, sizeof(time_text));
    (void)snprintf(voltage_text, sizeof(voltage_text), "%.2f V", voltage);
    bsp_oled_clear();
    bsp_oled_show_string(0, 0, time_text);
    bsp_oled_show_string(1, 0, voltage_text);
}

/*-------------------------------------------------------------------------------------------------------------------
 * 函数简介     采集一个点并完成全部输出
 * 参数说明     void
 * 返回参数     void
 * 使用示例     由 sys_sample_task() 在到点时调用
 * 详细说明     这是整个采样功能的核心，顺序如下：
 *               1) 读 RTC、读 ADC、乘变比得到工程值 Ch0；
 *               2) Ch0 > limit 判超限，点亮/熄灭 LED2；
 *               3) 加密模式：串口发十六进制串（超限加 *），写 hideData；
 *                  普通模式：串口发 "Time: ... Ch0: ... V"，写 sample；
 *               4) 只要超限，再追加一行到 overLimit；
 *               5) 刷新 OLED。
 *              每个分支都同时写一条审计日志（SAMPLE 类）。
 *-----------------------------------------------------------------------------------------------------------------*/
static void sample_make_one_record(void)
{
    sys_datetime_t datetime;
    char time_text[32];
    char hide_text[24];
    float adc_voltage;
    float channel_voltage;
    uint8_t over_limit;

    sys_rtc_get_datetime(&datetime);
    sys_rtc_format_datetime(&datetime, time_text, sizeof(time_text));

    adc_voltage = bsp_adc_read_voltage();               /* ADC 引脚电压，0~3.3V */
    channel_voltage = adc_voltage * sys_param_get()->ratio;  /* 乘变比得到工程值 */
    g_sample.last_adc_voltage = adc_voltage;
    g_sample.last_channel_voltage = channel_voltage;

    over_limit = (channel_voltage > sys_param_get()->limit) ? 1U : 0U;
    if(over_limit) {
        LED2_ON();                                      /* 超限点亮报警灯 */
    } else {
        LED2_OFF();
    }

    if(g_sample.hide_enabled) {
        /* 加密模式：只输出密文，普通 sample 文件不写 */
        sample_format_hide_hex(&datetime, channel_voltage, hide_text, sizeof(hide_text));
        if(over_limit) {
            sample_printf("%s*\r\n", hide_text);
            sys_audit_log_event("SAMPLE", "%s* Ch0=%.2f limit=%.2f", hide_text, channel_voltage, sys_param_get()->limit);
        } else {
            sample_printf("%s\r\n", hide_text);
            sys_audit_log_event("SAMPLE", "%s Ch0=%.2f", hide_text, channel_voltage);
        }
        sample_hidedata_storage_append(&datetime, channel_voltage, hide_text, over_limit);
    } else {
        /* 普通模式：明文打印 + 写 sample 目录 */
        if(over_limit) {
            sample_printf("Time: %s  Ch0: %.2f V  OverLimit limit: %.2f\r\n",
                          time_text, channel_voltage, sys_param_get()->limit);
            sys_audit_log_event("SAMPLE", "Time=%s Ch0=%.2f V OverLimit limit=%.2f",
                                time_text, channel_voltage, sys_param_get()->limit);
        } else {
            sample_printf("Time: %s  Ch0: %.2f V\r\n", time_text, channel_voltage);
            sys_audit_log_event("SAMPLE", "Time=%s Ch0=%.2f V", time_text, channel_voltage);
        }
        sample_storage_append(&datetime, channel_voltage);
    }

    /* 超限数据：两种模式下都要单独记一份 */
    if(over_limit) {
        sample_overlimit_storage_append(&datetime, channel_voltage);
    }
    sample_oled_show(&datetime, channel_voltage);
}

/*-------------------------------------------------------------------------------------------------------------------
 * 函数简介     处理按键事件
 * 参数说明     event           bsp_key 给出的按键事件
 * 返回参数     void
 * 使用示例     sample_handle_key_event(event);
 * 详细说明     KEY1：启停采样（运行中按下则停，停止时按下则启）
 *              KEY2：周期改 5 秒并保存
 *              KEY3：周期改 10 秒并保存
 *              KEY4：周期改 15 秒并保存
 *              每次操作都写审计日志（KEY 类），方便赛后核对操作过程。
 *-----------------------------------------------------------------------------------------------------------------*/
static void sample_handle_key_event(bsp_key_event_t event)
{
    switch(event) {
    case BSP_KEY_EVENT_KEY1:
        if(g_sample.running) {
            sys_sample_stop();
            bsp_uart_write_string("KEY1 stop sample\r\n");
            sys_audit_log_event("KEY", "KEY1 stop sample");
        } else {
            sys_sample_start();
            bsp_uart_write_string("KEY1 start sample\r\n");
            sys_audit_log_event("KEY", "KEY1 start sample");
        }
        break;

    case BSP_KEY_EVENT_KEY2:
        (void)sys_sample_set_period(5U);
        break;

    case BSP_KEY_EVENT_KEY3:
        (void)sys_sample_set_period(10U);
        break;

    case BSP_KEY_EVENT_KEY4:
        (void)sys_sample_set_period(15U);
        break;

    case BSP_KEY_EVENT_NONE:
    default:
        break;
    }
}

//-------------------------------------------------------------------------------------------------------------------
// 函数简介     采样模块初始化
// 参数说明     void
// 返回参数     void
// 使用示例     sys_sample_init();
// 详细说明     上电时由 sys_app_init() 调用：清空全部状态、从参数里取周期、
//              把两个时间戳置为当前时刻（避免上电立刻误采一次）、熄灭两个 LED。
//              注意这里不做 TF 卡初始化，插卡/挂载推迟到第一次写文件时。
//-------------------------------------------------------------------------------------------------------------------
void sys_sample_init(void)
{
    memset(&g_sample, 0, sizeof(g_sample));
    g_sample.period_s = sys_param_get()->sample_period_s;
    g_sample.last_sample_ms = systick_get_ms();
    g_sample.last_led_ms = systick_get_ms();
    LED1_OFF();
    LED2_OFF();
}

//-------------------------------------------------------------------------------------------------------------------
// 函数简介     采样任务，需要在主循环中高频调用
// 参数说明     void
// 返回参数     void
// 使用示例     while(1) { sys_sample_task(); }
// 详细说明     这个函数是"软件定时器 + 状态机"：
//               1) 先扫按键（即使没在采样，按键也要能响应）；
//               2) 没在采样就直接返回；
//               3) LED1 每 500ms 翻转一次电平（亮灭周期约 1s，表示正在采样）；
//               4) 距上次采样 >= period_s 秒时采一个点，并更新上次采样时刻。
//              全部用 (now - last) >= 间隔 的写法，天然处理毫秒计数回绕。
//-------------------------------------------------------------------------------------------------------------------
void sys_sample_task(void)
{
    uint32_t now_ms;
    bsp_key_event_t event;

    event = bsp_key_get_event();
    sample_handle_key_event(event);

    if(0 == g_sample.running) {
        return;                                  /* 未启动采样：只扫按键 */
    }

    now_ms = systick_get_ms();
    if((uint32_t)(now_ms - g_sample.last_led_ms) >= SAMPLE_LED_BLINK_MS) {
        /* 翻转 PA4 电平：读取当前输出状态后取反 */
        gpio_bit_write(GPIOA, GPIO_PIN_4, (FlagStatus)(1U - gpio_output_bit_get(GPIOA, GPIO_PIN_4)));
        g_sample.last_led_ms = now_ms;
    }

    if((uint32_t)(now_ms - g_sample.last_sample_ms) >= ((uint32_t)g_sample.period_s * 1000UL)) {
        sample_make_one_record();
        g_sample.last_sample_ms = now_ms;
    }
}

//-------------------------------------------------------------------------------------------------------------------
// 函数简介     启动采样
// 参数说明     void
// 返回参数     void
// 使用示例     sys_sample_start();
// 详细说明     对应串口命令 start 或 KEY1。
//              last_sample_ms 故意回退一个周期，这样启动后立刻采第一个点，
//              不用空等 period_s 秒，验收时现象更直观。
//-------------------------------------------------------------------------------------------------------------------
void sys_sample_start(void)
{
    g_sample.running = 1;
    g_sample.last_sample_ms = systick_get_ms() - ((uint32_t)g_sample.period_s * 1000UL);
    g_sample.last_led_ms = systick_get_ms();
    LED1_ON();
    sample_printf("sample start\r\nperiod: %us\r\n", g_sample.period_s);
    sys_audit_log_event("RESULT", "sample start period=%us", g_sample.period_s);
}

//-------------------------------------------------------------------------------------------------------------------
// 函数简介     停止采样
// 参数说明     void
// 返回参数     void
// 使用示例     sys_sample_stop();
// 详细说明     对应串口命令 stop 或 KEY1。停止时要：
//               1) 清运行标志、灭 LED1/LED2；
//               2) 关闭三个可能打开的文件（重要：不关文件会丢最后几行缓存）；
//               3) OLED 恢复 system idle；
//               4) 串口提示 + 写审计。
//-------------------------------------------------------------------------------------------------------------------
void sys_sample_stop(void)
{
    g_sample.running = 0;
    LED1_OFF();
    LED2_OFF();
    if(g_sample.file_open) {
        (void)f_close(&g_sample.file);
        g_sample.file_open = 0;
    }
    if(g_sample.over_file_open) {
        (void)f_close(&g_sample.over_file);
        g_sample.over_file_open = 0;
    }
    if(g_sample.hide_file_open) {
        (void)f_close(&g_sample.hide_file);
        g_sample.hide_file_open = 0;
    }
    bsp_oled_show_idle();
    bsp_uart_write_string("sample stop\r\n");
    sys_audit_log_event("RESULT", "sample stop");
}

//-------------------------------------------------------------------------------------------------------------------
// Function      Set encrypted sampling output mode.
// Parameter     enable          1-enable hide mode, 0-disable hide mode.
// Return        void
// Example       sys_sample_set_hide_mode(1);
// 中文说明     对应串口命令 hide / unhide。
//              enable=1：打开加密输出，串口改发十六进制密文，数据写 hideData；
//                        同时关闭普通 sample 文件（不再写明文文件）。
//              enable=0：恢复明文输出，关闭 hideData 文件。
//              无论开还是关，overLimit 目录始终按明文记录，保证超限可查。
//-------------------------------------------------------------------------------------------------------------------
void sys_sample_set_hide_mode(uint8_t enable)
{
    if(enable) {
        g_sample.hide_enabled = 1;
        if(g_sample.file_open) {
            (void)f_close(&g_sample.file);
            g_sample.file_open = 0;
        }
        bsp_uart_write_string("hide mode\r\n");
        sys_audit_log_event("MODE", "hide mode");
    } else {
        g_sample.hide_enabled = 0;
        if(g_sample.hide_file_open) {
            (void)f_close(&g_sample.hide_file);
            g_sample.hide_file_open = 0;
        }
        bsp_uart_write_string("unhide mode\r\n");
        sys_audit_log_event("MODE", "unhide mode");
    }
}

//-------------------------------------------------------------------------------------------------------------------
// 函数简介     设置采样周期并持久化
// 参数说明     period_s        只支持 5/10/15 秒
// 返回参数     1-成功 0-失败
// 使用示例     sys_sample_set_period(10);
// 详细说明     先让参数层校验并改 RAM，再把周期存进 SPI Flash（掉电保持），
//              最后更新采样模块自己的 period_s 并提示。
//              对应 KEY2/KEY3/KEY4 三个按键。
//-------------------------------------------------------------------------------------------------------------------
uint8_t sys_sample_set_period(uint8_t period_s)
{
    if(0 == sys_param_set_sample_period(period_s)) {
        return 0;
    }
    g_sample.period_s = period_s;
    (void)sys_param_save();
    sample_printf("sample period = %us\r\n", g_sample.period_s);
    sys_audit_log_event("KEY", "sample period = %us", g_sample.period_s);
    return 1;
}

//-------------------------------------------------------------------------------------------------------------------
// 函数简介     获取采样状态
// 参数说明     status          输出状态
// 返回参数     void
// 使用示例     sys_sample_get_status(&status);
// 详细说明     把最近一次 ADC 电压、工程值、当前周期和运行标志一次性拷出，
//              供上层查询（当前工程未直接调用，留作扩展接口）。
//-------------------------------------------------------------------------------------------------------------------
void sys_sample_get_status(sys_sample_status_t *status)
{
    if(0 == status) {
        return;
    }
    status->adc_voltage = g_sample.last_adc_voltage;
    status->channel_voltage = g_sample.last_channel_voltage;
    status->period_s = g_sample.period_s;
    status->running = g_sample.running;
}

/****************************End*****************************/
