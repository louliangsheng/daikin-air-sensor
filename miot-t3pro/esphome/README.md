# 大金 BRY88AB151K · ESPHome + 米家 3 Pro v18

适用于未加装甲醛模块的 BRY88AB151K。ESPHome 提供温湿度、CO₂、PM2.5 和 TVOC，米家通过蓝牙将设备识别为米家智能温湿度计 3 Pro。固件会根据 I²C 数据帧自动识别 PM2005 或 PM2105。

## 无线安装

两个入口使用同一个 [v18 OTA 固件](../../firmware/ota/daikin-air-t3pro-v18.ota.bin)。

- 设备已经运行 ESPHome 时，打开设备网页，通过 OTA Update 上传。
- 设备仍在运行大金原厂固件时，按[大金原厂无线 OTA 指南](https://phicomm-io.github.io/guides/daikin-stock-ota.html)进入原厂 OTA 模式并上传。v18 已通过发送器的离线校验。原厂无线首刷实测使用的是较早版本，v18 已实测从 ESPHome 网页升级。

升级后在米家 App 的「添加设备」搜索米家智能温湿度计 3 Pro。需要清除设备端米家绑定时，在设备网页使用「米家重新配对」按钮。

## 编译

保留配置文件与同目录的 `components/`。在本目录使用 ESPHome 2026.11.0 编译。

```sh
esphome compile daikin-air-sensor.yaml
```

编译生成的 `firmware.ota.bin` 是网页 OTA 和原厂无线 OTA 使用的应用镜像。

v18 修正了 BLE 广播名称、GATT 服务与特征定义和 ATT MTU 设置时机。已在 BRY88AB151K 上验证 ESPHome 网页升级、米家标准认证、保存绑定身份和手机断开后的加密广播。

发布镜像大小为 1,248,176 字节，SHA-256 为 `3ce79a37b3126b9f659ffdd74e8dbbe4a65d2acb415f300058834d021c91780c`。
