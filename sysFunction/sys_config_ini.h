/************************************************************
 * 文件: sys_config_ini.h
 * 说明: TF 卡 config.ini 读取与解析
 *
 *   配置文件放在 TF 卡根目录：0:/config.ini
 *     [Ratio]
 *     Ch0 = 10
 *     [Limit]
 *     Ch0 = 30
 *
 *   读取结果用 sys_config_result_t 表达，调用方据此给出不同串口提示。
 ************************************************************/

#ifndef __SYS_CONFIG_INI_H
#define __SYS_CONFIG_INI_H
#include "Function.h"
#include <stdint.h>
#include "sys_param.h"

/* 读取 config.ini 的四种结果 */
typedef enum {
    SYS_CONFIG_OK = 0,        /* 读取并解析成功 */
    SYS_CONFIG_NO_FILE,       /* 根目录没有 config.ini */
    SYS_CONFIG_TF_ERROR,      /* 没插卡 / 挂载失败 / 读文件失败 */
    SYS_CONFIG_PARSE_ERROR    /* 文件存在但格式不对（缺小节或 Ch0） */
} sys_config_result_t;

sys_config_result_t sys_config_load_from_tf(sys_param_t *param);  // 读 config.ini，只回填 ratio 和 limit

#endif

/****************************End*****************************/
