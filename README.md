# ESP32-C3 蓝牙小键盘（C3-Keypad）

**中文** | [English](README.en.md)

用一块 ESP32-C3 小开发板 + 实体按键，做成 macOS 的蓝牙（BLE HID）键盘：
**回车、退格（长按连删）、复制 ⌘C、粘贴 ⌘V、空格、Ctrl+A、ESC**，外加一个**一键切换显示器输入源**的切屏键
和一颗 **WS2812 状态灯**（八键全彩）。配对一次，断电自动回连。

> 本仓库由实际装机调试沉淀而来，包含两个让"连接成功但按键没反应"这类问题
> 一击致命的坑及其修复，详见下文[关键修复](#关键修复为什么连接成功却打不了字)。

## 功能与接线

按键一脚接 GPIO、另一脚接 GND 即可，固件使用内部上拉，**无需任何电阻**：

| 按键 | GPIO | 功能 | 备注 |
|------|------|------|------|
| 键1 | GPIO4 | 回车 Enter | 单击一次回车 |
| 键2 | GPIO5 | 退格 Backspace | 单击删一字；**长按 350ms 后连删**（60ms/次） |
| 键3 | GPIO6 | 复制 ⌘C | **长按 = Ctrl+A**（截屏，350ms） |
| 键4 | GPIO7 | 粘贴 ⌘V | |
| 键5 | GPIO3 | 空格 Space | |
| 键6 | GPIO20 | **Ctrl+A**（截屏） | 按一下即发。注意：Mac 上全选是 ⌘A，Ctrl+A 不是 |
| 键7 | GPIO1 | **ESC** | 此脚原预留电池检测，已改作按键 |
| 键8 | GPIO10 | 切屏 F13 | 发送 F13 键码，由 Mac 端 Hammerspoon 接力切换显示器输入源，见[切屏键](#切屏键一键切换显示器输入源) |
| — | GPIO0 | WS2812 状态灯 | 灯效逻辑见[WS2812 状态灯](#ws2812-状态灯) |
| — | GPIO8 | 板载 LED | 低电平亮：**常亮 = 蓝牙已连接**，每次发送闪一下 |

去抖 25ms；未连接蓝牙时按键被忽略。

## 切屏键：一键切换显示器输入源

GPIO10 按键不直接控制显示器，而是给 Mac 发一个 **F13** 键码（普通键盘上不存在的键，
不会被系统或应用占用），由 Mac 端两层软件接力完成切换：

```
按键 → BLE 发 F13 → Hammerspoon 捕获 → switch-display.sh → m1ddc 切显示器输入源
```

- 切换脚本 [`mac/switch-display.sh`](mac/switch-display.sh)：读显示器当前输入源
  （USB-C=21 / HDMI=17），取反写回。三道保险：
  ① 读取/写入失败自动重试；
  ② 失败后用**序列号直连 DDC** 兜底（序列号由脚本启动时自动读取，多台显示器时可手动指定）——显示器切到 HDMI 后
  USB-C 的 DP 链路可能掉线，macOS 显示列表里暂时没有它，默认路径会报
  `Could not find a suitable external display`；
  ③ 每次按键先跑 `caffeinate -s -t 90`，盖住切换瞬间合盖 Mac 因"失去显示器"
  立即休眠的窗口。
- **失败兜底 = ESC**：脚本切换失败以退出码 1 结束，Hammerspoon 检测后向本机
  最前面的窗口注入 ESC。板子插哪台电脑都生效（不依赖 USB 串口）。
- **睡眠策略**（`mac/init.lua`）：外接显示器在 → 允许这台 Mac 睡眠；显示器
  不在（切到另一台）→ 挂 `PreventSystemSleep` 断言禁止睡眠——合盖 Mac 在
  失屏时睡着正是"切不回来"的元凶。更彻底的做法是
  `sudo pmset -a disablesleep 1`（Apple Silicon 可禁用含合盖在内的一切睡眠）。
- Hammerspoon 绑定（`~/.hammerspoon/init.lua`），触发后屏幕角落弹提示：

  ```lua
  hs.hotkey.bind({}, "f13", function()
    local out = hs.execute(os.getenv("HOME") .. "/bin/switch-display.sh 2>&1")
    hs.alert.show((out:gsub("[\r\n]+$", "")), 1.5)
  end)
  ```

> 排障实录：杜邦线虚接时 F13 会成串发出，表现为屏幕反复横跳到另一台电脑——
> 现象极像"中病毒"，先查按键线。

## WS2812 状态灯

GPIO0 接一颗 WS2812（VCC→5V/3V3，GND→GND，DIN→GPIO0），灯效全部非阻塞，不影响按键。
全局亮度上限 `RGB_MAX = 5`（0~255），一个数字控制所有灯效的峰值亮度。

**按键色：按下常亮，松开淡出 1.2s**——

| 按键 | 颜色 |
|------|------|
| 退格 | 红（长按连删期间保持常亮） |
| 回车 | 绿 |
| 空格 | 白 |
| 复制 ⌘C | 蓝 |
| 粘贴 ⌘V | 黄 |
| Ctrl+A | 品红 |
| ESC | 琥珀 |
| 切屏 | 青（按下）→ 紫（切到副屏）/ 青（回主屏） |

**待机呼吸：**

| 灯效 | 状态 |
|------|------|
| 蓝色慢呼吸（3s） | 已连接，待机 |
| 蓝色快呼吸（1.2s） | 蓝牙断开，等待回连 |
| 绿灯闪一下 | 回连成功瞬间 |

**静默总闸**：最后一次按键 10s 内，呼吸灯和连接绿灯一律不出现（淡出完即熄灭），
避免连续操作时呼吸蓝和按键色打架；满 10s 无按键，呼吸恢复。
蓝牙偶发闪断/回连触发的灯效同样被总闸拦住。

主/副屏颜色由 Mac 端脚本回传：`switch-display.sh` 切换成功后向板子的 USB 串口
写一个字符（`M`=主屏 / `S`=副屏），板子收到后改色淡出。板子插在别处供电时
收不到串口，自动退化为"按下即青色"。

> 低电量红灯、充电琥珀色两条灯效需要电池与充电检测电路，本板（SuperMini 类）没有，
> 暂未实现；电池电压检测脚原预留 GPIO1，现已改作 ESC 键，电池方案落地时另议。

## 自动睡眠（省电）

**30 分钟无按键活动 → 自动进入深度睡眠**：WS2812 和板载 LED 全灭、BLE 断开、USB 串口消失，
功耗降到微安级（电池供电过夜不再耗光）。

**唤醒：按「回车 / 空格 / 退格」任意一个键**——板子复位重启，蓝牙几秒内自动回连，灯效恢复。

> 硬件限制：ESP32-C3 的深度睡眠只有 GPIO0~5 支持 RTC 唤醒，因此唤醒键是回车(4)、空格(3)、退格(5)；
> **切屏(10)、Ctrl+A(20)、ESC(1) 在深睡时按了唤不醒**——先按回车唤醒，再正常使用。
> 唤醒后的第一次按键若恰逢蓝牙回连中会被忽略，再按一次即可。

## 为什么是蓝牙而不是 USB？

ESP32-C3 的原生 USB 是**固定功能**的 USB 串口/JTAG 控制器，**没有可编程 USB OTG**，
无法模拟 USB HID 键盘（`USBHIDKeyboard` 被 `SOC_USB_OTG_SUPPORTED` 编译排除，
只有 ESP32-S2/S3 支持）。所以 C3 做键盘的唯一路径是 **BLE**。

## 关键修复：为什么"连接成功却打不了字"？

在 ESP32-C3/S3 上做 BLE HID，大概率会踩中这个坑：

- Mac 蓝牙设置显示**已连接**、板子 LED 常亮
- 固件日志显示每个按键都在正常发送
- 但 Mac 上**什么都没发生**
- 串口日志反复出现 `E (xxx) BT_BTM: BTM_GetSecurityFlags false`

根因：C3/S3 的 Bluedroid 蓝牙栈存在 SMP 配对 bug
（[espressif/arduino-esp32#7364](https://github.com/espressif/arduino-esp32/issues/7364)），
任何要求 **SC（Secure Connections）** 的配对模式都会握手失败，链路永远不加密，
macOS 按规范静默丢弃未加密的 HID 报文。

修复：把配对模式改为**纯绑定**（Just Works，不要求 SC/MITM）。
本仓库 `lib/ESP32-BLE-Keyboard/` 已打好补丁（详见 [lib 的补丁说明](lib/ESP32-BLE-Keyboard/PATCHES.md)）：

```c
pSecurity->setAuthenticationMode(ESP_LE_AUTH_BOND);
```

该修法在 Android / iOS / Windows / macOS 上均验证通过
（[T-vK/ESP32-BLE-Keyboard#169](https://github.com/T-vK/ESP32-BLE-Keyboard/issues/169)）。

## 编译与烧录

### arduino-cli（推荐，本仓库即按此验证）

```bash
~/bin/arduino-cli compile \
  --fqbn esp32:esp32:esp32c3:CDCOnBoot=cdc \
  --library ./lib/ESP32-BLE-Keyboard \
  --upload -p /dev/cu.usbmodemXXXX \
  ./firmware/hid-keypad
```

要点：

- `CDCOnBoot=cdc` **必须带**：否则 `Serial` 输出走 GPIO20/21 硬件串口，USB 口完全静默
- `upload` 子命令不认 `--library`，请用 `compile --upload` 合并执行
- **正常重刷不要 `erase_flash`**：配对密钥（bond）存在 NVS 里，重刷后自动回连；
  只有配对彻底坏掉才擦全片（擦完需在 Mac 上"忽略此设备"后重新配对）

### Arduino IDE

1. 把 `lib/ESP32-BLE-Keyboard/` 整个目录拷到 `文档/Arduino/libraries/`
2. 开发板选 **ESP32C3 Dev Module**，`USB CDC On Boot` 选 **Enabled**
3. 打开 `firmware/hid-keypad/hid-keypad.ino`，上传

## 排障

| 症状 | 处理 |
|------|------|
| 蓝牙已连接但按键没反应 | 串口日志看有无 `BTM_GetSecurityFlags false` → 有 = SC 配对 bug，确认补丁在位后**删除配对重配**（三清：`erase_flash` → 重刷 → Mac 忽略设备 → 重连） |
| 串口完全没输出 | 忘了 `CDCOnBoot=cdc` |
| 按键 LED 不闪、串口无触发日志 | 接线问题；用杜邦线把 GPIO 短接 GND 模拟按键验证 |
| 复位后找不到串口 | C3 复位会重枚举 USB，设备号可能 +1，重新 `ls /dev/cu.usbmodem*` |
| 从 HDMI 切不回 USB-C | 显示器切走后 USB-C 的 DP 链路会掉线，macOS 暂时找不到显示器，m1ddc 报 "Could not find a suitable external display"；脚本已内置"默认路径失败 → 序列号直连"兜底（序列号自动获取，无需手改；多台显示器时在 `mac/switch-display.sh` 里指定 `SER`） |
| Mac 睡眠唤醒后几秒没反应 | BLE 重连延迟，属正常；按一下按键即可唤醒链路 |

## 目录结构

```
├── firmware/hid-keypad/hid-keypad.ino   # 固件源码（含接线注释）
├── lib/ESP32-BLE-Keyboard/              # T-vK BLE 键盘库 + C3/核心3.x 兼容补丁
│   ├── BleKeyboard.cpp / .h
│   └── PATCHES.md                       # 相对上游的改动说明
├── mac/switch-display.sh                # 第 5 键的 Mac 端切换脚本（m1ddc + 序列号兜底）
├── mac/init.lua                         # Hammerspoon 配置（热键/ESC 兜底/睡眠策略）
└── LICENSE
```

## 致谢

- [T-vK/ESP32-BLE-Keyboard](https://github.com/T-vK/ESP32-BLE-Keyboard)（MIT）—— 本仓库 `lib/` 基于它打补丁
- [espressif/arduino-esp32#7364](https://github.com/espressif/arduino-esp32/issues/7364) —— C3/S3 配对 bug 的完整讨论
- [T-vK/ESP32-BLE-Keyboard#169](https://github.com/T-vK/ESP32-BLE-Keyboard/issues/169) —— `ESP_LE_AUTH_BOND` 修法出处

## License

[MIT](LICENSE)
