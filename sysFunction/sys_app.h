/************************************************************
 * 文件: sys_app.h
 * 说明: CIMC 第一、第二问业务逻辑层——对外只暴露两个函数。
 *
 *   sys_app_init()  上电初始化一次：串口、Flash、参数、各外设、业务模块
 *   sys_app_task()  主循环里反复调用：跑采样 + 非阻塞读串口命令
 *
 * 调用者：Function/Function.c（cimc_board_driver_init / cimc_user_task_loop）
 ************************************************************/
#include "Function.h"
#ifndef __SYS_APP_H
#define __SYS_APP_H

void sys_app_init(void);   // 系统业务初始化，上电调用一次
void sys_app_task(void);   // 系统业务主循环，while(1) 中反复调用

#endif

/****************************End*****************************/
