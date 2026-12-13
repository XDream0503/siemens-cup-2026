/************************************************************
 * 文件: sys_param.c
 * 说明: 系统参数管理
 *
 * ------------------------------------------------------------------
 * 负责三件事：
 *   1) 在 RAM 里维护一份当前参数（变比 ratio、阈值 limit、
 *      采样周期 sample_period_s、审计日志编号 log_next_id、设备编号 device_id）；
 *   2) 把这份参数打包成固定长度的结构体，带 Magic + Version + CRC
 *      写进外部 SPI Flash（GD25Q40E）的固定扇区，掉电不丢；
 *   3) 上电时读回来校验，任何一项不合法就回退到默认值。
 *
 * 存储布局（sys_param_storage_t）：
 *   magic(4) + version(4) + ratio(4) + limit(4) + period(1) + 填充(3)
 *   + log_next_id(4) + device_id(32) + crc(4)
 *   CRC32 覆盖前面所有字段，用来识别"空白 Flash"和"写坏的数据"。
 *
 * 版本号用于参数结构变更：新增字段时递增 version，
 * 旧参数校验失败后回写默认值。
 * ------------------------------------------------------------------
 ************************************************************/

#include "sys_param.h"
#include "bsp_spiflash.h"
#include <string.h>
#include <stdio.h>

/* 参数区标识："CIMC" 的 ASCII 码，读出来不是这个值说明该扇区没有有效参数 */
#define SYS_PARAM_MAGIC       0x43494D43UL
/* 参数结构版本：结构体成员变化时必须改这个值，旧数据会自动作废 */
#define SYS_PARAM_VERSION     0x00030000UL

/* Flash 中实际存储的二进制布局（长度固定，便于 CRC 和整体读写） */
typedef struct {
    uint32_t magic;                                   /* 标识 */
    uint32_t version;                                 /* 版本 */
    float ratio;                                      /* 变比 0~100 */
    float limit;                                      /* 阈值 0~200 */
    uint8_t sample_period_s;                          /* 采样周期 5/10/15 秒 */
    uint8_t reserved[3];                              /* 字节对齐填充 */
    uint32_t log_next_id;                             /* 下一条审计日志编号 */
    char device_id[SYS_PARAM_DEVICE_ID_MAX_LEN];      /* 设备编号字符串 */
    uint32_t crc;                                     /* 前面所有字段的 CRC32 */
} sys_param_storage_t;

/* RAM 中的当前参数，全工程共用这一份 */
static sys_param_t g_param;

/*-------------------------------------------------------------------------------------------------------------------
 * 函数简介     计算 CRC32（多项式 0xEDB88320，即标准 CRC-32）
 * 参数说明     data            数据首地址
 * 参数说明     len             字节数
 * 返回参数     32 位校验值
 * 使用示例     crc = sys_param_crc32((const uint8_t *)&storage, len);
 * 详细说明     逐字节异或后按位右移 8 次，用于判断 Flash 里的参数是否完整。
 *              初值 0xFFFFFFFF，结果取反，和常见 CRC32 工具一致。
 *-----------------------------------------------------------------------------------------------------------------*/
static uint32_t sys_param_crc32(const uint8_t *data, uint32_t len)
{
    uint32_t crc = 0xFFFFFFFFUL;
    uint32_t i;
    uint8_t bit;

    for(i = 0; i < len; i++) {
        crc ^= data[i];
        for(bit = 0; bit < 8U; bit++) {
            if(crc & 1U) {
                crc = (crc >> 1U) ^ 0xEDB88320UL;
            } else {
                crc >>= 1U;
            }
        }
    }
    return ~crc;
}

/*-------------------------------------------------------------------------------------------------------------------
 * 函数简介     判断浮点数是否落在闭区间 [min, max] 内
 * 参数说明     value           待判断值
 * 参数说明     min_value       下限
 * 参数说明     max_value       上限
 * 返回参数     1-在范围内 0-越界
 * 使用示例     if(sys_param_float_in_range(ratio, 0.0f, 100.0f)) { ... }
 *-----------------------------------------------------------------------------------------------------------------*/
