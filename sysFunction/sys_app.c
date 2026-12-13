/************************************************************
 * 文件: sys_app.c
 * 说明: CIMC 第一、第二问业务逻辑层
 *
 * ------------------------------------------------------------------
 * 这个文件是整个固件的"总调度台"，做三件事：
 *   1) 上电初始化：把串口、Flash、参数、各外设、业务模块依次拉起来；
 *   2) 命令解析：把串口收到的一行文本翻译成具体动作；
 *   3) 状态机：ratio / limit / RTC Config 这类"两段式"命令，
 *      第一行只是切换状态并提示输入，第二行才当作数值消费掉。
 *
 * 分层位置（自上而下单向调用）：
 *   User/main.c
 *     -> Function/Function.c
 *       -> sys_app_init()  上电初始化一次
 *       -> sys_app_task()  主循环里反复调用（非阻塞）
 *         -> sys_sample.c   采样/OLED/TF 存储
 *         -> sys_param.c    参数与 Flash 持久化
 *         -> sys_rtc.c      时间
 *         -> sys_audit.c    审计日志
 *         -> sys_config_ini.c 读 TF 卡 config.ini
 *         -> HardWare/*     具体外设驱动
 *
 * 主循环非阻塞设计：
 *   sys_app_task() 每轮先跑采样任务（内部按时间判断是否到点），
 *   再用 bsp_uart_read_line_nonblock() 看一眼串口有没有整行数据，
 *   没有就立刻 return。这样串口等待不会拖慢采样、按键和 LED。
 * ------------------------------------------------------------------
 ************************************************************/

#include "sys_app.h"
#include "sys_rtc.h"
#include "sys_param.h"
#include "sys_config_ini.h"
#include "sys_sample.h"
#include "sys_audit.h"
#include "bsp_uart.h"
#include "bsp_spiflash.h"
#include "bsp_tfcard.h"
#include "bsp_oled.h"
#include "bsp_adc.h"
#include "bsp_key.h"
#include "LED.h"
#include "ff.h"
#include "systick.h"
#include <string.h>
#include <stdlib.h>
#include <stdio.h>
#include <stdarg.h>

/* 串口单行最大长度：一条命令（含配置值）不会超过 96 字节 */
#define SYS_APP_LINE_SIZE       96U

/* 启动追踪开关：置 1 后每个初始化步骤向串口打印一行，用于定位初始化进度。
 * 默认 0，只输出关键节点。 */
#ifndef SYS_APP_STARTUP_TRACE
#define SYS_APP_STARTUP_TRACE   0
#endif

#if SYS_APP_STARTUP_TRACE
#define SYS_APP_TRACE(str)      bsp_uart_write_string(str)
#else
#define SYS_APP_TRACE(str)      do { } while(0)
#endif

/* 串口命令状态机：
 *   WAIT_CMD          空闲，等待下一条命令
 *   WAIT_RTC_DATETIME 已收到 RTC Config，下一行当作日期时间
 *   WAIT_RATIO_VALUE  已收到 ratio，下一行当作变比数值
 *   WAIT_LIMIT_VALUE  已收到 limit，下一行当作阈值数值
 */
typedef enum {
    WAIT_CMD = 0,
    WAIT_RTC_DATETIME,
    WAIT_RATIO_VALUE,
    WAIT_LIMIT_VALUE
} sys_wait_state_t;

/* 当前状态机状态，上电默认空闲 */
static sys_wait_state_t g_wait_state = WAIT_CMD;

/* 自检时用的 FatFs 工作区（自检只读挂载，和采样模块的文件系统对象分开，
 * 避免互相干扰） */
static FATFS g_selftest_fs;

/*-------------------------------------------------------------------------------------------------------------------
 * 函数简介     串口格式化打印（内部使用）
 * 参数说明     fmt             printf 风格格式串
 * 参数说明     ...             可变参数
 * 返回参数     void
 * 使用示例     uart_printf("Ratio = %.2f\r\n", ratio);
 * 详细说明     内容先格式化到 160 字节栈缓冲，再整串发送，
 *              一条输出不会被其他打印打断。
 *-----------------------------------------------------------------------------------------------------------------*/
