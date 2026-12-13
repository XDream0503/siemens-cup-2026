# CIMC 2026 数据采集固件

2025 年 CIMC 中国智能制造挑战赛（工业嵌入式系统开发赛项）参赛固件，运行于
**CIMC IHD-V04** 平台（GD32F470VET6，Cortex-M4F，200 MHz）。

固件实现串口命令行控制台、ADC 电压采集与变比换算、超阈值检测报警、数据加密输出、
TF 卡数据存储、操作审计日志、RTC 时间管理和 OLED 实时显示。

## 功能

| 功能 | 说明 |
| --- | --- |
| 电压采集 | ADC0 通道 10（PC0）单次采样，按变比换算工程值 |
| 超限报警 | 工程值超过阈值时点亮 LED2，并写入 `overLimit/` 目录 |
| 数据存储 | TF 卡按 `sample/`、`overLimit/`、`hideData/` 分类存储，单文件 10 行 |
| 加密输出 | 串口输出 16 位十六进制密文，编码时间戳与电压值 |
| 参数管理 | 变比、阈值、采样周期、日志编号存于外部 SPI Flash，带 CRC32 校验 |
| 操作审计 | 命令、结果、采样、按键、模式切换写入 `log/logN.txt` |
| 时间管理 | RTC 走时、时间设置与解析、文件名时间戳生成 |
| 人机交互 | 4 按键、4 LED、SSD1306 OLED 状态显示 |

## 硬件平台

| 项目 | 参数 |
| --- | --- |
| 主控 | GD32F470VET6，Cortex-M4F，512 KB Flash / 192 KB SRAM |
| 外部 Flash | GD25Q40E，SPI1 接口，4 Mbit |
| 存储卡 | TF 卡，SDIO 4 线，FAT32 |
| 显示 | SSD1306 OLED，128×64，软件 I2C |
| 调试串口 | USART0，PA9/PA10，115200-8-N-1 |
| 下载器 | J-Link / GD-Link / ST-Link |

## 快速开始

**环境**：Keil MDK 5.x（AC5 编译器）+ GigaDevice GD32F4xx DFP 器件包。

1. 打开 `project/CIMC_GD32_Template.uvprojx`；
2. `F7` 编译；
3. `F8` 下载到开发板；
4. 串口接 USART0（PA9/PA10），115200-8-N-1；
5. 按复位键，串口输出：

```text
====system init====
Device_ID:2025-CIMC-2026755781
====system ready====
```

OLED 第一行显示 `system idle`，系统进入就绪状态。

队伍编号由 `sysFunction/sys_param.h` 中的 `CIMC_TEAM_ID` 宏定义，
上电打印的 `Device_ID` 为 `2025-CIMC-` 与该编号的拼接。

## 目录结构

```text
.
├─ User/              入口层
│   ├─ main.c             程序入口
│   ├─ systick.c/h        1ms 系统节拍与毫秒延时
│   └─ gd32f4xx_it.c      中断服务函数
│
├─ Function/          模板适配层
│   ├─ Function.c         System_Init / UsrFunction 转发至业务层
│   ├─ Function.h         入口函数声明
│   └─ GPIO.c/h           外设扩展预留
│
├─ HeaderFiles/
│   └─ HeaderFiles.h      公共头文件汇总
│
├─ sysFunction/       业务逻辑层
│   ├─ sys_app.c/h        初始化调度、命令解析、命令状态机
│   ├─ sys_sample.c/h     采样、超限判断、OLED 刷新、文件写入、加密输出
│   ├─ sys_param.c/h      参数读写与 Flash 持久化
│   ├─ sys_rtc.c/h        RTC 初始化、时间解析与格式化
│   ├─ sys_audit.c/h      审计日志
│   └─ sys_config_ini.c/h 解析 TF 卡 config.ini
│
├─ HardWare/          硬件驱动层
│   ├─ ADC/bsp_adc.c/h        ADC 采样与电压换算
│   ├─ KEY/bsp_key.c/h        按键扫描与消抖
│   ├─ LED/LED.c/h            LED 控制
│   ├─ OLED/bsp_oled.c/h      SSD1306 显示驱动
│   ├─ SPIFlash/bsp_spiflash.c/h  GD25Q40E 读写与擦除
│   ├─ TFCard/bsp_tfcard.c/h  SDIO 扇区读写
│   └─ UART/bsp_uart.c/h      串口收发
│
├─ Library/           GD32 标准外设库与 FatFs
├─ CMSIS/             Cortex-M4 内核文件
├─ Startup/           启动文件
├─ project/           Keil 工程
└─ docs/              赛题文档
```

分层自上而下单向调用：`User` → `Function` → `sysFunction` → `HardWare`。
业务逻辑集中在 `sysFunction/`，外设操作集中在 `HardWare/`，`Library/` 与 `CMSIS/`
为芯片厂商与 FatFs 原始代码。

### 调用链

