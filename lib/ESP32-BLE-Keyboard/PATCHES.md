# 对上游 T-vK/ESP32-BLE-Keyboard 的改动

本目录基于 [T-vK/ESP32-BLE-Keyboard](https://github.com/T-vK/ESP32-BLE-Keyboard)
（MIT License）v0.3.2（master@b7aaf9b）修改，所有改动集中在 `BleKeyboard.cpp`，共 3 处：

## 1. arduino-esp32 核心 3.x API 兼容：manufacturer 字符串

核心 3.x（IDF 5.1）移除了 `BLECharacteristic::setValue(std::string)` 重载：

```cpp
// 上游（核心 2.x 可用，3.x 编译报错）：
hid->manufacturer()->setValue(deviceManufacturer);

// 改为：
hid->manufacturer()->setValue((uint8_t *)deviceManufacturer.c_str(), deviceManufacturer.length());
```

## 2. arduino-esp32 核心 3.x API 兼容：BLEDevice::init

核心 3.x 的签名变为 `BLEDevice::init(String)`：

```cpp
// 上游（核心 2.x 可用，3.x 编译报错）：
BLEDevice::init(deviceName);

// 改为：
BLEDevice::init(String(deviceName.c_str()));
```

## 3. 致命修复：C3/S3 配对 bug 导致 Mac 静默丢按键

上游默认 `ESP_LE_AUTH_REQ_SC_MITM_BOND`（要求安全连接 + 中间人校验）。在
ESP32-C3/S3 上，Bluedroid 的 SMP 配对栈对任何要求 SC 的模式都会握手失败
（[espressif/arduino-esp32#7364](https://github.com/espressif/arduino-esp32/issues/7364)），
链路永远不加密，macOS 静默丢弃 HID 报文——表现为"蓝牙已连接、固件在发、Mac 没反应"，
串口特征码 `E BT_BTM: BTM_GetSecurityFlags false`。

```cpp
// 上游：
pSecurity->setAuthenticationMode(ESP_LE_AUTH_REQ_SC_MITM_BOND);

// 改为（纯绑定，Just Works；全平台验证通过，见
// https://github.com/T-vK/ESP32-BLE-Keyboard/issues/169）：
pSecurity->setAuthenticationMode(ESP_LE_AUTH_BOND);
```

## 上游 License

T-vK/ESP32-BLE-Keyboard 采用 MIT License，本目录的修改同样以 MIT 发布（见仓库根目录 LICENSE）。