static void uart_printf(const char *fmt, ...)
{
    char buffer[160];
    va_list args;

    va_start(args, fmt);
    (void)vsnprintf(buffer, sizeof(buffer), fmt, args);
    va_end(args);
    bsp_uart_write_string(buffer);
}

/*-------------------------------------------------------------------------------------------------------------------
 * 函数简介     去掉一行字符串首尾的空格和制表符
 * 参数说明     line            待处理字符串（原地修改）
 * 返回参数     void
 * 使用示例     trim_line(line);
 * 详细说明     串口工具常在行尾多打空格，直接比较命令会失败，所以先清洗。
 *              去头用 memmove 整体前移，去尾直接写 '\0'。
 *-----------------------------------------------------------------------------------------------------------------*/
static void trim_line(char *line)
{
    char *start;
    char *end;
    uint16_t len;

    if(0 == line) {
        return;
    }

    /* 去头：跳过前导空格/制表符 */
    start = line;
    while((' ' == *start) || ('\t' == *start)) {
        start++;
    }
    if(start != line) {
        memmove(line, start, strlen(start) + 1U);
    }

    /* 去尾：从后往前把空格/制表符替换成结束符 */
    len = (uint16_t)strlen(line);
    while(len > 0U) {
        end = line + len - 1U;
        if((' ' != *end) && ('\t' != *end)) {
            break;
        }
        *end = '\0';
        len--;
    }
}

/*-------------------------------------------------------------------------------------------------------------------
 * 函数简介     去掉整行外侧成对的引号
 * 参数说明     line            待处理字符串（原地修改）
 * 返回参数     void
 * 使用示例     strip_wrapping_quotes(line);
 * 详细说明     部分串口助手会把命令自动包成 'stop'、"stop" 或 `stop`，
 *              此处剥离成对的单引号、双引号、反引号，并再次 trim。
 *-----------------------------------------------------------------------------------------------------------------*/
static void strip_wrapping_quotes(char *line)
{
    uint16_t len;
    char first;
    char last;

    if(0 == line) {
        return;
    }

    len = (uint16_t)strlen(line);
    if(len < 2U) {
        return;
    }

    first = line[0];
    last = line[len - 1U];
    if((('\'' == first) && ('\'' == last)) ||
       (('"' == first) && ('"' == last)) ||
       (('`' == first) && ('`' == last))) {
        memmove(line, line + 1, len - 2U);   /* 去掉首字符，整体左移 */
        line[len - 2U] = '\0';               /* 去掉尾字符 */
        trim_line(line);
    }
}

/*-------------------------------------------------------------------------------------------------------------------
 * 函数简介     解析浮点数，要求整串为合法数字
 * 参数说明     str             输入字符串
 * 参数说明     value           输出数值
 * 返回参数     1-合法数字 0-非法
 * 使用示例     if(parse_float_strict(line, &value)) { ... }
 * 详细说明     接受 [+-]数字[.数字] 格式，出现其他字符判为非法。
 *              用于校验串口输入的变比与阈值，字母、多小数点等输入返回 0。
 *              数字后允许跟空格。
 *-----------------------------------------------------------------------------------------------------------------*/
