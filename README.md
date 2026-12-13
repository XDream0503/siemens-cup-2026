# 西门子杯 · 工业嵌入式系统开发

本项目使用 GD32F470VET6 开发电压采集固件。在 CIMC IHD-V04 开发板上，可通过串口设置变比和报警阈值，用按键选择采样周期。屏幕显示当前电压，LED2 指示超限，TF 卡按时间记录采样值与超限数据。

## 1. 准备开发板

```bash
git clone https://github.com/XDream0503/siemens-cup-2026.git
cd siemens-cup-2026
```

准备一张 FAT32 格式的 TF 卡、串口终端和下载器。插好卡后打开 Keil µVision 5，选择 Arm Compiler 5。仓库工程使用 AC5 5.06 update 6 和 GigaDevice.GD32F4xx_DFP 3.0.3。

1. 打开 `project/CIMC_GD32_Template.uvprojx`。
2. `F7` 编译。
3. `F8` 下载到开发板。
4. 串口接 USART0（PA9/PA10），115200-8-N-1。
5. 按复位键，串口输出：

```text
====system init====
Device_ID:2025-CIMC-2026755781
====system ready====
```

OLED 第一行显示 `system idle`，系统进入就绪状态。

队伍编号由 `sysFunction/sys_param.h` 中的 `CIMC_TEAM_ID` 宏定义，
上电打印的 `Device_ID` 为 `2025-CIMC-` 与该编号的拼接。

在串口终端启用换行发送，先输入 `test`，查看 Flash ID、TF 卡容量和 RTC 时间。用 `RTC now` 查询当前时间。若需要校时，发送 `RTC Config`，等串口提示后输入当地日期和时间，格式为 `YYYY-MM-DD hh:mm:ss`。

## 2. 完成一次电压采样

以下示例将变比设为 10，超限阈值设为 30 V。每行单独发送，看到输入提示后再发送数值。

```text
ratio
10
limit
30
config save
config read
start
```

`config save` 将参数保存到 SPI Flash，`config read` 读回保存值。输入 `start` 后立即采集第一点。按 KEY2 选择 5 秒周期，KEY3 和 KEY4 分别对应 10 秒与 15 秒。观察两到三个采样周期，再发送 `stop` 关闭本轮采样文件。

### 如何读懂一次采样

ADC 输入端量程为 0 至 3.3 V。下表中的 30 V 是按倍率换算的工程值。串口显示两位小数，程序用舍入前的值比较阈值。

| ADC 引脚电压示例 | 乘以 10 后的工程值 | 判断结果 |
| --- | --- | --- |
| 2.53 V | 25.30 V | 正常采样，LED2 熄灭 |
| 3.00 V | 30.00 V | 恰好等于上限时按正常值处理 |
| 3.12 V | 31.20 V | LED2 点亮，同时记录到 overLimit |

在 [bsp_adc.c](HardWare/ADC/bsp_adc.c) 中，原始读数先乘参考电压再除以 4095。[sys_sample.c](sysFunction/sys_sample.c) 将结果乘以 ratio，用 `Ch0 > limit` 判断超限。观察电压变化时，按同一个时间戳比对串口输出、OLED 显示和卡上的记录。

## 3. 读取 TF 卡文件

普通采样看 `sample/`，筛选超过阈值的时刻看 `overLimit/`。如需十六进制输出，先发送 `hide`，再发送 `start`。结束时依次发送 `stop` 和 `unhide`。更换 TF 卡前先停止采样并断电。

TF 卡目录：

```text
0:/config.ini                                配置文件
0:/sample/sampleDataYYYYMMDDhhmmss.txt       采样数据
0:/overLimit/overLimitYYYYMMDDhhmmss.txt     超阈值数据
0:/hideData/hideDataYYYYMMDDhhmmss.txt       编码数据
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
2025-01-01 12:00:30,Ch0=31.20V,Hide=6774BDDE001F3333*
[2025-01-01 12:00:30] INPUT: start
[2025-01-01 12:00:30] RESULT: sample start period=5s
[2025-01-01 12:00:35] SAMPLE: Time=2025-01-01 12:00:35 Ch0=25.30 V
```

- 单个数据文件上限 10 行，超出后新建文件。
- 每行写入后调用 `f_sync()` 请求同步。
- 编码 16 个十六进制字符，依次为 `Unix 时间戳(4B)`、`电压整数(2B)`、`电压小数(2B)`，
  时间戳为北京时间减 8 小时的 UTC 值；超阈值时末尾追加 `*`。
- hide 模式下不写 `sample/`，`overLimit/` 仍按明文记录。

### 解读一条 hide 记录

以北京时间 2025-01-01 12:00:30、工程值 31.20 V 为例，串口在阈值为 30 V 时输出 `6774BDDE001F3333*`。

| 字段 | 解读方法 |
| --- | --- |
| `6774BDDE` | 十六进制 Unix 秒数，对应 UTC 04:00:30 |
| `001F` | 电压整数部分，十进制为 31 |
| `3333` | 电压小数部分，十进制数值除以 65536，四舍五入到两位得到 0.20 |
| `*` | 本次采样超过阈值 |

