/************************************************************
 * File     : bsp_key.c
 * Comment  : Debounced polling key driver.
 *
 * ------------------------------------------------------------------
 * 文件功能：4 个板载按键的"轮询 + 软件消抖"驱动。
 *
 * 采用轮询方式：按键用于启停采样与切换周期，操作频率低，
 * 扫描不依赖中断优先级。
 *
 * 消抖算法（每个按键一份状态）：
 *   每轮读一次引脚电平 pressed，和上次读到的 last_sample_pressed 比较；
 *   一旦变化就记录变化时刻 last_change_ms；
 *   只有当"新电平"稳定保持超过 30ms（KEY_DEBOUNCE_MS）时，
 *   才更新 stable_pressed，并在"按下"这一刻返回一次事件。
 *
 *   返回值为按下事件：按住期间不重复触发，松开后再次按下才产生新事件。
 *
 * 按键定义（见 bsp_key.h）：
 *   KEY1 = PA0 启动/停止采样
 *   KEY2 = PC1 周期 5s
 *   KEY3 = PC2 周期 10s
 *   KEY4 = PC3 周期 15s
 *   按下为低电平（BSP_KEY_ACTIVE_LEVEL = RESET）。
 * ------------------------------------------------------------------
 ************************************************************/

#include "bsp_key.h"
#include "systick.h"

#define KEY_DEBOUNCE_MS          30U   /* 消抖时间：电平稳定 30ms 才认账 */
#define KEY_COUNT                4U    /* 按键数量 */

/* 单个按键的运行时状态 */
typedef struct {
    rcu_periph_enum rcu;          /* 该按键所在端口的时钟 */
    uint32_t gpio;                /* 端口 */
    uint32_t pin;                 /* 引脚 */
    uint8_t stable_pressed;       /* 消抖后的稳定状态：1-按下 0-松开 */
    uint8_t last_sample_pressed;  /* 上一次轮询到的原始状态 */
    uint32_t last_change_ms;      /* 原始状态最后一次变化的时刻 */
} key_state_t;

/* 四个按键的引脚与初始状态（引脚宏来自 bsp_key.h） */
static key_state_t g_keys[KEY_COUNT] = {
    {BSP_KEY1_RCU, BSP_KEY1_GPIO, BSP_KEY1_PIN, 0, 0, 0},
    {BSP_KEY2_RCU, BSP_KEY2_GPIO, BSP_KEY2_PIN, 0, 0, 0},
    {BSP_KEY3_RCU, BSP_KEY3_GPIO, BSP_KEY3_PIN, 0, 0, 0},
    {BSP_KEY4_RCU, BSP_KEY4_GPIO, BSP_KEY4_PIN, 0, 0, 0},
};

//-------------------------------------------------------------------------------------------------------------------
// 函数简介     按键初始化
// 参数说明     void
// 返回参数     void
// 使用示例     bsp_key_init();
// 详细说明     四个引脚统一配成"输入 + 上拉"：按键另一端接地，
//              松开时被上拉成高电平，按下时读到低电平。
//              同时把消抖状态清零，避免上电瞬间误触发。
//-------------------------------------------------------------------------------------------------------------------
void bsp_key_init(void)
{
    uint8_t i;

    for(i = 0; i < KEY_COUNT; i++) {
        rcu_periph_clock_enable(g_keys[i].rcu);
        gpio_mode_set(g_keys[i].gpio, GPIO_MODE_INPUT, GPIO_PUPD_PULLUP, g_keys[i].pin);
        g_keys[i].stable_pressed = 0;
        g_keys[i].last_sample_pressed = 0;
        g_keys[i].last_change_ms = systick_get_ms();
    }
}

/*-------------------------------------------------------------------------------------------------------------------
 * 函数简介     读某个按键当前是否被按下（不做消抖）
 * 参数说明     key             按键状态指针
 * 返回参数     1-按下 0-松开
 * 使用示例     if(key_is_pressed(&g_keys[0])) { ... }
 * 详细说明     低电平有效：BSP_KEY_ACTIVE_LEVEL 定义为 RESET(0)。
 *              如果以后换成高电平有效的按键模块，只改这个宏即可。
 *-----------------------------------------------------------------------------------------------------------------*/
static uint8_t key_is_pressed(const key_state_t *key)
{
    return (BSP_KEY_ACTIVE_LEVEL == gpio_input_bit_get(key->gpio, key->pin)) ? 1U : 0U;
}

//-------------------------------------------------------------------------------------------------------------------
// 函数简介     获取按键按下事件
// 参数说明     void
// 返回参数     BSP_KEY_EVENT_NONE-无事件，其他值为对应按键按下
// 使用示例     event = bsp_key_get_event();
// 详细说明     主循环每轮调用一次（sys_sample_task 里最先调用）。
//              对每个按键做三件事：
//               1) 原始电平变化 -> 记录变化时刻；
//               2) 原始电平与稳定状态不同，且已稳定超过 30ms
//                  -> 更新稳定状态；
//               3) 如果这次稳定状态是"按下"，立即返回对应事件（函数返回）。
//              一次调用最多返回一个事件，保证按键不会被"合并"处理。
//-------------------------------------------------------------------------------------------------------------------
bsp_key_event_t bsp_key_get_event(void)
{
    uint8_t i;
    uint8_t pressed;
    uint32_t now_ms;

    now_ms = systick_get_ms();
    for(i = 0; i < KEY_COUNT; i++) {
        pressed = key_is_pressed(&g_keys[i]);
        if(pressed != g_keys[i].last_sample_pressed) {
            g_keys[i].last_sample_pressed = pressed;
            g_keys[i].last_change_ms = now_ms;      /* 电平刚变化，重新计时 */
        }

        if((pressed != g_keys[i].stable_pressed) &&
           ((uint32_t)(now_ms - g_keys[i].last_change_ms) >= KEY_DEBOUNCE_MS)) {
            g_keys[i].stable_pressed = pressed;     /* 稳定超过 30ms，认账 */
            if(pressed) {
                /* 事件枚举从 KEY1 开始连续排列，用下标偏移直接换算 */
                return (bsp_key_event_t)(BSP_KEY_EVENT_KEY1 + i);
            }
        }
    }

    return BSP_KEY_EVENT_NONE;
}

/****************************End*****************************/