```text
main()
 ├─ System_Init()  ->  cimc_board_driver_init()
 │                       ├─ systick_config()     1ms 节拍
 │                       └─ sys_app_init()       串口 / Flash / 参数 / 外设 / OLED
 └─ UsrFunction()  ->  cimc_user_task_loop()
                         └─ while (1) sys_app_task()
                                      ├─ sys_sample_task()       采样 / 按键 / 显示
                                      └─ 串口读行 -> handle_command()
```

`sys_app_task()` 采用非阻塞结构：先执行采样任务（内部按毫秒判断采样时刻），
再以非阻塞方式检查串口缓冲区；无完整行则立即返回。

## 串口命令

| 命令 | 作用 | 后续输入 | 响应 |
| --- | --- | --- | --- |
| `test` | 系统自检 | — | Flash ID、TF 容量、RTC 时间 |
| `RTC Config` | 设置 RTC | 时间 | `RTC Config success` |
| `RTC now` | 查询 RTC | — | `Current Time: ...` |
| `conf` | 读取 TF 卡 config.ini | — | 更新 ratio / limit 并写 Flash |
| `ratio` | 修改变比 | `0~100` | 打印新 Ratio |
| `limit` | 修改阈值 | `0~200` | 打印新 limit |
| `config save` | 参数写入 SPI Flash | — | `save parameters to flash` |
| `config read` | 从 SPI Flash 读参数 | — | 打印 ratio / limit |
| `start` | 启动采样 | — | LED1 闪烁，按周期输出数据 |
| `stop` | 停止采样 | — | 熄灭 LED1，OLED 回到 idle |
| `hide` | 启用加密输出 | — | 串口输出十六进制密文 |
| `unhide` | 关闭加密输出 | — | 恢复明文输出 |
| `oled` / `oled test` | OLED 测试 | — | 显示 `system idle` |

命令区分大小写。输入首尾空格会被去除，串口工具附加的成对引号
（`'`、`"`、`` ` ``）会被剥离。

`RTC Config` 的时间输入按下述格式解析，分隔符不限：

```text
2025-01-01 12:00:30
2025年01月01日12:00:30
2025-01-01 01-30-10
```

## 按键与 LED

| 资源 | 引脚 | 功能 |
| --- | --- | --- |
| KEY1 | PA0 | 启动 / 停止采样（切换） |
| KEY2 | PC1 | 采样周期设为 5 秒并保存 |
| KEY3 | PC2 | 采样周期设为 10 秒并保存 |
| KEY4 | PC3 | 采样周期设为 15 秒并保存 |
| LED1 | PA4 | 采样运行指示，500ms 翻转 |
| LED2 | PA5 | 工程值超阈值时点亮 |
| OLED | PB8(SCL) / PB9(SDA) | 第 1 行时间，第 2 行电压 |

## 数据格式

工程值计算：

```text
Ch0 = ADC 引脚电压(0~3.3V) × 变比(ratio)
Ch0 > limit 判定为超阈值
```

TF 卡目录：

```text
0:/config.ini                                配置文件
0:/sample/sampleDataYYYYMMDDhhmmss.txt       采样数据
0:/overLimit/overLimitYYYYMMDDhhmmss.txt     超阈值数据
0:/hideData/hideDataYYYYMMDDhhmmss.txt       加密数据
0:/log/logN.txt                              审计日志
```

`config.ini`：

```ini
[Ratio]
Ch0 = 10

