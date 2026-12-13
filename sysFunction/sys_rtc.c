/************************************************************
 * 文件: sys_rtc.c
 * 说明: RTC 时间管理
 *
 * ------------------------------------------------------------------
 * 用 GD32F470 内置 RTC（外挂 32.768kHz 晶振，或用内部 IRC32K）计时，
 * 掉电后靠 VBAT/备份域继续走时。对外提供四个能力：
 *   1) 初始化并保证时钟源可用（sys_rtc_init）；
 *   2) 解析串口输入的任意格式日期时间（sys_rtc_parse_datetime）；
 *   3) 写入 / 读取 RTC（sys_rtc_set_datetime / sys_rtc_get_datetime）；
 *   4) 格式化输出 "yyyy-mm-dd hh:mm:ss"（sys_rtc_format_datetime）。
 *
 * 几个关键点：
 *   - RTC 寄存器用 BCD 码存年月日时分秒，读写都要 dec_to_bcd / bcd_to_dec；
 *   - 备份寄存器 RTC_BKP0 存一个 Magic（0x2025C1AC），用来判断
 *     "这次是冷启动（备份域被清空）还是热复位（RTC 还在走）"；
 *   - 如果 RTC 读到的时间明显不合理（比如 2000 年以前），
 *     会先尝试恢复时钟，仍不行就返回 2025-01-01 00:00:00 这个默认值，
 *     保证上层拿到的时间永远可格式化、可写文件名。
 * ------------------------------------------------------------------
 ************************************************************/

#include "sys_rtc.h"
#include "gd32f4xx.h"
#include <stdio.h>

/* IRC32K 起振等待的轮询次数上限，防止晶振不起振时死等 */
#define SYS_RTC_IRC32K_RETRY      0x00020000UL
/* 备份寄存器里的标识，用于判断 RTC 是否已经配置过 */
#define SYS_RTC_BKP_MAGIC         0x2025C1ACUL

/*-------------------------------------------------------------------------------------------------------------------
 * 函数简介     十进制转 BCD
 * 参数说明     dec             0~99 的十进制数
 * 返回参数     BCD 码（高 4 位十位，低 4 位个位）
 * 使用示例     bcd = dec_to_bcd(25);   // 0x25
 * 详细说明     RTC 的年月日时分秒寄存器都是 BCD 格式，写之前必须转。
 *-----------------------------------------------------------------------------------------------------------------*/
static uint8_t dec_to_bcd(uint8_t dec)
{
    return (uint8_t)(((dec / 10U) << 4U) | (dec % 10U));
}

/*-------------------------------------------------------------------------------------------------------------------
 * 函数简介     BCD 转十进制
 * 参数说明     bcd             BCD 码
 * 返回参数     十进制数
 * 使用示例     dec = bcd_to_dec(0x25);  // 25
 * 详细说明     读 RTC 寄存器后必须转，否则 0x25 会被当成 37。
 *-----------------------------------------------------------------------------------------------------------------*/
static uint8_t bcd_to_dec(uint8_t bcd)
{
    return (uint8_t)(((bcd >> 4U) * 10U) + (bcd & 0x0FU));
}

/*-------------------------------------------------------------------------------------------------------------------
 * 函数简介     判断闰年
 * 参数说明     year            年份
 * 返回参数     1-闰年 0-平年
 * 使用示例     if(is_leap_year(2024)) { ... }
 * 详细说明     用于校验 2 月 29 日是否合法。
 *-----------------------------------------------------------------------------------------------------------------*/
static uint8_t is_leap_year(uint16_t year)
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
 * 函数简介     取某年某月天数
 * 参数说明     year            年份
 * 参数说明     month           月份 1~12
 * 返回参数     天数，月份非法返回 0
 * 使用示例     days_in_month(2025, 2);   // 28
 *-----------------------------------------------------------------------------------------------------------------*/
static uint8_t days_in_month(uint16_t year, uint8_t month)
{
    static const uint8_t days[] = {31,28,31,30,31,30,31,31,30,31,30,31};

    if((month < 1U) || (month > 12U)) {
        return 0;
    }
    if((2U == month) && is_leap_year(year)) {
        return 29;
    }
    return days[month - 1U];
}

