/************************************************************
 * 文件: sys_rtc.h
 * 说明: RTC 时间管理
 *
 *   sys_datetime_t 是工程内部统一的时间表示（年 2000~2099，月日时分秒），
 *   所有模块（采样、审计、文件名）都用它，不直接碰 RTC 寄存器。
 *
 *   时间字符串格式统一为 "yyyy-mm-dd hh:mm:ss"，
 *   输入解析则兼容 "2025-01-01 12:00:30" / "2025年01月01日12:00:30" 等写法。
 ************************************************************/

#ifndef __SYS_RTC_H
#define __SYS_RTC_H

#include <stdint.h>

/* 工程内部时间结构（对应 RTC 的 6 个时间寄存器） */
typedef struct {
    uint16_t year;      /* 年，2000~2099 */
    uint8_t month;      /* 月，1~12 */
    uint8_t day;        /* 日，1~31（按月份和闰年校验） */
    uint8_t hour;       /* 时，0~23 */
    uint8_t minute;     /* 分，0~59 */
    uint8_t second;     /* 秒，0~59 */
} sys_datetime_t;

void sys_rtc_init(void);                                                // 上电初始化 RTC（IRC32K + 备份域）
uint8_t sys_rtc_parse_datetime(const char *str, sys_datetime_t *datetime); // 解析任意分隔符的时间串
uint8_t sys_rtc_set_datetime(const sys_datetime_t *datetime);           // 校验后写入 RTC
void sys_rtc_get_datetime(sys_datetime_t *datetime);                    // 读 RTC，非法时返回默认时间
void sys_rtc_format_datetime(const sys_datetime_t *datetime, char *buff, uint16_t len); // 格式化为 yyyy-mm-dd hh:mm:ss

#endif

/****************************End*****************************/
