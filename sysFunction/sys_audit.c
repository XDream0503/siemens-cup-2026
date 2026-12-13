/************************************************************
 * File     : sys_audit.c
 * Comment  : Operation audit log for CIMC task 7.
 *
 * ------------------------------------------------------------------
 * 文件功能：操作审计日志（第七问）。
 *
 *   把"谁在什么时候做了什么、结果如何"按行追加到 TF 卡的
 *   0:/log/logN.txt 里，供赛后复查操作过程。N 来自 SPI Flash 里的
 *   log_next_id，每次上电打开日志时分配并自增，所以断电重启后
 *   会生成 log1.txt、log2.txt……不会覆盖上一轮记录。
 *
 *   日志行格式：
 *     [2025-01-01 12:00:30] INPUT: start
 *     [2025-01-01 12:00:30] RESULT: sample start period=5s
 *     [2025-01-01 12:00:35] SAMPLE: Time=2025-01-01 12:00:35 Ch0=25.30 V
 *     [2025-01-01 12:00:40] MODE: hide mode
 *
 *   tag 一共五类：INPUT（串口输入）、RESULT（执行结果）、
 *   SAMPLE（采样数据）、KEY（按键操作）、MODE（加密模式切换）。
 *
 *   没插卡时的处理：日志先写进 512 字节的内存缓冲 pending，
 *   等卡插上、文件打开成功后一次性补写进去，保证早期日志不丢。
 *   缓冲满了就从头覆盖（只保留最近的日志），避免占用过多 RAM。
 * ------------------------------------------------------------------
 ************************************************************/

#include "sys_audit.h"
#include "sys_param.h"
#include "sys_rtc.h"
#include "bsp_tfcard.h"
#include "ff.h"
#include <stdarg.h>
#include <stdio.h>
#include <string.h>

#define SYS_AUDIT_LOG_DIR       "0:/log"   /* 日志目录 */
#define SYS_AUDIT_PENDING_SIZE  512U       /* 未插卡时的内存缓存大小 */

/* 审计模块运行状态 */
typedef struct {
    uint8_t initialized;        /* 1-模块已初始化 */
    uint8_t mounted;            /* 1-FatFs 已挂载 */
    uint8_t file_open;          /* 1-日志文件已打开 */
    uint8_t log_id_allocated;   /* 1-本次上电的日志编号已分配 */
    uint32_t log_id;            /* 本次上电的日志文件编号 */
    uint16_t pending_len;       /* 缓存里已有的字节数 */
    FATFS fs;                   /* 审计模块私有的 FatFs 工作区 */
    FIL file;                   /* 当前日志文件 */
    char pending[SYS_AUDIT_PENDING_SIZE];  /* 未插卡时的日志缓存 */
} sys_audit_ctx_t;

static sys_audit_ctx_t g_audit;

/*-------------------------------------------------------------------------------------------------------------------
 * 函数简介     取当前时间并格式化成字符串
 * 参数说明     buff            输出缓冲
 * 参数说明     len             缓冲长度
 * 返回参数     void
 * 使用示例     audit_make_timestamp(text, sizeof(text));
 * 详细说明     生成日志行前缀 "[YYYY-MM-DD hh:mm:ss] " 时间戳。
 *-----------------------------------------------------------------------------------------------------------------*/
static void audit_make_timestamp(char *buff, uint16_t len)
{
    sys_datetime_t datetime;

    if((0 == buff) || (0U == len)) {
        return;
    }
    sys_rtc_get_datetime(&datetime);
    sys_rtc_format_datetime(&datetime, buff, len);
}

/*-------------------------------------------------------------------------------------------------------------------
 * 函数简介     打开（或复用）本次上电的日志文件
 * 参数说明     void
 * 返回参数     1-文件可用 0-不可用（没插卡/挂载失败/建文件失败）
 * 使用示例     if(audit_storage_open()) { ... }
 * 详细说明     流程：检查卡 -> 初始化 SDIO -> 首次挂载 -> 建 log 目录 ->
 *              首次分配日志编号 -> 以 logN.txt 新建文件 -> 把缓存里的
 *              历史日志补写进去。
 *              编号只在本次上电分配一次（log_id_allocated 标志），
 *              之后反复调用都复用同一个文件，不会一次上电写出一堆文件。
 *-----------------------------------------------------------------------------------------------------------------*/