/*-------------------------------------------------------------------------------------------------------------------
 * 函数简介     校验日期时间是否合法
 * 参数说明     datetime        待校验时间
 * 返回参数     1-合法 0-非法
 * 使用示例     if(datetime_valid(&dt)) { ... }
 * 详细说明     约束：年份 2000~2099（RTC 只存 2 位年，从 2000 起算），
 *              月份 1~12，日期不超过当月天数（含闰年 2 月），
 *              时分秒分别不超过 23/59/59。
 *              任何一处不合法都拒绝写入，避免 RTC 进入非法状态。
 *-----------------------------------------------------------------------------------------------------------------*/
static uint8_t datetime_valid(const sys_datetime_t *datetime)
{
    if(0 == datetime) {
        return 0;
    }
    if((datetime->year < 2000U) || (datetime->year > 2099U)) {
        return 0;
    }
    if((datetime->month < 1U) || (datetime->month > 12U)) {
        return 0;
    }
    if((datetime->day < 1U) || (datetime->day > days_in_month(datetime->year, datetime->month))) {
        return 0;
    }
    if((datetime->hour > 23U) || (datetime->minute > 59U) || (datetime->second > 59U)) {
        return 0;
    }
    return 1;
}

/*-------------------------------------------------------------------------------------------------------------------
 * 函数简介     由年月日推算星期
 * 参数说明     year            年
 * 参数说明     month           月
 * 参数说明     day             日
 * 返回参数     RTC 的星期编码（1~7，0 映射为 7=周日）
 * 使用示例     weekday = weekday_from_date(2025, 1, 1);
 * 详细说明     RTC 初始化结构体要求填 day_of_week，这里用经典公式算：
 *              w = (y + y/4 - y/100 + y/400 + 偏移[月] + 日) % 7，
 *              结果为 0 表示周日，其余 1~6 对应周一到周六。
 *-----------------------------------------------------------------------------------------------------------------*/
static uint8_t weekday_from_date(uint16_t year, uint8_t month, uint8_t day)
{
    static const uint8_t offset[] = {0,3,2,5,0,3,5,1,4,6,2,4};
    uint16_t y = year;
    uint8_t w;

    if(month < 3U) {
        y--;                            /* 1、2 月按上一年的 13、14 月计算 */
    }
    w = (uint8_t)((y + y / 4U - y / 100U + y / 400U + offset[month - 1U] + day) % 7U);
    return (0U == w) ? RTC_SUNDAY : w;
}

/*-------------------------------------------------------------------------------------------------------------------
 * 函数简介     把 RTC 恢复到默认时间 2025-01-01 00:00:00
 * 参数说明     void
 * 返回参数     void
 * 使用示例     rtc_load_default_time();
 * 详细说明     冷启动且时钟源起不来、或者读到的时间明显不合理时调用，
 *              保证系统至少有一个可用时间基准，文件名不会出现 1970 之类的怪值。
 *-----------------------------------------------------------------------------------------------------------------*/
static void rtc_load_default_time(void)
{
    sys_datetime_t datetime;

    datetime.year = 2025;
    datetime.month = 1;
    datetime.day = 1;
    datetime.hour = 0;
    datetime.minute = 0;
    datetime.second = 0;
    (void)sys_rtc_set_datetime(&datetime);
}

/*-------------------------------------------------------------------------------------------------------------------
 * 函数简介     直接读 RTC 寄存器并转成十进制
 * 参数说明     datetime        输出时间
 * 返回参数     void
 * 使用示例     rtc_read_datetime_raw(&dt);
 * 详细说明     这里不做合法性判断，纯读硬件；合法性由调用方判断。
 *              年份寄存器只存 2 位（0~99），读出后 +2000。
 *-----------------------------------------------------------------------------------------------------------------*/
static void rtc_read_datetime_raw(sys_datetime_t *datetime)
{
    rtc_parameter_struct rtc_time;

    if(0 == datetime) {
        return;
    }

    rtc_current_time_get(&rtc_time);
    datetime->year = (uint16_t)(2000U + bcd_to_dec(rtc_time.year));
    datetime->month = bcd_to_dec(rtc_time.month);
    datetime->day = bcd_to_dec(rtc_time.date);
    datetime->hour = bcd_to_dec(rtc_time.hour);
    datetime->minute = bcd_to_dec(rtc_time.minute);
    datetime->second = bcd_to_dec(rtc_time.second);
}

