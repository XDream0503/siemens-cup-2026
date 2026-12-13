/************************************************************
 * File     : sys_audit.h
 * Comment  : Operation audit log for CIMC task 7.
 *
 * 文件功能：操作审计日志的对外接口。
 *   sys_audit_init()      上电初始化，尝试打开 0:/log/logN.txt
 *   sys_audit_log_event() 追加一条带时间戳的日志，全工程通用
 *
 * 常用 tag：INPUT（串口输入）、RESULT（执行结果）、
 *          SAMPLE（采样数据）、KEY（按键）、MODE（模式切换）
 ************************************************************/

#ifndef __SYS_AUDIT_H
#define __SYS_AUDIT_H

#include <stdint.h>

void sys_audit_init(void);                                    // 初始化审计模块（打开日志文件）
void sys_audit_log_event(const char *tag, const char *fmt, ...); // 写一条日志：tag + printf 格式

#endif

/****************************End*****************************/
