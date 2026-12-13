/************************************************************
 * 文件: sys_param.h
 * 说明: 系统参数管理，参数存储在外部 GD25Q40E
 *
 *   sys_param_t 是 RAM 中的参数结构，掉电前通过 sys_param_save()
 *   打包成带 CRC 的二进制块，写进 SPI Flash 的 0x0003F000 扇区。
 *
 *   所有范围常量都集中在这里，改赛题要求只改这一个文件：
 *     ratio        0 ~ 100
 *     limit        0 ~ 200   （评分流程把 300 判为无效）
 *     采样周期     5 / 10 / 15 秒
 ************************************************************/

#ifndef __SYS_PARAM_H
#define __SYS_PARAM_H

#include <stdint.h>

/* 队伍编号：上电打印的 Device_ID = "2025-CIMC-" + 这个编号。
 * 换队伍只改这一行。 */
#ifndef CIMC_TEAM_ID
#define CIMC_TEAM_ID "2026755781"//队伍编号，实际使用时请修改为正确的团队ID
#endif

#define SYS_PARAM_RATIO_MIN            0.0f     // 变比下限
#define SYS_PARAM_RATIO_MAX            100.0f   // 变比上限
#define SYS_PARAM_LIMIT_MIN            0.0f     // 阈值下限
#define SYS_PARAM_LIMIT_MAX            200.0f   // 阈值上限（题目评分为 0~200）
#define SYS_PARAM_PERIOD_DEFAULT       5U       // 默认采样周期 5 秒
#define SYS_PARAM_PERIOD_MIN           5U       // 允许的最小周期
#define SYS_PARAM_PERIOD_MAX           15U      // 允许的最大周期
#define SYS_PARAM_DEVICE_ID_PREFIX     "2025-CIMC-"  // 设备编号前缀
#define SYS_PARAM_DEVICE_ID_MAX_LEN    32U      // 设备编号缓冲长度

/* RAM 中的参数结构，全局唯一一份（sys_param.c 里的 g_param） */
typedef struct {
    float ratio;                                /* 变比：工程值 = ADC 电压 * ratio */
    float limit;                                /* 报警阈值：工程值 > limit 判为超限 */
    uint8_t sample_period_s;                    /* 采样周期（秒），只允许 5/10/15 */
    uint32_t log_next_id;                       /* 下一条审计日志文件编号，逐次递增 */
    char device_id[SYS_PARAM_DEVICE_ID_MAX_LEN];/* 设备编号，上电打印用 */
} sys_param_t;

void sys_param_init(void);                              // 上电初始化：读 Flash，无效则写默认值
const sys_param_t *sys_param_get(void);                 // 取当前参数（只读指针）
uint8_t sys_param_set_ratio(float ratio);               // 改变比（0~100），只改 RAM
uint8_t sys_param_set_limit(float limit);               // 改阈值（0~200），只改 RAM
uint8_t sys_param_set_sample_period(uint8_t period_s);  // 改采样周期（5/10/15），只改 RAM
uint8_t sys_param_allocate_log_id(uint32_t *log_id);    // 分配审计日志编号并写 Flash
uint8_t sys_param_save(void);                           // 擦除参数扇区并写入当前参数
uint8_t sys_param_read_from_flash(sys_param_t *param);  // 读 Flash 参数（带校验）
const char *sys_param_device_id(void);                  // 取设备编号字符串

#endif

/****************************End*****************************/
