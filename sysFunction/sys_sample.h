/************************************************************
 * File     : sys_sample.h
 * Comment  : CIMC data acquisition and sample storage.
 *
 * 文件功能：采样模块的对外接口。
 *   上层（sys_app.c）只通过这几个函数控制采样：
 *     启动/停止、切换加密模式、修改周期、查询状态。
 *   采样任务本身由主循环每轮调用 sys_sample_task() 驱动，
 *   内部按时间判断是否到点，非阻塞。
 ************************************************************/

#ifndef __SYS_SAMPLE_H
#define __SYS_SAMPLE_H

#include <stdint.h>

/* 采样状态快照，用于上层查询最近一次采样结果 */
typedef struct {
    float adc_voltage;      /* 最近一次 ADC 引脚电压（V） */
    float channel_voltage;  /* 最近一次工程值（V）= adc_voltage * ratio */
    uint8_t period_s;       /* 当前采样周期（秒） */
    uint8_t running;        /* 1-正在采样 0-已停止 */
} sys_sample_status_t;

void sys_sample_init(void);                              // 上电初始化：清状态、取周期、灭灯
void sys_sample_task(void);                              // 主循环调用：扫按键 + 定时采样
void sys_sample_start(void);                             // 启动采样（start 命令 / KEY1）
void sys_sample_stop(void);                              // 停止采样并关闭文件（stop 命令 / KEY1）
void sys_sample_set_hide_mode(uint8_t enable);           // 1-加密输出 0-明文输出（hide/unhide）
uint8_t sys_sample_set_period(uint8_t period_s);         // 改周期 5/10/15 秒并存 Flash（KEY2/3/4）
void sys_sample_get_status(sys_sample_status_t *status); // 取最近一次采样状态

#endif

/****************************End*****************************/
