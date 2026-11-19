# ESP32-S3 PMBus 电源监控

使用 ESP32-S3-N16R8 读取 DPS750XB-A 的 PMBus 数据，在 0.96 英寸 OLED 和 Wi-Fi 网页上显示。

## 功能

- 读取输入/输出电压、电流、温度和风扇转速。
- OLED 无标题，分别显示 VIN、IIN、PIN、VOUT、IOUT、POUT、EFF。
- Wi-Fi STA 模式与静态 IPv4，网页每秒刷新。
- 串口输出测量值；PMBus 无应答时显示错误/等待状态。

## 硬件介绍

本项目由 ESP32-S3-N16R8、DPS750XB-A 电源的 PMBus 接口和 0.96 英寸 I2C OLED 组成。ESP32-S3 负责采集电源遥测数据，通过 OLED 提供本地读数，并通过 Wi-Fi 提供网页监控；PMBus 与 OLED 分别使用两组 I2C 引脚，接线见下表。

**为了极致节省成本，PCB 采用两层板设计（顶层 + 底层）。** 两层板方案用于降低 PCB 制造成本，作为本项目硬件设计的成本优先取舍。

PCB 原始工程文件已包含在仓库中：

- [Board1 PCB 工程（2026-11-19，.epro2）](hardware/ProDoc_Board1_2026-11-19.epro2)
- 可使用嘉立创 EDA 专业版导入该工程，查看和修改硬件设计。

## 接线

| 设备 | 信号 | ESP32-S3 GPIO |
| --- | --- | --- |
| 电源 PMBus | SCL | G4 |
| 电源 PMBus | SDA | G5 |
| OLED | SCL | G6 |
| OLED | SDA | G7 |

各设备共地，I2C 信号使用与 ESP32 兼容的 3.3V 电平。PMBus 使用 7 位地址 `0x5B`。OLED 按 SSD1306 128×64 初始化，模块标注的 `0x78` 是 8 位写地址，程序使用 7 位地址 `0x3C`。

## 配置和构建

环境：ESP-IDF v6.1，目标 `esp32s3`，Flash 16MB；应用未使用 PSRAM。

```sh
cp main/project_config.example.h main/project_config.h
# 编辑 main/project_config.h，填写 Wi-Fi SSID、密码、静态 IP、掩码和网关
. "$IDF_PATH/export.sh"
idf.py set-target esp32s3
idf.py build
idf.py -p /dev/cu.usbmodem101 flash monitor
```

`main/project_config.h` 已加入忽略列表。仓库不包含真实 Wi-Fi 密码，也不包含旧固件二进制（其中可能嵌入凭据）。串口名称根据操作系统调整；不能自动进入下载模式时，按住 BOOT，点一下 EN/RESET，然后松开 BOOT。

默认示例地址为 `http://192.168.1.103/`，需在同一可达局域网中访问。HTTP 页面无登录，仅用于受信任的本地网络。

## 数据与精度限制

| PMBus 命令 | 指标 | 当前解码 |
| --- | --- | --- |
| 0x88 | VIN | Linear11 |
| 0x89 | IIN | Linear11 |
| 0x8B | VOUT | Linear16，指数固定为 -9 |
| 0x8C | IOUT | Linear11 |
| 0x8D | 温度 1 | Linear11 |
| 0x90 | 风扇 1 | 原始字值，RPM |

当前版本接收 PEC 字节但未验证校验值，数据格式依据此前硬件读数推断，未获得此型号完整厂家协议验证。VOUT 指数固定为 -9，未动态读取 VOUT_MODE。

当前固件计算：`Pin = VIN × IIN`，`Pout = VOUT × IOUT`，`EFF = Pout / Pin × 100%`。交流输入的 `VIN × IIN` 是视在功率；未包含功率因数，因此这里的 Pin 和效率只能作为估算，不能作为真实有功输入功率或准确转换效率。测量真实效率应使用厂家支持的 READ_PIN/READ_POUT 或外部功率仪。

空载 IOUT 曾显示非零，原因尚未经过外部测量确认，可能涉及测量零偏或内部负载，不能据此认定外部输出端存在该电流。最后一次烧录后 HTTP 可访问，PMBus 曾持续超时，尚需核实接线/供电和通信稳定性。

OLED 字模为最小字符集；当前版本缺少 `W` 和 `%` 字模，功率/效率单位可能显示为空白。保留了原有代码行为，本次整理未另行烧录硬件。

## 项目内容

- `main/main.c`：PMBus 采集、OLED、Wi-Fi 和 HTTP 功能。
- 根目录 `CMakeLists.txt` 与 `sdkconfig.defaults`：ESP-IDF 构建配置。
- `hardware/`：两层板 PCB 原始工程文件。
- `docs/history/`：此前采集和更新记录；部分记录对应旧引脚或旧固件，请以本 README 和源码为准。