`hideData` 行内同时保留 Ch0 和 Hide，便于对照。需要批量配置时，把上面的 `config.ini` 保存到 TF 卡根目录，再在空闲状态发送 `conf`。

## 4. 查命令与参数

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
| `hide` | 启用十六进制输出 | — | 串口输出十六进制编码 |
| `unhide` | 关闭十六进制输出 | — | 恢复明文输出 |
| `oled` / `oled test` | OLED 测试 | — | 显示 `system idle` |

命令区分大小写。输入首尾空格会被去除，串口工具附加的成对引号
（`'`、`"`、`` ` ``）会被剥离。

`RTC Config` 的时间输入可按以下格式输入：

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

参数存储于外部 Flash 末扇区，含 Magic、Version、CRC32 校验：

| 字段 | 默认值 | 范围 |
| --- | --- | --- |
| `ratio` 变比 | 1.0 | 0 ~ 100 |
| `limit` 阈值 | 100.0 | 0 ~ 200 |
| `sample_period_s` 采样周期 | 5 | 5 / 10 / 15 |
| `log_next_id` 日志编号 | 0 | 递增 |
| `device_id` 设备编号 | `2025-CIMC-2026755781` | 字符串 |

## 5. 对照代码修改功能

| 想修改的功能 | 从哪里开始 |
| --- | --- |
| 增加串口命令 | 在 [sys_app.c](sysFunction/sys_app.c) 的 `is_known_command` 和 `handle_command` 登记命令与分支 |
| 修改采样和报警 | 在 [sys_sample.c](sysFunction/sys_sample.c) 中跟踪毫秒计时、ADC 换算和文件写入 |
| 修改掉电保存的参数 | 对照 [sys_param.h](sysFunction/sys_param.h) 与 [sys_param.c](sysFunction/sys_param.c) 的参数布局、版本号和 CRC32 |
| 适配时间与日志 | [sys_rtc.c](sysFunction/sys_rtc.c) 负责时间格式，[sys_audit.c](sysFunction/sys_audit.c) 记录操作与结果 |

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

## 硬件平台

| 项目 | 参数 |
| --- | --- |
| 主控 | GD32F470VET6，Cortex-M4F，512 KB Flash / 192 KB SRAM |
| 外部 Flash | GD25Q40E，SPI1 接口，4 Mbit |
| 存储卡 | TF 卡，SDIO 4 线，FAT32 |
| 显示 | SSD1306 OLED，128×64，软件 I2C |
| 调试串口 | USART0，PA9/PA10，115200-8-N-1 |
| 下载器 | J-Link / GD-Link / ST-Link |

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
| `sysFunction/sys_sample.c` | 定时采样、超限判断、OLED 刷新、文件写入、十六进制输出、按键处理 |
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

1. `User/main.c` — 程序启动流程。
2. `Function/Function.c` — 模板入口到业务层的转发。
3. `sysFunction/sys_app.c` — 初始化顺序与命令分发。
4. `sysFunction/sys_param.c` — 参数存储与校验。
5. `sysFunction/sys_sample.c` — 采样主流程。
6. `sysFunction/sys_audit.c` — 日志记录。
7. `sysFunction/sys_rtc.c` — 时间管理。
8. `HardWare/*/bsp_*.c` — 外设时序细节。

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
│   ├─ sys_sample.c/h     采样、超限判断、OLED 刷新、文件写入、十六进制输出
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
├─ Startup/           模板启动文件，GD32F470 工程使用 CMSIS 下的 startup_gd32f450_470.s
├─ project/           Keil 工程
└─ docs/              赛题文档
```

分层自上而下单向调用：`User` → `Function` → `sysFunction` → `HardWare`。
业务逻辑集中在 `sysFunction/`，外设操作集中在 `HardWare/`，`Library/` 与 `CMSIS/`
为芯片厂商与 FatFs 原始代码。

## 根据串口输出定位问题

**上电停在 `====system init====`**
初始化过程中某个外设未响应。将 `sys_app.c` 顶部的 `SYS_APP_STARTUP_TRACE` 置 1
重新编译，串口会逐步打印初始化进度，可定位到具体模块。

**`test` 显示 `TF card..........error`**
检查卡是否插好、是否为 FAT32 格式。未插卡时数据文件与审计日志不写入，
插好卡后重启并重新执行 `test`。

**`config read` 读到默认值**
Flash 中无有效参数，或 `SYS_PARAM_VERSION` 变更导致旧参数失效，此时回写默认值。
用 `ratio` / `limit` 设置后执行 `config save` 保存。

**`limit` 输入 300 被判无效**
阈值范围为 `0~200`，上限由 `sysFunction/sys_param.h` 中的 `SYS_PARAM_LIMIT_MAX` 定义。

## 版权

固件基于 CIMC 官方 `CIMC_GD32_Template` 开发。
`Library/`、`CMSIS/` 下的代码版权归 GigaDevice 与 FatFs 作者所有。
