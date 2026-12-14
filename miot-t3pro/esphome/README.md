# 大金 BRY88AB151K · ESPHome + 米家 3 Pro v19.1

适用于未加装甲醛模块的 BRY88AB151K。ESPHome 提供温湿度、CO₂、PM2.5 和 TVOC，米家通过蓝牙将设备识别为米家智能温湿度计 3 Pro。固件会根据 I²C 数据帧自动识别 PM2005 或 PM2105。

## 无线安装

两个入口使用同一个 [v19.1 OTA 固件](../../firmware/ota/daikin-air-t3pro-v19.1-en.ota.bin)。

- 设备已经运行 ESPHome 时，打开设备网页，通过 OTA Update 上传。
- 设备仍在运行大金原厂固件时，按[大金原厂无线 OTA 指南](https://phicomm-io.github.io/guides/daikin-stock-ota.html)进入原厂 OTA 模式。v19.1 镜像已通过发送器的离线校验，原厂无线首刷待实机验证。

升级后在米家 App 的「添加设备」搜索米家智能温湿度计 3 Pro。需要触发手机蓝牙直连时，短按设备背面 RESET 键或在设备网页点 **Mi Home BLE Wake** 开启 120 秒唤醒窗口（`0x5B`）；需要清除设备端米家绑定时，长按 RESET 键 7 秒或在设备网页使用 **Mi Home Re-pair** 按钮。

## PM2.5 采样间隔

设备网页和 Home Assistant 的 **PM2.5 Sampling Interval** 滑条支持 0–60 分钟。设置即时生效，重启后恢复。

- **0** 为持续测量，ESPHome 每 15 秒读取一次。
- **1–60** 为每隔设定的分钟数启动测量。取得新的有效读数后发送停测指令，并保留最后一次读数。

从 v19 升级时，英文滑条会迁移已保存的间隔。已在 PM2005 实机验证网页 OTA、15 分钟设置迁移、采样和停测命令应答。两种帧格式通过模拟测试，PM2105 还待实机验证。

## 编译

保留配置文件与同目录的 `components/`。在本目录使用 ESPHome 2026.11.0 编译。

```sh
esphome compile daikin-air-sensor.yaml
```

编译生成的 `firmware.ota.bin` 是网页 OTA 和原厂无线 OTA 使用的应用镜像。

发布镜像大小为 1,249,344 字节，SHA-256 为 `26bf74c404923b66988677bc7eaa0356f32fc5939b1abe57c78e1bb3c1435405`。

## 可选固件 · 四灯显示 CO₂

[四灯配置](daikin-air-sensor-co2-pwm.yaml) 复用同目录的 `daikin-air-sensor.yaml` 和 `components/`。在本目录单独编译，默认固件的灯效保持不变。

```sh
esphome compile daikin-air-sensor-co2-pwm.yaml
```

四颗蓝灯仅显示 CO₂，原有 Wi-Fi 状态和各传感器超限提示停用。每颗灯在对应区间内从零线性渐亮，超过区间后保持亮度上限，亮度变化用 2 秒过渡。

| 面板标识（从下往上） | Wi-Fi | CO₂ | TVOC | PM2.5 |
| --- | --- | --- | --- | --- |
| 渐亮区间（ppm） | 500–800 | 800–1000 | 1000–1500 | 1500–2000 |

在设备网页或 Home Assistant 中用 **CO2 LED Indicator** 开关四灯，用 **LED Brightness** 设置亮度上限（0%–100%，默认 30%，断电保存）。例如 900 ppm 时，默认白天四灯的 PWM 占空比依次为 30%、15%、0、0。

每次上电后，设备通过 Wi-Fi 联网完成首次 SNTP 校时才启用夜间模式。北京时间 23:00 至次日 09:00，亮度上限降至 5%，手动设置更低时沿用手动值。