static uint8_t parse_float_strict(const char *str, float *value)
{
    uint8_t has_digit = 0;
    uint8_t has_dot = 0;
    const char *p;

    if((0 == str) || (0 == value)) {
        return 0;
    }

    /* 跳过前导空白 */
    while((' ' == *str) || ('\t' == *str)) {
        str++;
    }
    /* 允许正负号 */
    if(('-' == *str) || ('+' == *str)) {
        str++;
    }

    /* 逐字符校验：只能出现数字、最多一个小数点、结尾可以有空白 */
    p = str;
    while('\0' != *p) {
        if((*p >= '0') && (*p <= '9')) {
            has_digit = 1;
        } else if('.' == *p) {
            if(has_dot) {
                return 0;              /* 第二个小数点 -> 非法 */
            }
            has_dot = 1;
        } else if((' ' == *p) || ('\t' == *p)) {
            while((' ' == *p) || ('\t' == *p)) {
                p++;
            }
            return ('\0' == *p) ? has_digit : 0U;   /* 空白后必须直接结束 */
        } else {
            return 0;                  /* 字母等非法字符 */
        }
        p++;
    }

    if(0 == has_digit) {
        return 0;                      /* 只有符号或小数点，没有数字 */
    }

    *value = (float)atof(str);         /* 格式已校验，这里可以安全转换 */
    return 1;
}

/*-------------------------------------------------------------------------------------------------------------------
 * 函数简介     打印当前 RTC 时间
 * 参数说明     prefix          前缀字符串，例如 "Current Time: "
 * 返回参数     void
 * 使用示例     print_current_time("Current Time: ");
 * 详细说明     对应命令 RTC now，读一次 RTC 并按 yyyy-mm-dd hh:mm:ss 输出。
 *-----------------------------------------------------------------------------------------------------------------*/
static void print_current_time(const char *prefix)
{
    sys_datetime_t datetime;
    char time_text[32];

    sys_rtc_get_datetime(&datetime);
    sys_rtc_format_datetime(&datetime, time_text, sizeof(time_text));
    uart_printf("%s%s\r\n", prefix, time_text);
}

/*-------------------------------------------------------------------------------------------------------------------
 * 函数简介     系统自检（对应串口命令 test）
 * 参数说明     void
 * 返回参数     void
 * 使用示例     test 回车
 * 详细说明     依次检查三样东西，并把结果同时输出到串口和审计日志：
 *               1) 外部 SPI Flash：读 JEDEC ID，全 0 或全 F 视为异常
 *                  （GD25Q40E 正常读到 0xC84013）；
 *               2) TF 卡：查卡检测脚 + 初始化 + 挂载 + 读扇区总数，
 *                  顺便把 Flash ID 和卡容量一并打印；
 *               3) RTC：读当前时间打印出来。
 *              没插卡时只报 TF 卡 error，不影响其余检查。
 *-----------------------------------------------------------------------------------------------------------------*/
static void handle_selftest(void)
{
    uint32_t flash_id;
    uint32_t sectors;
    uint32_t kb;
    FRESULT mount_res;
    sys_datetime_t datetime;
    char time_text[32];
    uint8_t flash_ok;
    uint8_t tf_ok = 0;

    bsp_uart_write_string("=====system selftest=====\r\n\r\n");

    /* 第一步：SPI Flash ID 检查 */
    flash_id = bsp_spiflash_read_id();
    flash_ok = ((0x000000UL != flash_id) && (0xFFFFFFUL != flash_id)) ? 1U : 0U;
    if(flash_ok) {
        bsp_uart_write_string("flash............ok\r\n\r\n");
    } else {
        bsp_uart_write_string("flash............error\r\n\r\n");
    }

    /* 第二步：TF 卡检查（插入 -> 初始化 -> 挂载 -> 容量） */
    if(bsp_tfcard_is_inserted() && bsp_tfcard_init()) {
        mount_res = f_mount(0, &g_selftest_fs);
        if(FR_OK == mount_res) {
            sectors = bsp_tfcard_get_sector_count();
            kb = (sectors / 2U);       /* 每扇区 512 字节 = 0.5KB，所以 KB = 扇区数/2 */
            bsp_uart_write_string("TF card..........ok\r\n\r\n");
            uart_printf("flash ID: 0x%06lX\r\n\r\n", flash_id);
            uart_printf("TF card memory:  %lu KB\r\n\r\n", kb);
            tf_ok = 1;
        } else {
            bsp_uart_write_string("TF card..........error\r\n\r\n");
            uart_printf("flash ID: 0x%06lX\r\n\r\n", flash_id);
            bsp_uart_write_string("can not find TF card\r\n\r\n");
        }
    } else {
        bsp_uart_write_string("TF card..........error\r\n\r\n");
        uart_printf("flash ID: 0x%06lX\r\n\r\n", flash_id);
        bsp_uart_write_string("can not find TF card\r\n\r\n");
    }

    /* 第三步：RTC 当前时间 */
    sys_rtc_get_datetime(&datetime);
    sys_rtc_format_datetime(&datetime, time_text, sizeof(time_text));
    uart_printf("RTC:  %s\r\n\r\n", time_text);
    bsp_uart_write_string("=====system selftest=====\r\n");
    /* 自检结果写审计日志，方便赛后回看每次 test 的结论 */
    sys_audit_log_event("RESULT", "test flash=%s id=0x%06lX tf=%s rtc=%s",
                        flash_ok ? "ok" : "error",
                        (unsigned long)flash_id,
                        tf_ok ? "ok" : "error",
                        time_text);
}