/*-------------------------------------------------------------------------------------------------------------------
 * 函数简介     启动 RTC 时钟源（内部 IRC32K）
 * 参数说明     reset_backup_domain  1-先复位备份域（冷启动时用）
 * 返回参数     1-成功 0-失败
 * 使用示例     rtc_clock_start_irc32k(1);
 * 详细说明     步骤：可选复位备份域 -> 打开 IRC32K -> 等起振（带超时）->
 *              把 RTC 时钟源切到 IRC32K -> 开 RTC 时钟 -> 等寄存器同步。
 *              任何一步超时都返回 0，由上层处理。
 *              RTC 时钟源选用内部 IRC32K，无需外部 32.768kHz 晶振；
 *              长期走时精度低于外部晶振。
 *-----------------------------------------------------------------------------------------------------------------*/
static uint8_t rtc_clock_start_irc32k(uint8_t reset_backup_domain)
{
    uint32_t retry = SYS_RTC_IRC32K_RETRY;

    if(reset_backup_domain) {
        rcu_bkp_reset_enable();          /* 复位备份域：清空 RTC 与备份寄存器 */
        rcu_bkp_reset_disable();
    }

    rcu_osci_on(RCU_IRC32K);
    while((RESET == rcu_flag_get(RCU_FLAG_IRC32KSTB)) && (retry > 0U)) {
        retry--;
    }
    if(RESET == rcu_flag_get(RCU_FLAG_IRC32KSTB)) {
        return 0;                        /* 起振超时 */
    }

    rcu_rtc_clock_config(RCU_RTCSRC_IRC32K);   /* RTC 时钟源选 IRC32K */
    rcu_periph_clock_enable(RCU_RTC);
    return (ERROR == rtc_register_sync_wait()) ? 0U : 1U;
}

/*-------------------------------------------------------------------------------------------------------------------
 * 函数简介     判断 RTC 当前时间是否合理
 * 参数说明     void
 * 返回参数     1-合理 0-不合理（例如全 0 或乱码）
 * 使用示例     if(rtc_time_is_reasonable()) { ... }
 * 详细说明     热复位后如果备份域丢了，RTC 寄存器会读到 0x00 之类，
 *              转成十进制就是 2000-00-00，被 datetime_valid 判为非法。
 *-----------------------------------------------------------------------------------------------------------------*/
static uint8_t rtc_time_is_reasonable(void)
{
    sys_datetime_t datetime;

    rtc_read_datetime_raw(&datetime);
    return datetime_valid(&datetime);
}

//-------------------------------------------------------------------------------------------------------------------
// 函数简介     RTC 初始化
// 参数说明     void
// 返回参数     void
// 使用示例     sys_rtc_init();
// 详细说明     上电由 sys_app_init() 调用，分两种情况：
//               1) RTC 时钟没开 或 备份寄存器 Magic 不对
//                  -> 说明是冷启动/换电池，需要复位备份域重新配置，
//                     配置成功后写入默认时间；
//               2) RTC 已经在走（热复位/断电后 VBAT 供电）
//                  -> 只等寄存器同步并检查时间合理性，不合理才重配。
//              注意：必须先开 PMU 时钟并允许写备份域，否则 RTC 配置不生效。
//-------------------------------------------------------------------------------------------------------------------
void sys_rtc_init(void)
{
    rcu_periph_clock_enable(RCU_PMU);
    pmu_backup_write_enable();                 /* 允许写备份域（RTC 配置前提） */

    if((0U == (RCU_BDCTL & RCU_BDCTL_RTCEN)) || (SYS_RTC_BKP_MAGIC != RTC_BKP0)) {
        /* 冷启动：RTC 没使能，或备份寄存器没有我们的标识 */
        if(rtc_clock_start_irc32k(1U)) {
            rtc_load_default_time();
        }
        return;
    }

    /* 热复位：RTC 还在走，等同步并检查时间是否可信 */
    rcu_periph_clock_enable(RCU_RTC);
    if((ERROR == rtc_register_sync_wait()) || (0 == rtc_time_is_reasonable())) {
        if(rtc_clock_start_irc32k(1U)) {
            rtc_load_default_time();
        }
    }
}

/*-------------------------------------------------------------------------------------------------------------------
 * 函数简介     确保 RTC 处于可用状态（写时间前调用）
 * 参数说明     void
 * 返回参数     1-可用 0-不可用
 * 使用示例     if(rtc_ensure_ready()) { ... }
 * 详细说明     三种情况：RTC 没使能 -> 直接重配时钟源；
 *              已使能 -> 等同步，同步失败再重配。
 *-----------------------------------------------------------------------------------------------------------------*/