static uint8_t audit_storage_open(void)
{
    FRESULT res;
    char path[48];
    UINT written;

    if(g_audit.file_open) {
        return 1;
    }
    if((0 == bsp_tfcard_is_inserted()) || (0 == bsp_tfcard_init())) {
        return 0;
    }
    if(0 == g_audit.mounted) {
        res = f_mount(0, &g_audit.fs);
        if(FR_OK != res) {
            return 0;
        }
        g_audit.mounted = 1;
    }
    res = f_mkdir(SYS_AUDIT_LOG_DIR);
    if((FR_OK != res) && (FR_EXIST != res)) {
        return 0;
    }
    if(0 == g_audit.log_id_allocated) {
        /* 向参数模块申请编号：取当前值 -> 自增 -> 写回 Flash */
        if(0 == sys_param_allocate_log_id(&g_audit.log_id)) {
            return 0;
        }
        g_audit.log_id_allocated = 1;
    }

    (void)snprintf(path, sizeof(path), "0:/log/log%lu.txt", (unsigned long)g_audit.log_id);
    res = f_open(&g_audit.file, path, FA_WRITE | FA_CREATE_ALWAYS);
    if(FR_OK != res) {
        return 0;
    }
    g_audit.file_open = 1;

    /* 把"没插卡期间"攒下的日志补写进来 */
    if(g_audit.pending_len > 0U) {
        if(FR_OK == f_write(&g_audit.file, g_audit.pending, g_audit.pending_len, &written)) {
            (void)f_sync(&g_audit.file);
            g_audit.pending_len = 0;
        }
    }
    return 1;
}

/*-------------------------------------------------------------------------------------------------------------------
 * 函数简介     把一行日志放进内存缓存（仅在没插卡时使用）
 * 参数说明     line            完整日志行（含 \r\n）
 * 返回参数     void
 * 使用示例     audit_pending_append(line);
 * 详细说明     缓冲放不下时直接从 0 开始覆盖写（保留最近的日志），
 *              这样既不会溢出，也不会因为早期日志占满而导致后面的日志全丢。
 *              注意判断条件用 len < free_len，留一个字节余量，防止越界。
 *-----------------------------------------------------------------------------------------------------------------*/
static void audit_pending_append(const char *line)
{
    uint16_t len;
    uint16_t free_len;

    if(0 == line) {
        return;
    }
    len = (uint16_t)strlen(line);
    if(len >= SYS_AUDIT_PENDING_SIZE) {
        return;                       /* 单行比整个缓存还长，直接丢弃 */
    }
    if((uint16_t)(g_audit.pending_len + len) >= SYS_AUDIT_PENDING_SIZE) {
        g_audit.pending_len = 0;      /* 放不下就清空重来，保留最新日志 */
    }
    free_len = (uint16_t)(SYS_AUDIT_PENDING_SIZE - g_audit.pending_len);
    if(len < free_len) {
        memcpy(&g_audit.pending[g_audit.pending_len], line, len);
        g_audit.pending_len = (uint16_t)(g_audit.pending_len + len);
    }
}

//-------------------------------------------------------------------------------------------------------------------
// Function      Initialize operation audit module.
// Parameter     void
// Return        void
// Example       sys_audit_init();
// 中文说明     上电由 sys_app_init() 调用：清空状态、置初始化标志、
//              立刻尝试打开日志文件（有卡就马上建 logN.txt，没卡就等）。
//              注意要放在 sys_param_init() 之后，因为打开文件要用参数里的编号。
//-------------------------------------------------------------------------------------------------------------------
void sys_audit_init(void)
{
    memset(&g_audit, 0, sizeof(g_audit));
    g_audit.initialized = 1;
    (void)audit_storage_open();
}

//-------------------------------------------------------------------------------------------------------------------
// Function      Append one audit line.
// Parameter     tag             event class, such as INPUT/RESULT/SAMPLE/KEY
// Parameter     fmt             printf-style message
// Return        void
// Example       sys_audit_log_event("INPUT", "start");
// 中文说明     全工程唯一的写日志接口，所有模块都通过它记录事件。
//              流程：格式化消息 -> 加时间戳和 tag -> 写文件并 f_sync ->
//              写失败（没插卡）则进内存缓存等插卡后补写。
//              性能提示：每次调用都会 f_sync，高频采样时确实会增加卡写入，
//              但换来的是"拔卡不丢最后几行"，比赛场景更稳妥。
//-------------------------------------------------------------------------------------------------------------------
void sys_audit_log_event(const char *tag, const char *fmt, ...)
{
    char message[160];
    char line[224];
    char time_text[32];
    va_list args;
    UINT written;

    if((0 == tag) || (0 == fmt)) {
        return;
    }
    if(0 == g_audit.initialized) {
        return;
    }

    /* 先把可变参数格式化成消息体 */
    va_start(args, fmt);
    (void)vsnprintf(message, sizeof(message), fmt, args);
    va_end(args);

    /* 拼成 "[时间] TAG: 消息" */
    audit_make_timestamp(time_text, sizeof(time_text));
    (void)snprintf(line, sizeof(line), "[%s] %s: %s\r\n", time_text, tag, message);

    if(audit_storage_open()) {
        if(FR_OK == f_write(&g_audit.file, line, strlen(line), &written)) {
            (void)f_sync(&g_audit.file);   /* 立即落盘 */
        }
    } else {
        audit_pending_append(line);        /* 没卡：先进内存缓存 */
    }
}

/****************************End*****************************/