/*-------------------------------------------------------------------------------------------------------------------
 * 函数简介     从 TF 卡读取 config.ini 并更新参数（对应命令 conf）
 * 参数说明     void
 * 返回参数     void
 * 使用示例     conf 回车
 * 详细说明     流程：先在当前参数副本上读取 config.ini 里的 [Ratio] Ch0 和
 *              [Limit] Ch0 -> 用 sys_param_set_ratio/limit 做范围校验 ->
 *              校验通过才写入 SPI Flash。
 *              读取结果先写入 new_param，全部校验通过后再更新全局参数。
 *-----------------------------------------------------------------------------------------------------------------*/
static void handle_conf(void)
{
    sys_param_t new_param;
    sys_config_result_t res;

    new_param = *sys_param_get();                 /* 以当前参数为基准 */
    res = sys_config_load_from_tf(&new_param);
    if(SYS_CONFIG_NO_FILE == res) {
        bsp_uart_write_string("Output===> config.ini file not found.\r\n");
        sys_audit_log_event("RESULT", "conf config.ini file not found");
        return;
    }
    if(SYS_CONFIG_OK != res) {
        bsp_uart_write_string("Output===> config read error\r\n");
        sys_audit_log_event("RESULT", "conf config read error");
        return;
    }
    /* 文件里的数值可能超出允许范围，必须再过一遍参数层校验 */
    if((0 == sys_param_set_ratio(new_param.ratio)) || (0 == sys_param_set_limit(new_param.limit))) {
        bsp_uart_write_string("Output===> config invalid\r\n");
        sys_audit_log_event("RESULT", "conf config invalid");
        return;
    }
    (void)sys_param_save();                       /* 校验通过，落到 Flash */

    uart_printf("Output===> Ratio = %.2f\r\n\r\n", sys_param_get()->ratio);
    uart_printf("          Limit = %.2f\r\n\r\n", sys_param_get()->limit);
    bsp_uart_write_string("          config read success\r\n");
    sys_audit_log_event("RESULT", "conf success ratio=%.2f limit=%.2f",
                        sys_param_get()->ratio, sys_param_get()->limit);
}

/*-------------------------------------------------------------------------------------------------------------------
 * 函数简介     处理 ratio 命令后面输入的变比数值
 * 参数说明     line            用户输入的一行
 * 返回参数     void
 * 使用示例     ratio 回车 -> 10 回车
 * 详细说明     先严格解析数字，再交给 sys_param_set_ratio 做 0~100 校验；
 *              两者都通过才算成功。无论成功失败都把状态机拉回 WAIT_CMD，
 *              避免状态卡死。注意这里只改 RAM，要掉电保存需再发 config save。
 *-----------------------------------------------------------------------------------------------------------------*/
