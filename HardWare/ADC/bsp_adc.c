/************************************************************
 * File     : bsp_adc.c
 * Comment  : PC0 ADC voltage sampling, SeekFree-style wrapper.
 *
 * ------------------------------------------------------------------
 * 文件功能：ADC0 通道 10（PC0）单次采样，把 0~3.3V 的模拟电压
 *          转成 0~4095 的数字量，再换算成伏特。
 *
 * 赛题对应：Ch0 就是从这里来的。
 *   工程值 Ch0 = bsp_adc_read_voltage() * 变比(ratio)
 *   （乘变比这一步在 sys_sample.c 里做，驱动层只管读引脚电压。）
 *
 * 配置要点：
 *   - 12 位分辨率，右对齐，单次转换（不开扫描、不开连续）；
 *   - 采样时间 480 个周期，采样慢一点更稳，适合测缓慢变化的电压；
 *   - 不用外部触发，用软件触发（adc_software_trigger_enable）；
 *   - 上电先做一次自校准（adc_calibration_enable），否则读数会偏。
 * ------------------------------------------------------------------
 ************************************************************/

#include "bsp_adc.h"

//-------------------------------------------------------------------------------------------------------------------
// 函数简介     ADC 初始化
// 参数说明     void
// 返回参数     void
// 使用示例     bsp_adc_init();
// 详细说明     上电由 sys_app_init() 调用，依次完成：
//               1) 打开 GPIOC 和 ADC0 的时钟；
//               2) 把 PC0 配成模拟输入（模拟模式下上下拉必须关闭）；
//               3) ADC 时钟 = PCLK2/8（ADC 时钟不能超过 40MHz）；
//               4) 复位 ADC -> 12 位分辨率 -> 右对齐 -> 单次非扫描；
//               5) 规则通道长度 1，通道 10 采样时间 480 周期；
//               6) 关闭外部触发 -> 使能 ADC -> 执行自校准。
//-------------------------------------------------------------------------------------------------------------------
void bsp_adc_init(void)
{
    rcu_periph_clock_enable(BSP_ADC_GPIO_RCU);
    rcu_periph_clock_enable(BSP_ADC_PERIPH_RCU);

    /* PC0 模拟输入：不能开上下拉，否则会拉偏被测电压 */
    gpio_mode_set(BSP_ADC_GPIO, GPIO_MODE_ANALOG, GPIO_PUPD_NONE, BSP_ADC_PIN);

    adc_clock_config(ADC_ADCCK_PCLK2_DIV8);
    adc_deinit();
    adc_resolution_config(BSP_ADC_PERIPH, ADC_RESOLUTION_12B);      /* 0~4095 */
    adc_data_alignment_config(BSP_ADC_PERIPH, ADC_DATAALIGN_RIGHT); /* 右对齐，直接读低 12 位 */
    adc_special_function_config(BSP_ADC_PERIPH, ADC_SCAN_MODE, DISABLE);       /* 只测一个通道 */
    adc_special_function_config(BSP_ADC_PERIPH, ADC_CONTINUOUS_MODE, DISABLE); /* 触发一次转一次 */
    adc_channel_length_config(BSP_ADC_PERIPH, ADC_ROUTINE_CHANNEL, 1U);
    adc_routine_channel_config(BSP_ADC_PERIPH, 0U, BSP_ADC_CHANNEL, ADC_SAMPLETIME_480);
    adc_external_trigger_config(BSP_ADC_PERIPH, ADC_ROUTINE_CHANNEL, EXTERNAL_TRIGGER_DISABLE);
    adc_enable(BSP_ADC_PERIPH);
    adc_calibration_enable(BSP_ADC_PERIPH);                          /* 自校准，消除零点误差 */
}

//-------------------------------------------------------------------------------------------------------------------
// 函数简介     读取 ADC 原始值
// 参数说明     void
// 返回参数     0-4095 的原始码值；超时返回 0
// 使用示例     raw = bsp_adc_read_raw();
// 详细说明     流程：清 EOC 标志 -> 软件触发一次转换 -> 轮询等待 EOC ->
//              读数据寄存器。
//              带 0x000FFFFF 次轮询上限，ADC 无响应时超时返回 0。
//-------------------------------------------------------------------------------------------------------------------
uint16_t bsp_adc_read_raw(void)
{
    uint32_t retry = 0x000FFFFFUL;

    adc_flag_clear(BSP_ADC_PERIPH, ADC_FLAG_EOC);
    adc_software_trigger_enable(BSP_ADC_PERIPH, ADC_ROUTINE_CHANNEL);
    while((RESET == adc_flag_get(BSP_ADC_PERIPH, ADC_FLAG_EOC)) && (retry > 0U)) {
        retry--;
    }
    if(0U == retry) {
        return 0;                            /* 转换超时，返回 0 让上层看到异常 */
    }
    return adc_routine_data_read(BSP_ADC_PERIPH);
}

//-------------------------------------------------------------------------------------------------------------------
// 函数简介     读取 ADC 电压值
// 参数说明     void
// 返回参数     电压值，单位 V（0.00 ~ 3.30）
// 使用示例     voltage = bsp_adc_read_voltage();
// 详细说明     线性换算：V = raw / 4095 * 3.3。
//              3.3V 是板级参考电压，实际有 1% 左右偏差，赛题只要求两位小数，
//              这里不做软件校准，需要更高精度时可在此处加修正系数。
//-------------------------------------------------------------------------------------------------------------------
float bsp_adc_read_voltage(void)
{
    uint16_t raw;

    raw = bsp_adc_read_raw();
    return ((float)raw * BSP_ADC_REF_VOLTAGE) / BSP_ADC_FULL_SCALE;
}

/****************************End*****************************/