static uint8_t rtc_ensure_ready(void)
{
    rcu_periph_clock_enable(RCU_PMU);
    pmu_backup_write_enable();

    if(0U == (RCU_BDCTL & RCU_BDCTL_RTCEN)) {
        return rtc_clock_start_irc32k(1U);
    }

    rcu_periph_clock_enable(RCU_RTC);
    return (ERROR == rtc_register_sync_wait()) ? rtc_clock_start_irc32k(1U) : 1U;
}

/*-------------------------------------------------------------------------------------------------------------------
 * 函数简介     把时间真正写进 RTC 寄存器
 * 参数说明     datetime        待写入时间
 * 返回参数     1-成功 0-失败
 * 使用示例     rtc_write_datetime(&dt);
 * 详细说明     factor_asyn / factor_syn 是预分频系数（0x7F / 0xFF），
 *              配合 32.768kHz 得到 1Hz 计数；
 *              年月日时分秒全部转 BCD 后写入；
 *              写成功后把 Magic 写进 RTC_BKP0，下次上电就知道"RTC 已配置过"。
 *-----------------------------------------------------------------------------------------------------------------*/
static uint8_t rtc_write_datetime(const sys_datetime_t *datetime)
{
    rtc_parameter_struct rtc_initpara;

    rtc_initpara.factor_asyn = 0x7FU;
    rtc_initpara.factor_syn = 0x00FFU;
    rtc_initpara.year = dec_to_bcd((uint8_t)(datetime->year - 2000U));
    rtc_initpara.month = dec_to_bcd(datetime->month);
    rtc_initpara.date = dec_to_bcd(datetime->day);
    rtc_initpara.day_of_week = weekday_from_date(datetime->year, datetime->month, datetime->day);
    rtc_initpara.hour = dec_to_bcd(datetime->hour);
    rtc_initpara.minute = dec_to_bcd(datetime->minute);
    rtc_initpara.second = dec_to_bcd(datetime->second);
    rtc_initpara.display_format = RTC_24HOUR;   /* 24 小时制，串口输出才好读 */
    rtc_initpara.am_pm = RTC_AM;

    if(SUCCESS == rtc_init(&rtc_initpara)) {
        RTC_BKP0 = SYS_RTC_BKP_MAGIC;           /* 打上"已配置"标记 */
        return 1;
    }
    return 0;
}

/*-------------------------------------------------------------------------------------------------------------------
 * 函数简介     重配时钟源后写入时间
 * 参数说明     datetime        待写入时间
 * 返回参数     1-成功 0-失败
 * 使用示例     rtc_force_reconfigure_and_write(&dt);
 * 详细说明     当 rtc_write_datetime 失败（通常是 RTC 处于不可写状态）时，
 *              复位备份域重来一遍：先起时钟源，再写时间。
 *              代价是之前的时间丢失，但能保证"设置时间"这条命令一定生效。
 *-----------------------------------------------------------------------------------------------------------------*/
static uint8_t rtc_force_reconfigure_and_write(const sys_datetime_t *datetime)
{
    if(0 == rtc_clock_start_irc32k(1U)) {
        return 0;
    }
    return rtc_write_datetime(datetime);
}

/*-------------------------------------------------------------------------------------------------------------------
 * 函数简介     设置时间（直接写入 / 重配后写入）
 * 参数说明     datetime        待写入时间
 * 返回参数     1-成功 0-失败
 * 使用示例     rtc_set_or_recover(&dt);
 * 详细说明     先保证 RTC 就绪 -> 尝试直接写 -> 失败则强制重配再写。
 *-----------------------------------------------------------------------------------------------------------------*/
static uint8_t rtc_set_or_recover(const sys_datetime_t *datetime)
{
    if(0 == rtc_ensure_ready()) {
        return 0;
    }
    if(rtc_write_datetime(datetime)) {
        return 1;
    }
    return rtc_force_reconfigure_and_write(datetime);
}

/*-------------------------------------------------------------------------------------------------------------------
 * 函数简介     给调用方一个默认时间（2025-01-01 00:00:00）
 * 参数说明     datetime        输出时间
 * 返回参数     void
 * 使用示例     rtc_get_default_time(&dt);
 * 详细说明     读到非法时间时返回该默认值。
 *-----------------------------------------------------------------------------------------------------------------*/
static void rtc_get_default_time(sys_datetime_t *datetime)
{
    if(0 == datetime) {
        return;
    }
    datetime->year = 2025;
    datetime->month = 1;
    datetime->day = 1;
    datetime->hour = 0;
    datetime->minute = 0;
    datetime->second = 0;
}