static void handle_ratio_value(const char *line)
{
    float value;

    if((0 != parse_float_strict(line, &value)) && (0 != sys_param_set_ratio(value))) {
        bsp_uart_write_string("Output===> ratio modified success\r\n\r\n");
        sys_audit_log_event("RESULT", "ratio input=%s modified success ratio=%.2f", line, sys_param_get()->ratio);
    } else {
        bsp_uart_write_string("Output===> ratio invalid\r\n\r\n");
        sys_audit_log_event("RESULT", "ratio input=%s invalid ratio=%.2f", line, sys_param_get()->ratio);
    }
    uart_printf("          Ratio = %.2f\r\n", sys_param_get()->ratio);
    g_wait_state = WAIT_CMD;
}

/*-------------------------------------------------------------------------------------------------------------------
 * 函数简介     处理 limit 命令后面输入的阈值数值
 * 参数说明     line            用户输入的一行
 * 返回参数     void
 * 使用示例     limit 回车 -> 30 回车
 * 详细说明     和 ratio 同套路，只是范围是 0~200（评分流程会把 300 判为无效）。
 *-----------------------------------------------------------------------------------------------------------------*/
static void handle_limit_value(const char *line)
{
    float value;

    if((0 != parse_float_strict(line, &value)) && (0 != sys_param_set_limit(value))) {
        bsp_uart_write_string("Output===> limit modified success\r\n\r\n");
        sys_audit_log_event("RESULT", "limit input=%s modified success limit=%.2f", line, sys_param_get()->limit);
    } else {
        bsp_uart_write_string("Output===> limit invalid\r\n\r\n");
        sys_audit_log_event("RESULT", "limit input=%s invalid limit=%.2f", line, sys_param_get()->limit);
    }
    uart_printf("          limit = %.2f\r\n", sys_param_get()->limit);
    g_wait_state = WAIT_CMD;
}

/*-------------------------------------------------------------------------------------------------------------------
 * 函数简介     处理 RTC Config 后面输入的日期时间
 * 参数说明     line            用户输入的一行
 * 返回参数     void
 * 使用示例     RTC Config 回车 -> 2025-01-01 12:00:30 回车
 * 详细说明     sys_rtc_parse_datetime() 只从字符串里提取 6 组数字，
 *              所以 "2025-01-01 12:00:30"、"2025年01月01日12:00:30"、
 *              "2025-01-01 01-30-10" 三种写法都能用。
 *              解析成功后写 RTC，失败则提示 invalid，状态机复位。
 *-----------------------------------------------------------------------------------------------------------------*/
static void handle_rtc_datetime(const char *line)
{
    sys_datetime_t datetime;
    char time_text[32];

    if((0 != sys_rtc_parse_datetime(line, &datetime)) && (0 != sys_rtc_set_datetime(&datetime))) {
        sys_rtc_format_datetime(&datetime, time_text, sizeof(time_text));
        bsp_uart_write_string("RTC Config success\r\n\r\n");
        uart_printf("Time: %s\r\n", time_text);
        sys_audit_log_event("RESULT", "RTC Config success Time=%s", time_text);
    } else {
        bsp_uart_write_string("RTC Config invalid\r\n");
        sys_audit_log_event("RESULT", "RTC Config invalid input=%s", line);
    }
    g_wait_state = WAIT_CMD;
}

/*-------------------------------------------------------------------------------------------------------------------
 * 函数简介     把当前参数保存到 SPI Flash（对应命令 config save）
 * 参数说明     void
 * 返回参数     void
 * 使用示例     config save 回车
 * 详细说明     先打印当前 ratio/limit 便于核对，再调用 sys_param_save()
 *              擦除参数扇区并写入带 CRC 的结构体。
 *-----------------------------------------------------------------------------------------------------------------*/
