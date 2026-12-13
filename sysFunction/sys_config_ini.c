/************************************************************
 * 文件: sys_config_ini.c
 * 说明: TF 卡 config.ini 读取与解析
 *
 * ------------------------------------------------------------------
 * 对应串口命令 conf：从 TF 卡根目录的 0:/config.ini 里读出变比和阈值。
 *
 * 文件格式（类 ini，允许有空行和空格）：
 *     [Ratio]
 *     Ch0 = 10
 *
 *     [Limit]
 *     Ch0 = 30
 *
 * 解析思路（故意写得很轻量，不引入完整 ini 库）：
 *   1) 一次性把整个文件读进 512 字节缓冲；
 *   2) strstr 找 "[Ratio]" / "[Limit]" 两个小节的位置；
 *   3) 在小节范围内找 "Ch0"，再找 '='，等号后面的数字交给 atof。
 * 局限：只支持根节点下的小节、只认 Ch0 一行、文件不超过 511 字节。
 *       对赛题给定的配置样例足够，也便于现场手改。
 * ------------------------------------------------------------------
 ************************************************************/

#include "sys_config_ini.h"
#include "ff.h"
#include <string.h>
#include <stdlib.h>

#define CONFIG_FILE_PATH       "0:/config.ini"   /* 配置文件固定路径 */
#define CONFIG_BUFFER_SIZE     512U              /* 整个文件读入的缓冲大小 */

/* 本模块私有的 FatFs 工作区（与采样、审计分开，互不干扰） */
static FATFS g_config_fs;

/*-------------------------------------------------------------------------------------------------------------------
 * 函数简介     在文本中定位小节，如 "[Ratio]"
 * 参数说明     text            整个文件内容
 * 参数说明     section         小节名，不带方括号
 * 返回参数     指向 "[Ratio]" 的指针，找不到返回 0
 * 使用示例     sec = find_section(buffer, "Ratio");
 * 详细说明     拼出 "[Ratio]" 再用 strstr 找。拼接时注意缓冲区 24 字节，
 *              小节名过长会溢出，所以只用于固定短名（Ratio / Limit）。
 *-----------------------------------------------------------------------------------------------------------------*/
static char *find_section(char *text, const char *section)
{
    char pattern[24];

    strcpy(pattern, "[");
    strcat(pattern, section);
    strcat(pattern, "]");
    return strstr(text, pattern);
}

/*-------------------------------------------------------------------------------------------------------------------
 * 函数简介     在小节内读取 Ch0 的值
 * 参数说明     section         小节起始指针（指向 '['）
 * 参数说明     value           输出数值
 * 返回参数     1-读到 0-没读到
 * 使用示例     read_ch0_value(ratio_sec, &ratio);
 * 详细说明     关键点：必须限定"只在本小节内找 Ch0"。
 *              做法是先找下一个 '[' 作为小节结束位置 next_section，
 *              如果找到的 "Ch0" 或 '=' 落在 next_section 之后，
 *              说明它属于下一个小节，本次判定失败。
 *              数值用 atof 解析，所以 "10"、"10.5" 都支持。
 *-----------------------------------------------------------------------------------------------------------------*/
static uint8_t read_ch0_value(char *section, float *value)
{
    char *line;
    char *next_section;
    char *equal;

    if((0 == section) || (0 == value)) {
        return 0;
    }

    next_section = strchr(section + 1, '[');       /* 下一小节的位置，可能为 0 */
    line = strstr(section, "Ch0");
    if((0 == line) || ((0 != next_section) && (line > next_section))) {
        return 0;                                  /* 本小节里没有 Ch0 */
    }

    equal = strchr(line, '=');
    if((0 == equal) || ((0 != next_section) && (equal > next_section))) {
        return 0;                                  /* 等号不在本小节内 */
    }

    *value = (float)atof(equal + 1);               /* 等号后面的数字 */
    return 1;
}

//-------------------------------------------------------------------------------------------------------------------
// 函数简介     从 TF 卡读取 config.ini
// 参数说明     param           输出参数（只回填 ratio 和 limit）
// 返回参数     读取结果（见 sys_config_result_t）
// 使用示例     sys_config_load_from_tf(&param);
// 详细说明     返回值对应串口提示：
//               SYS_CONFIG_OK          读成功
//               SYS_CONFIG_NO_FILE     没有 config.ini
//               SYS_CONFIG_TF_ERROR    挂载失败/读文件失败
//               SYS_CONFIG_PARSE_ERROR 格式不对（缺小节或缺 Ch0）
//              注意：本函数只负责"把数字读出来"，范围校验交给调用方
//              （sys_app.c 的 handle_conf 会用 sys_param_set_ratio/limit 再验一遍），
//              这样职责更清楚：这里只管 IO 和格式，参数层管合法性。
//-------------------------------------------------------------------------------------------------------------------
sys_config_result_t sys_config_load_from_tf(sys_param_t *param)
{
    FIL file;
    FRESULT res;
    UINT br = 0;
    char buffer[CONFIG_BUFFER_SIZE];
    char *ratio_sec;
    char *limit_sec;
    float ratio;
    float limit;

    if(0 == param) {
        return SYS_CONFIG_PARSE_ERROR;
    }

    res = f_mount(0, &g_config_fs);
    if(FR_OK != res) {
        return SYS_CONFIG_TF_ERROR;               /* 没插卡或卡坏了 */
    }

    res = f_open(&file, CONFIG_FILE_PATH, FA_READ | FA_OPEN_EXISTING);
    if(FR_NO_FILE == res) {
        return SYS_CONFIG_NO_FILE;                /* 根目录没有 config.ini */
    }
    if(FR_OK != res) {
        return SYS_CONFIG_TF_ERROR;
    }

    /* 整个文件读进内存（保留 1 字节给结束符） */
    memset(buffer, 0, sizeof(buffer));
    res = f_read(&file, buffer, sizeof(buffer) - 1U, &br);
    (void)f_close(&file);
    if(FR_OK != res) {
        return SYS_CONFIG_TF_ERROR;
    }

    /* 分别定位两个小节并取 Ch0 */
    ratio_sec = find_section(buffer, "Ratio");
    limit_sec = find_section(buffer, "Limit");
    if((0 == read_ch0_value(ratio_sec, &ratio)) || (0 == read_ch0_value(limit_sec, &limit))) {
        return SYS_CONFIG_PARSE_ERROR;
    }

    param->ratio = ratio;
    param->limit = limit;
    return SYS_CONFIG_OK;
}

/****************************End*****************************/