//-------------------------------------------------------------------------------------------------------------------
// 函数简介     解析串口输入时间，自动忽略分隔符
// 参数说明     str             输入字符串
// 参数说明     datetime        输出时间
// 返回参数     1-解析成功 0-失败
// 使用示例     sys_rtc_parse_datetime("2025-01-01 12:00:30", &dt);
// 详细说明     思路很简单：只认数字，每遇到一段连续数字就存进数组，
//              其他字符（年/月/日、空格、冒号、横线）全部当分隔符跳过。
//              所以下面三种写法都能正确解析：
//                2025-01-01 12:00:30
//                2025年01月01日12:00:30
//                2025-01-01 01-30-10
//              最后必须正好 6 组数字（年月日时分秒），再多再少都判失败，
//              并交给 datetime_valid() 做范围与闰年校验。
//-------------------------------------------------------------------------------------------------------------------
uint8_t sys_rtc_parse_datetime(const char *str, sys_datetime_t *datetime)
{
    uint16_t value[6] = {0, 0, 0, 0, 0, 0};
    uint8_t index = 0;
    uint8_t in_number = 0;

    if((0 == str) || (0 == datetime)) {
        return 0;
    }

    while('\0' != *str) {
        if((*str >= '0') && (*str <= '9')) {
            if(index >= 6U) {
                return 0;                       /* 数字组超过 6 组，判失败 */
            }
            value[index] = (uint16_t)(value[index] * 10U + (uint16_t)(*str - '0'));
            in_number = 1;
        } else if(in_number) {
            index++;                            /* 一段数字结束，换下一组 */
            in_number = 0;
        }
        str++;
    }
    if(in_number) {
        index++;                                /* 字符串以数字结尾，补收最后一组 */
    }
    if(6U != index) {
        return 0;                               /* 不是 6 组数字 */
    }

    datetime->year = value[0];
    datetime->month = (uint8_t)value[1];
    datetime->day = (uint8_t)value[2];
    datetime->hour = (uint8_t)value[3];
    datetime->minute = (uint8_t)value[4];
    datetime->second = (uint8_t)value[5];
    return datetime_valid(datetime);             /* 范围/闰年校验 */
}

//-------------------------------------------------------------------------------------------------------------------
// 函数简介     设置 RTC 时间
// 参数说明     datetime        时间结构体
// 返回参数     1-成功 0-失败
// 使用示例     sys_rtc_set_datetime(&dt);
// 详细说明     先做合法性校验（不合法直接拒绝，绝不写坏 RTC），
//              再按"直接写入 -> 失败则重配"流程执行。
//-------------------------------------------------------------------------------------------------------------------
uint8_t sys_rtc_set_datetime(const sys_datetime_t *datetime)
{
    if(0 == datetime_valid(datetime)) {
        return 0;
    }
    return rtc_set_or_recover(datetime);
}

//-------------------------------------------------------------------------------------------------------------------
// 函数简介     获取 RTC 时间
// 参数说明     datetime        输出时间
// 返回参数     void
// 使用示例     sys_rtc_get_datetime(&dt);
// 详细说明     读硬件后立刻校验：不合理就返回 2025-01-01 00:00:00。
//              这样所有调用方（采样、审计、文件名）都能拿到可用时间。
//-------------------------------------------------------------------------------------------------------------------
void sys_rtc_get_datetime(sys_datetime_t *datetime)
{
    if(0 == datetime) {
        return;
    }

    rtc_read_datetime_raw(datetime);
    if(0 == datetime_valid(datetime)) {
        rtc_get_default_time(datetime);
    }
}

//-------------------------------------------------------------------------------------------------------------------
// 函数简介     格式化时间
// 参数说明     datetime        时间结构体
// 参数说明     buff            输出缓冲区
// 参数说明     len             缓冲区长度
// 返回参数     void
// 使用示例     sys_rtc_format_datetime(&dt, buff, sizeof(buff));
// 详细说明     输出 "yyyy-mm-dd hh:mm:ss"，串口打印和 TF 卡文件名都用它，
//              保证全工程时间格式统一。
//-------------------------------------------------------------------------------------------------------------------
void sys_rtc_format_datetime(const sys_datetime_t *datetime, char *buff, uint16_t len)
{
    if((0 == datetime) || (0 == buff) || (0U == len)) {
        return;
    }

    (void)snprintf(buff, len, "%04u-%02u-%02u %02u:%02u:%02u",
                   datetime->year, datetime->month, datetime->day,
                   datetime->hour, datetime->minute, datetime->second);
}

/****************************End*****************************/