static void handle_config_save(void)
{
    uart_printf("Output===> ratio:  %.2f\r\n\r\n", sys_param_get()->ratio);
    uart_printf("          limit:  %.2f\r\n\r\n", sys_param_get()->limit);
    if(sys_param_save()) {
        bsp_uart_write_string("          save parameters to flash\r\n");
        sys_audit_log_event("RESULT", "config save success ratio=%.2f limit=%.2f",
                            sys_param_get()->ratio, sys_param_get()->limit);
    } else {
        bsp_uart_write_string("          save parameters failed\r\n");
        sys_audit_log_event("RESULT", "config save failed ratio=%.2f limit=%.2f",
                            sys_param_get()->ratio, sys_param_get()->limit);
    }
}

/*-------------------------------------------------------------------------------------------------------------------
 * 函数简介     从 SPI Flash 读回参数并显示（对应命令 config read）
 * 参数说明     void
 * 返回参数     void
 * 使用示例     config read 回车
 * 详细说明     先直接读一次 Flash：如果 Flash 里是空白/版本不匹配（CRC 校验不过），
 *              就先把当前 RAM 参数保存进去，再读第二次。
 *              首次上电无有效参数时，回写默认值后再读。
 *              读取成功打印 Flash 里的值；仍失败则退化为显示 RAM 里的值并提示。
 *-----------------------------------------------------------------------------------------------------------------*/
static void handle_config_read(void)
{
    sys_param_t param;
    uint8_t read_ok;

    bsp_uart_write_string("Output===> read parameters from flash\r\n\r\n");
    if(0 == sys_param_read_from_flash(&param)) {
        (void)sys_param_save();                   /* Flash 无有效参数：先写入默认值 */
        read_ok = sys_param_read_from_flash(&param);
    } else {
        read_ok = 1;
    }

    if(read_ok) {
        uart_printf("          ratio:  %.2f\r\n\r\n", param.ratio);
        uart_printf("          limit:  %.2f\r\n", param.limit);
        sys_audit_log_event("RESULT", "config read success ratio=%.2f limit=%.2f", param.ratio, param.limit);
    } else {
        param = *sys_param_get();                 /* 读失败就显示 RAM 当前值 */
        uart_printf("          ratio:  %.2f\r\n\r\n", param.ratio);
        uart_printf("          limit:  %.2f\r\n", param.limit);
        bsp_uart_write_string("          flash read failed, show RAM parameters\r\n");
        sys_audit_log_event("RESULT", "config read failed show RAM ratio=%.2f limit=%.2f",
                            param.ratio, param.limit);
    }
}

/*-------------------------------------------------------------------------------------------------------------------
 * 函数简介     OLED 测试（对应命令 oled / oled test）
 * 参数说明     void
 * 返回参数     void
 * 使用示例     oled 回车
 * 详细说明     重新初始化 OLED 并显示 system idle，用于验证屏幕接线是否正常。
 *-----------------------------------------------------------------------------------------------------------------*/
static void handle_oled_test(void)
{
    bsp_oled_init();
    bsp_oled_show_idle();
    bsp_uart_write_string("OLED show system idle\r\n");
    sys_audit_log_event("RESULT", "OLED show system idle");
}

/*-------------------------------------------------------------------------------------------------------------------
 * 函数简介     判断一行输入是不是已知命令
 * 参数说明     line            输入行
 * 返回参数     1-是已知命令 0-不是
 * 使用示例     if(is_known_command(line)) { ... }
 * 详细说明     用途只有一个：当状态机停在"等数值"状态时，如果用户直接发了
 *              另一条命令（如 ratio 之后直接发 stop），识别后丢弃等待状态，
 *              按新命令执行。
 *              命令区分大小写，和 README 的约定一致。
 *-----------------------------------------------------------------------------------------------------------------*/
static uint8_t is_known_command(const char *line)
{
    if(0 == line) {
        return 0;
    }
    if((0 == strcmp(line, "test")) ||
       (0 == strcmp(line, "RTC Config")) ||
       (0 == strcmp(line, "RTC now")) ||
       (0 == strcmp(line, "conf")) ||
       (0 == strcmp(line, "ratio")) ||
       (0 == strcmp(line, "limit")) ||
       (0 == strcmp(line, "config save")) ||
       (0 == strcmp(line, "config read")) ||
       (0 == strcmp(line, "oled")) ||
       (0 == strcmp(line, "oled test")) ||
       (0 == strcmp(line, "start")) ||
       (0 == strcmp(line, "stop")) ||
       (0 == strcmp(line, "hide")) ||
       (0 == strcmp(line, "unhide"))) {
        return 1;
    }
    return 0;
}