static uint8_t sys_param_float_in_range(float value, float min_value, float max_value)
{
    return ((value >= min_value) && (value <= max_value)) ? 1U : 0U;
}

/*-------------------------------------------------------------------------------------------------------------------
 * 函数简介     生成出厂默认参数
 * 参数说明     param           输出参数
 * 返回参数     void
 * 使用示例     sys_param_make_default(&g_param);
 * 详细说明     默认值：变比 1.0、阈值 100.0、周期 5 秒、日志编号 0、
 *              设备编号 = 前缀 "2025-CIMC-" + 队伍编号 CIMC_TEAM_ID。
 *              队伍编号只在 sys_param.h 里改一处即可。
 *-----------------------------------------------------------------------------------------------------------------*/
static void sys_param_make_default(sys_param_t *param)
{
    if(0 == param) {
        return;
    }

    param->ratio = 1.0f;
    param->limit = 100.0f;
    param->sample_period_s = SYS_PARAM_PERIOD_DEFAULT;
    param->log_next_id = 0;
    memset(param->device_id, 0, sizeof(param->device_id));
    (void)sprintf(param->device_id, "%s%s", SYS_PARAM_DEVICE_ID_PREFIX, CIMC_TEAM_ID);
}

/*-------------------------------------------------------------------------------------------------------------------
 * 函数简介     校验采样周期是否合法
 * 参数说明     period_s        采样周期（秒）
 * 返回参数     1-合法 0-非法
 * 使用示例     if(sys_param_period_valid(10)) { ... }
 * 详细说明     题目只允许 5 / 10 / 15 秒三档（对应 KEY2/KEY3/KEY4）。
 *-----------------------------------------------------------------------------------------------------------------*/
static uint8_t sys_param_period_valid(uint8_t period_s)
{
    return ((5U == period_s) || (10U == period_s) || (15U == period_s)) ? 1U : 0U;
}

/*-------------------------------------------------------------------------------------------------------------------
 * 函数简介     校验从 Flash 读出的参数结构体是否可信
 * 参数说明     storage         待校验结构体
 * 返回参数     1-有效 0-无效
 * 使用示例     if(sys_param_storage_valid(&storage)) { ... }
 * 详细说明     四道关卡，任何一道不过都当作"没有有效参数"：
 *               1) Magic 是否等于 CIMC；
 *               2) 版本号是否与当前固件一致；
 *               3) ratio / limit / period 是否在允许范围内；
 *               4) CRC32 是否与存储值一致（识别写坏、掉电写一半的情况）。
 *-----------------------------------------------------------------------------------------------------------------*/
static uint8_t sys_param_storage_valid(const sys_param_storage_t *storage)
{
    uint32_t crc;

    if(0 == storage) {
        return 0;
    }
    if((SYS_PARAM_MAGIC != storage->magic) || (SYS_PARAM_VERSION != storage->version)) {
        return 0;
    }
    if(0 == sys_param_float_in_range(storage->ratio, SYS_PARAM_RATIO_MIN, SYS_PARAM_RATIO_MAX)) {
        return 0;
    }
    if(0 == sys_param_float_in_range(storage->limit, SYS_PARAM_LIMIT_MIN, SYS_PARAM_LIMIT_MAX)) {
        return 0;
    }
    if(0 == sys_param_period_valid(storage->sample_period_s)) {
        return 0;
    }

    /* CRC 覆盖除 crc 字段以外的全部内容 */
    crc = sys_param_crc32((const uint8_t *)storage, (uint32_t)(sizeof(sys_param_storage_t) - sizeof(uint32_t)));
    return (crc == storage->crc) ? 1U : 0U;
}

/*-------------------------------------------------------------------------------------------------------------------
 * 函数简介     把 RAM 参数打包成 Flash 存储结构
 * 参数说明     storage         输出结构体
 * 参数说明     param           输入参数
 * 返回参数     void
 * 使用示例     sys_param_pack(&storage, &g_param);
 * 详细说明     先整体填 0xFF（Flash 擦除态），再逐字段赋值，
 *              这样未使用的填充字节内容确定，CRC 每次算出来一致。
 *              最后计算并填入 CRC。
 *-----------------------------------------------------------------------------------------------------------------*/
