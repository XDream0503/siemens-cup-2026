/************************************************************
 * File     : Function.c
 * Platform : 2025CIMC IHD-V04
 * Note     : Keep template entry points, move readable logic
 *            into CIMC-style init/task helper functions.
 *
 * 文件功能：模板入口层的"转发器"。
 *
 *   官方模板只给 main.c 留了两个入口：System_Init() 和 UsrFunction()。
 *   比赛代码如果直接堆在这两个函数里，会和模板耦合，不好读也不好改。
 *   所以这里把入口保持原样，只做一次转发：
 *
 *       System_Init()  ->  cimc_board_driver_init()   （一次性初始化）
 *       UsrFunction()  ->  cimc_user_task_loop()      （永久主循环）
 *
 *   真正的业务初始化在 sysFunction/sys_app.c 的 sys_app_init()，
 *   真正的业务循环在 sys_app_task()。本文件不含任何赛题逻辑，
 *   只负责"模板入口 -> 业务入口"这一层胶水。
 *
 * 调用关系（自上而下）：
 *       User/main.c
 *         -> System_Init()   -> cimc_board_driver_init() -> systick_config() + sys_app_init()
 *         -> UsrFunction()   -> cimc_user_task_loop()    -> while(1) sys_app_task()
 ************************************************************/

#include "Function.h"
#include "sys_app.h"

/************************ Function prototypes ************************/

/* 下面两个函数只在本文件内部使用（static），
 * 外部只能通过 System_Init() / UsrFunction() 这两个模板入口进入。 */
static void cimc_board_driver_init(void);
static void cimc_user_task_loop(void);

/************************************************************
 * Function : System_Init
 * Comment  : Template system init entry, called by User/main.c.
 * Parameter: null
 * Return   : null
 *
 * 中文说明：模板规定的"系统初始化"入口，上电后由 main() 第一时间调用。
 *           内部只转调 cimc_board_driver_init()，本身不写任何寄存器操作，
 *           这样以后换板子/换模板，main.c 不用动。
 * 注意    ：必须在任何延时、采样之前调用，因为它里面会先启动 SysTick 1ms 中断。
 ************************************************************/

void System_Init(void)
{
	cimc_board_driver_init();
}

/************************************************************
 * Function : UsrFunction
 * Comment  : Template user function entry, called by User/main.c.
 * Parameter: null
 * Return   : null
 *
 * 中文说明：模板规定的"用户函数"入口，初始化完成后由 main() 调用。
 *           内部转调 cimc_user_task_loop()，也就是进死循环跑业务。
 * 注意    ：该函数永不返回，main() 之后的代码不会被执行。
 ************************************************************/

void UsrFunction(void)
{
	cimc_user_task_loop();
}

/************************************************************
 * Function : cimc_board_driver_init
 * Comment  : Board/application init. This follows the driver-style
 *            naming habit: clear object + clear action.
 * Parameter: null
 * Return   : null
 *
 * 中文说明：板级 + 应用初始化，顺序不能颠倒：
 *           1) systick_config()：把 SysTick 配成 1ms 中断，并开启中断。
 *              之后的 delay_1ms()、按键消抖、LED 闪烁、采样周期计时
 *              全部依赖 systick_get_ms() 提供的毫秒计数，
 *              所以它必须排在 sys_app_init() 之前。
 *           2) sys_app_init()：串口 -> SPI Flash -> 参数 -> LED -> 按键
 *              -> ADC -> TF 卡 GPIO -> RTC -> 审计 -> 采样 -> OLED，
 *              最后在 OLED 上显示 system idle。
 ************************************************************/

static void cimc_board_driver_init(void)
{
	systick_config();   // 1ms 系统节拍，所有定时功能的时间基准
	sys_app_init();     // 业务层初始化（串口、Flash、参数、各外设、OLED）
}

/************************************************************
 * Function : cimc_user_task_loop
 * Comment  : Main command loop. sys_app_task() blocks until one
 *            serial command line is received.
 * Parameter: null
 * Return   : null
 *
 * 中文说明：主循环。sys_app_task() 内部是"非阻塞"设计——
 *           每轮先执行采样任务（到点才采样），再检查串口是否收到整行命令，
 *           没收到就立刻返回。所以这个 while(1) 转得非常快，
 *           采样、按键、LED 不会被串口等待卡住。
 * 注意    ：这里不要加 delay，否则采样周期和按键响应都会变慢。
 ************************************************************/

static void cimc_user_task_loop(void)
{
	while(1)
	{
		sys_app_task();
	}
}

/****************************End*****************************/