/*-------------------------------------------------------------------------------------------------------------------
 * 函数简介     命令分发（串口命令的总入口）
 * 参数说明     line            已经 trim 过的命令行
 * 返回参数     void
 * 使用示例     handle_command("start");
 * 详细说明     一张 if-else 表，把 14 条命令映射到具体动作：
 *               test        系统自检
 *               RTC Config  进入等时间状态
 *               RTC now     打印当前时间
 *               conf        读 TF 卡 config.ini
 *               ratio       进入等变比状态
 *               limit       进入等阈值状态
 *               config save 参数写 Flash
 *               config read 参数从 Flash 读
 *               oled/oled test  OLED 测试
 *               start/stop  启停采样
 *               hide/unhide 加密输出开关
 *              其他        打印 unknown command
 *-----------------------------------------------------------------------------------------------------------------*/
static void handle_command(char *line)
{
    if(0 == strcmp(line, "test")) {
        handle_selftest();
    } else if(0 == strcmp(line, "RTC Config")) {
        bsp_uart_write_string("Input Datetime\r\n");
        sys_audit_log_event("RESULT", "RTC Config Input Datetime");
        g_wait_state = WAIT_RTC_DATETIME;          /* 下一行当时间消费 */
    } else if(0 == strcmp(line, "RTC now")) {
        print_current_time("Current Time: ");
        sys_audit_log_event("RESULT", "RTC now printed");
    } else if(0 == strcmp(line, "conf")) {
        handle_conf();
    } else if(0 == strcmp(line, "ratio")) {
        uart_printf("Output===> Ratio = %.2f\r\n\r\n", sys_param_get()->ratio);
        bsp_uart_write_string("          Input value(0~100):\r\n");
        sys_audit_log_event("RESULT", "ratio current=%.2f Input value(0~100)", sys_param_get()->ratio);
        g_wait_state = WAIT_RATIO_VALUE;           /* 下一行当变比消费 */
    } else if(0 == strcmp(line, "limit")) {
        uart_printf("Output===> limit = %.2f\r\n\r\n", sys_param_get()->limit);
        bsp_uart_write_string("          Input value(0~200):\r\n");
        sys_audit_log_event("RESULT", "limit current=%.2f Input value(0~200)", sys_param_get()->limit);
        g_wait_state = WAIT_LIMIT_VALUE;           /* 下一行当阈值消费 */
    } else if(0 == strcmp(line, "config save")) {
        handle_config_save();
    } else if(0 == strcmp(line, "config read")) {
        handle_config_read();
    } else if((0 == strcmp(line, "oled")) || (0 == strcmp(line, "oled test"))) {
        handle_oled_test();
    } else if(0 == strcmp(line, "start")) {
        sys_sample_start();
    } else if(0 == strcmp(line, "stop")) {
        sys_sample_stop();
    } else if(0 == strcmp(line, "hide")) {
        sys_sample_set_hide_mode(1U);
    } else if(0 == strcmp(line, "unhide")) {
        sys_sample_set_hide_mode(0U);
    } else {
        bsp_uart_write_string("unknown command\r\n");
        sys_audit_log_event("RESULT", "unknown command %s", line);
    }
}