static void sys_param_pack(sys_param_storage_t *storage, const sys_param_t *param)
{
    memset(storage, 0xFF, sizeof(*storage));
    storage->magic = SYS_PARAM_MAGIC;
    storage->version = SYS_PARAM_VERSION;
    storage->ratio = param->ratio;
    storage->limit = param->limit;
    storage->sample_period_s = param->sample_period_s;
    storage->log_next_id = param->log_next_id;
    memset(storage->device_id, 0, sizeof(storage->device_id));
    strncpy(storage->device_id, param->device_id, sizeof(storage->device_id) - 1U);
    storage->crc = sys_param_crc32((const uint8_t *)storage, (uint32_t)(sizeof(sys_param_storage_t) - sizeof(uint32_t)));
}

//-------------------------------------------------------------------------------------------------------------------
// 函数简介     参数初始化，Flash 无有效参数时写入默认值
// 参数说明     void
// 返回参数     void
// 使用示例     sys_param_init();
// 详细说明     上电时由 sys_app_init() 调用。能读出来就用 Flash 里的值，
//              读不出来（空白 Flash / 版本升级 / CRC 错）就生成默认参数
//              并立刻写回，保证后续代码拿到的永远是一份合法参数。
//-------------------------------------------------------------------------------------------------------------------
void sys_param_init(void)
{
    if(0 == sys_param_read_from_flash(&g_param)) {
        sys_param_make_default(&g_param);
        (void)sys_param_save();
    }
}

//-------------------------------------------------------------------------------------------------------------------
// 函数简介     获取当前参数
// 参数说明     void
// 返回参数     当前参数只读指针
// 使用示例     param = sys_param_get();
// 详细说明     返回的是全局参数的地址，调用方只读不写；
//              要改值请用下面的 set_xxx 系列函数（它们会做范围校验）。
//-------------------------------------------------------------------------------------------------------------------
const sys_param_t *sys_param_get(void)
{
    return &g_param;
}

//-------------------------------------------------------------------------------------------------------------------
// 函数简介     设置变比
// 参数说明     ratio           变比，0-100
// 返回参数     1-有效并修改 0-无效
// 使用示例     sys_param_set_ratio(10.0f);
// 详细说明     只改 RAM，不写 Flash。需要掉电保存请再调用 sys_param_save()。
//-------------------------------------------------------------------------------------------------------------------
uint8_t sys_param_set_ratio(float ratio)
{
    if(0 == sys_param_float_in_range(ratio, SYS_PARAM_RATIO_MIN, SYS_PARAM_RATIO_MAX)) {
        return 0;
    }
    g_param.ratio = ratio;
    return 1;
}

//-------------------------------------------------------------------------------------------------------------------
// 函数简介     设置阈值
// 参数说明     limit           阈值，0-200
// 返回参数     1-有效并修改 0-无效
// 使用示例     sys_param_set_limit(30.0f);
// 详细说明     上限按评分流程取 200（输入 300 判为无效）。
//              若赛题改为 0~500，只需改 sys_param.h 里的 SYS_PARAM_LIMIT_MAX。
//-------------------------------------------------------------------------------------------------------------------
uint8_t sys_param_set_limit(float limit)
{
    if(0 == sys_param_float_in_range(limit, SYS_PARAM_LIMIT_MIN, SYS_PARAM_LIMIT_MAX)) {
        return 0;
    }
    g_param.limit = limit;
    return 1;
}