[Limit]
Ch0 = 30
```

各文件行格式：

```text
2025-01-01 12:00:30,Ch0=25.30V,Ratio=10.00
2025-01-01 12:00:30,Ch0=31.20V,Limit=30.00,Ratio=10.00,OverLimit
2025-01-01 12:00:30,Ch0=31.20V,Hide=6774871E001F3333*
[2025-01-01 12:00:30] INPUT: start
[2025-01-01 12:00:30] RESULT: sample start period=5s
[2025-01-01 12:00:35] SAMPLE: Time=2025-01-01 12:00:35 Ch0=25.30 V
```

- 单个数据文件上限 10 行，超出后新建文件；
- 每行写入后调用 `f_sync()` 落盘；
- 密文 16 个十六进制字符，依次为 `Unix 时间戳(4B)`、`电压整数(2B)`、`电压小数(2B)`，
  时间戳为北京时间减 8 小时的 UTC 值；超阈值时末尾追加 `*`；
- 加密模式下不写 `sample/`，`overLimit/` 仍按明文记录。

参数存储于外部 Flash 末扇区，含 Magic、Version、CRC32 校验：

| 字段 | 默认值 | 范围 |
| --- | --- | --- |
| `ratio` 变比 | 1.0 | 0 ~ 100 |
| `limit` 阈值 | 100.0 | 0 ~ 200 |
| `sample_period_s` 采样周期 | 5 | 5 / 10 / 15 |
| `log_next_id` 日志编号 | 0 | 递增 |
| `device_id` 设备编号 | `2025-CIMC-2026755781` | 字符串 |

## 引脚分配

| 模块 | 信号 | 引脚 | 定义位置 |
| --- | --- | --- | --- |
| USART0 | TX / RX | PA9 / PA10 | `HardWare/UART/bsp_uart.h` |
| SPI Flash | CS / SCK / MISO / MOSI | PB12 / PB13 / PB14 / PB15 | `HardWare/SPIFlash/bsp_spiflash.h` |
| TF 卡 | D0~D3 / CLK / CMD / CD | PC8~PC11 / PC12 / PD2 / PE2 | `HardWare/TFCard/bsp_tfcard.h` |
| OLED | SCL / SDA | PB8 / PB9 | `HardWare/OLED/bsp_oled.h` |
| ADC Ch0 | 模拟输入 | PC0（ADC0_CH10） | `HardWare/ADC/bsp_adc.h` |
| LED1~4 | 输出 | PA4 / PA5 / PA6 / PA7 | `HardWare/LED/LED.h` |
| KEY1~4 | 输入 | PA0 / PC1 / PC2 / PC3 | `HardWare/KEY/bsp_key.h` |

引脚变更时修改对应头文件中的宏定义，业务层无需调整。

## 模块职责

| 文件 | 职责 |
| --- | --- |
| `User/main.c` | 调用 `System_Init()` 完成初始化，再调用 `UsrFunction()` 进入主循环 |
| `User/systick.c` | 配置 SysTick 为 1ms 中断，提供 `delay_1ms()` 与毫秒计数 |
| `Function/Function.c` | 将模板入口转发到 `cimc_board_driver_init()` 与 `cimc_user_task_loop()` |
| `sysFunction/sys_app.c` | 按顺序初始化各模块；解析串口命令并分发；维护两段式命令状态机 |
| `sysFunction/sys_sample.c` | 定时采样、超限判断、OLED 刷新、文件写入、加密输出、按键处理 |
| `sysFunction/sys_param.c` | 参数结构体读写，Flash 扇区擦写，CRC32 校验与默认值回写 |
| `sysFunction/sys_rtc.c` | RTC 时钟源配置、时间合法性校验、时间解析与格式化 |
| `sysFunction/sys_audit.c` | 按类别记录操作日志，无卡时缓存于内存，插卡后补写 |
| `sysFunction/sys_config_ini.c` | 从 `config.ini` 中提取 `[Ratio]`、`[Limit]` 段数值 |
| `HardWare/ADC/bsp_adc.c` | ADC0 通道 10 单次转换，12 位结果换算为电压 |
| `HardWare/KEY/bsp_key.c` | 4 键轮询扫描，30ms 消抖，返回按下 / 松开事件 |
| `HardWare/LED/LED.c` | 4 颗 LED 的 GPIO 初始化与开关控制 |
| `HardWare/OLED/bsp_oled.c` | 软件 I2C 时序、SSD1306 初始化、字符与字符串显示 |
| `HardWare/SPIFlash/bsp_spiflash.c` | SPI1 读写、扇区擦除、JEDEC ID 读取 |
| `HardWare/TFCard/bsp_tfcard.c` | SDIO 初始化、CMD 序列、单块 / 多块读写 |
| `HardWare/UART/bsp_uart.c` | USART0 初始化、阻塞发送、非阻塞行接收 |

## 代码阅读顺序

1. `User/main.c` — 程序启动流程；
2. `Function/Function.c` — 模板入口到业务层的转发；
3. `sysFunction/sys_app.c` — 初始化顺序与命令分发；
4. `sysFunction/sys_param.c` — 参数存储与校验；
5. `sysFunction/sys_sample.c` — 采样主流程；
6. `sysFunction/sys_audit.c` — 日志记录；
7. `sysFunction/sys_rtc.c` — 时间管理；
8. `HardWare/*/bsp_*.c` — 外设时序细节。

## 常见问题

**上电停在 `====system init====`**
初始化过程中某个外设未响应。将 `sys_app.c` 顶部的 `SYS_APP_STARTUP_TRACE` 置 1
重新编译，串口会逐步打印初始化进度，可定位到具体模块。

**`test` 显示 `TF card..........error`**
检查卡是否插好、是否为 FAT32 格式。未插卡时数据文件与审计日志不写入，
其余功能正常。

**`config read` 读到默认值**
Flash 中无有效参数，或 `SYS_PARAM_VERSION` 变更导致旧参数失效，此时回写默认值。
用 `ratio` / `limit` 设置后执行 `config save` 保存。

**`limit` 输入 300 被判无效**
阈值范围为 `0~200`，上限由 `sysFunction/sys_param.h` 中的 `SYS_PARAM_LIMIT_MAX` 定义。

## 开发约定

- 调用方向固定为 `sysFunction` → `HardWare`，驱动层不包含业务逻辑；
- 新增外设：在 `HardWare/` 下添加 `bsp_xxx.c/h`，并在 `sys_app_init()` 中初始化；
- 新增命令：在 `handle_command()` 中添加分支，并在 `is_known_command()` 中登记；
- 参数新增字段：同步修改 `sys_param_t`、`sys_param_storage_t` 与 `SYS_PARAM_VERSION`；
- 提交前编译通过，并在开发板上验证 `test` 与 `start`。

## 版权

固件基于 CIMC 官方 `CIMC_GD32_Template` 开发。
`Library/`、`CMSIS/` 下的代码版权归 GigaDevice 与 FatFs 作者所有。