//-------------------------------------------------------------------------------------------------------------------
// 函数简介     系统业务初始化
// 参数说明     void
// 返回参数     void
// 使用示例     sys_app_init();
// 详细说明     上电后由 cimc_board_driver_init() 调用一次，顺序有讲究：
//               1) 串口最先初始化——后面所有步骤要靠它输出日志；
//               2) SPI Flash -> 参数：参数存在 Flash 里，必须先把 Flash 驱动
//                  准备好，才能读参数、打印 Device_ID；
//               3) 打印 Device_ID 和 ready，表示"最小系统已可用"；
//               4) 再依次初始化 LED、按键、ADC、TF 卡 GPIO、RTC、审计、
//                  采样模块、OLED。
//              这样即使后面某个外设（例如没插 TF 卡）出问题，
//              串口也一定能看到上电信息，方便排查。
// 注意         TF 卡初始化在这里只做 GPIO 配置，真正的卡片初始化推迟到
//              第一次要写文件时（sys_sample / sys_audit 内部按需初始化），
//              避免没插卡时上电卡住。
//-------------------------------------------------------------------------------------------------------------------
void sys_app_init(void)
{
    bsp_uart_init(BSP_UART_DEFAULT_BAUD);
    bsp_uart_write_string("====system init====\r\n");
    SYS_APP_TRACE("uart............ok\r\n");

    bsp_spiflash_init();
    SYS_APP_TRACE("flash init......ok\r\n");
    sys_param_init();                              /* 读参数，无效则写默认值 */
    SYS_APP_TRACE("param...........ok\r\n");

    uart_printf("Device_ID:%s\r\n", sys_param_device_id());
    bsp_uart_write_string("====system ready====\r\n");

    LED_Init();
    bsp_key_init();
    bsp_adc_init();
    bsp_tfcard_gpio_init();                        /* 只配引脚，不初始化卡 */
    SYS_APP_TRACE("tf gpio.........ok\r\n");
    sys_rtc_init();
    SYS_APP_TRACE("rtc.............ok\r\n");
    sys_audit_init();
    sys_sample_init();
    bsp_oled_init();
    SYS_APP_TRACE("oled............ok\r\n");
    bsp_oled_show_idle();
}

//-------------------------------------------------------------------------------------------------------------------
// 函数简介     系统业务主循环
// 参数说明     void
// 返回参数     void
// 使用示例     while(1) { sys_app_task(); }
// 详细说明     每轮固定两件事：
//               1) sys_sample_task()：扫描按键、按周期采样、刷新 LED/OLED、
//                  到点写 TF 卡。它自己判断时间，没到点几乎不耗时。
//               2) 非阻塞读串口：没有完整一行就立刻 return，绝不等待。
//              收到一行后：去空格 -> 去成对引号 -> 回显并写审计 -> 分发。
//
//              状态机的两段式处理：
//               当前处于"等数值"状态而该行是已知命令时，先复位状态机，
//               再按命令执行；
//               否则按当前状态把这一行当数值消费。
//-------------------------------------------------------------------------------------------------------------------
void sys_app_task(void)
{
    char line[SYS_APP_LINE_SIZE];

    sys_sample_task();                             /* 采样/按键/显示，非阻塞 */

    if(0 == bsp_uart_read_line_nonblock(line, sizeof(line))) {
        return;                                    /* 没有完整一行，直接返回 */
    }
    trim_line(line);
    strip_wrapping_quotes(line);
    if('\0' == line[0]) {
        return;                                    /* 空行忽略 */
    }

    uart_printf("Input<=== %s\r\n", line);          /* 回显，方便串口助手核对 */
    sys_audit_log_event("INPUT", "%s", line);       /* 原始输入进审计日志 */

    /* 等数值期间又来了新命令：复位状态机，按命令处理 */
    if((WAIT_CMD != g_wait_state) && (0 != is_known_command(line))) {
        g_wait_state = WAIT_CMD;
        handle_command(line);
        return;
    }

    switch(g_wait_state) {
    case WAIT_RTC_DATETIME:
        handle_rtc_datetime(line);
        break;

    case WAIT_RATIO_VALUE:
        handle_ratio_value(line);
        break;

    case WAIT_LIMIT_VALUE:
        handle_limit_value(line);
        break;

    case WAIT_CMD:
    default:
        handle_command(line);
        break;
    }
}

/****************************End*****************************/