//-------------------------------------------------------------------------------------------------------------------
// 函数简介     设置采样周期
// 参数说明     period_s        采样周期，只允许 5/10/15 秒
// 返回参数     1-有效并修改 0-无效
// 使用示例     sys_param_set_sample_period(10);
// 详细说明     只改 RAM；sys_sample_set_period() 会在调用本函数后再存 Flash。
//-------------------------------------------------------------------------------------------------------------------
uint8_t sys_param_set_sample_period(uint8_t period_s)
{
    if(0 == sys_param_period_valid(period_s)) {
        return 0;
    }
    g_param.sample_period_s = period_s;
    return 1;
}

//-------------------------------------------------------------------------------------------------------------------
// Function      Allocate a persistent audit log id.
// Parameter     log_id          output log id
// Return        1-success 0-failed
// Example       sys_param_allocate_log_id(&id);
// 中文说明     给审计模块分配一个"每次上电递增"的日志文件编号：
//              取当前 log_next_id 作为本次编号，然后把计数 +1 并立即写 Flash。
//              这样断电重启后编号继续往上走，不会覆盖上一轮的 log0.txt。
//              注意这里会擦写 Flash，只在审计模块第一次打开日志文件时调用一次。
//-------------------------------------------------------------------------------------------------------------------
uint8_t sys_param_allocate_log_id(uint32_t *log_id)
{
    if(0 == log_id) {
        return 0;
    }
    *log_id = g_param.log_next_id;
    g_param.log_next_id++;
    return sys_param_save();
}

//-------------------------------------------------------------------------------------------------------------------
// 函数简介     保存参数到外部 Flash
// 参数说明     void
// 返回参数     1-成功 0-失败
// 使用示例     sys_param_save();
// 详细说明     两步：先擦除参数所在的 4KB 扇区（Flash 只能整扇区擦），
//              再把打包好的结构体整块写入。
//              参数地址 BSP_SPIFLASH_PARAM_ADDR = 0x0003F000（最后一扇区），
//              和代码/其他数据区互不干扰。
//-------------------------------------------------------------------------------------------------------------------
uint8_t sys_param_save(void)
{
    sys_param_storage_t storage;

    sys_param_pack(&storage, &g_param);
    if(0 == bsp_spiflash_erase_sector(BSP_SPIFLASH_PARAM_ADDR)) {
        return 0;
    }
    return bsp_spiflash_write(BSP_SPIFLASH_PARAM_ADDR, (const uint8_t *)&storage, sizeof(storage));
}

//-------------------------------------------------------------------------------------------------------------------
// 函数简介     从外部 Flash 读取参数
// 参数说明     param           输出参数
// 返回参数     1-有效 0-无效
// 使用示例     sys_param_read_from_flash(&param);
// 详细说明     读出结构体后先过 sys_param_storage_valid() 的 Magic/版本/
//              范围/CRC 四道校验，全部通过才把值搬到调用方的 sys_param_t 里。
//              校验不过返回 0，调用方（init 或 config read）自行决定用默认值。
//-------------------------------------------------------------------------------------------------------------------
uint8_t sys_param_read_from_flash(sys_param_t *param)
{
    sys_param_storage_t storage;

    if(0 == param) {
        return 0;
    }
    if(0 == bsp_spiflash_read(BSP_SPIFLASH_PARAM_ADDR, (uint8_t *)&storage, sizeof(storage))) {
        return 0;
    }
    if(0 == sys_param_storage_valid(&storage)) {
        return 0;
    }

    param->ratio = storage.ratio;
    param->limit = storage.limit;
    param->sample_period_s = storage.sample_period_s;
    param->log_next_id = storage.log_next_id;
    memset(param->device_id, 0, sizeof(param->device_id));
    strncpy(param->device_id, storage.device_id, sizeof(param->device_id) - 1U);
    return 1;
}

//-------------------------------------------------------------------------------------------------------------------
// 函数简介     获取设备 ID 字符串
// 参数说明     void
// 返回参数     设备 ID 字符串，形如 "2025-CIMC-2026755781"
// 使用示例     sys_param_device_id();
// 详细说明     上电时打印到串口，用于核对队伍编号是否烧错固件。
//-------------------------------------------------------------------------------------------------------------------
const char *sys_param_device_id(void)
{
    return g_param.device_id;
}

/****************************End*****************************/
