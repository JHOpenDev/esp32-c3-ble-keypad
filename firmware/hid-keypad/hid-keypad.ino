/*
 * ESP32-C3 五键 BLE HID 键盘 + WS2812 状态灯（macOS）
 *
 * 接线：每个按键一脚接 GPIO，另一脚接 GND（固件用内部上拉，无需电阻）
 *   GPIO4  回车 Enter          （单击一次回车）
 *   GPIO5  退格 Backspace      （单击删一个字符，长按连续删除）
 *   GPIO6  复制 Cmd+C
 *   GPIO7  粘贴 Cmd+V
 *   GPIO3  空格 Space
 *   GPIO20 Ctrl+A（截屏，按一下即发，品红）
 *   GPIO1  ESC（琥珀；此脚原预留电池检测，现已改作按键，电池方案落地时另议）
 *   GPIO10 切屏 F13            （Mac 端 Hammerspoon 捕获后执行 m1ddc 切换显示器输入源）
 *   （GPIO1 留给以后的电池电压检测 ADC；GPIO2/9 是 strapping 脚不要接键）
 *   GPIO0  WS2812 灯 DIN       （VCC→5V/3V3，GND→GND，一颗灯电流很小）
 *
 * 蓝牙名称：C3-Keypad，Mac 配对一次，断电后自动回连
 *
 * WS2812 灯效（非阻塞状态机）：
 *   蓝色慢呼吸(3s)      通电待机、蓝牙已连接——"我活着，在工作"
 *   蓝色快呼吸(1.2s)    蓝牙断开，等待回连
 *   绿灯闪一下          回连成功瞬间（随后回到慢呼吸）
 *   按下即常亮、松开淡出 1.2s（按住一直亮）：
 *   红色   退格键       绿色   回车键       白色   空格键
 *   蓝色   复制键 ⌘C    黄色   粘贴键 ⌘V    品红   Ctrl+A 键（GPIO20 或复制键长按）
 *   切屏失败兜底        Mac 端脚本切换失败时经串口回传 'E'，板子补发 ESC
 *                       （打给本机最前面的窗口）
 *   按键后 10s 内呼吸灯不介入（淡出完即熄灭），最后一次按键满 10s 后呼吸恢复
 *   —— 避免连续按键时呼吸蓝和按键彩互相打架
 *   青色淡出 1.2s       按下切屏键（按下即亮，"指令已发"）
 *   青色/紫色 淡出 1.2s 切屏脚本执行完毕：青色=主屏(USB-C)，紫色=副屏(HDMI)
 *                       —— 由 Mac 端 switch-display.sh 通过 USB 串口回传
 *                          'M'(主屏) / 'S'(副屏)；板子插在别处供电时收不到，
 *                          只保留按下时的青色反馈
 *
 * 注意：
 * - C3 的 USB 口只能当串口用（无 USB HID），所以走 BLE
 * - 库里配对模式必须是 ESP_LE_AUTH_BOND（纯绑定）：C3 的 Bluedroid 对
 *   SC/MITM 模式有 bug，链路不加密导致 Mac 静默丢按键
 *   （见 arduino-esp32#7364、T-vK/ESP32-BLE-Keyboard#169）
 * - 重刷固件时不要 erase_flash，否则配对丢失需要重新配对
 *
 * 烧录：arduino-cli compile --fqbn esp32:esp32:esp32c3:CDCOnBoot=cdc
 *       --library ESP32-BLE-Keyboard-master --upload -p /dev/cu.usbmodemXXXX
 */

#include <BleKeyboard.h>
#include <Adafruit_NeoPixel.h>
#include <esp_sleep.h>

// Arduino 预处理器会把自动生成的函数原型插到文件头部，
// 枚举必须放在所有函数之前，否则 sendFunc(Func) 找不到类型
enum Func : uint8_t { FN_ENTER, FN_BACKSPACE, FN_COPY, FN_PASTE, FN_SPACE, FN_SELECT_ALL, FN_ESC, FN_SWITCH };

BleKeyboard Keyboard("C3-Keypad", "Espressif", 100);

const int LED_PIN = 8;  // 板载 LED，低电平点亮（保留：常亮=已连接，发送闪一下）

// ---- WS2812 ----
const int    RGB_PIN   = 0;
const int    RGB_COUNT = 1;
const uint8_t RGB_MAX  = 5;   // 全局亮度上限（0~255）：WS2812 很亮，呼吸/淡出的峰值都压到这里

Adafruit_NeoPixel rgb(RGB_COUNT, RGB_PIN, NEO_GRB + NEO_KHZ800);

const uint32_t C_BLUE  = 0x0000FF;  // (0, 0, 255)  比例基准，实际输出乘系数
const uint32_t C_GREEN = 0x00FF28;
const uint32_t C_CYAN  = 0x00FFFF;  // 主屏
const uint32_t C_PURPLE = 0xB414FF; // 副屏

enum RgbMode : uint8_t { RGB_OFF, RGB_BREATHE, RGB_FLASH, RGB_FADE, RGB_SOLID };
RgbMode  rgbMode  = RGB_BREATHE;  // 上电未连接：蓝色呼吸
uint32_t rgbColor = 0;            // FLASH/FADE 的基准色
uint32_t rgbAt    = 0;            // 当前动效开始时刻
bool     bleOn    = false;

const uint32_t RGB_FLASH_MS      = 150;  // 绿灯闪烁时长
const uint32_t RGB_FADE_MS       = 1200; // 反馈淡出时长
const uint32_t RGB_BREATH_SLOW_MS = 3000; // 待机呼吸周期（已连接）
const uint32_t RGB_BREATH_FAST_MS = 1200; // 断连呼吸周期
const uint32_t RGB_QUIET_MS       = 10000; // 按键后静默期：最后一次按键满 10s 呼吸才恢复
uint32_t rgbBreathMs = RGB_BREATH_FAST_MS; // 上电未连接：快呼吸
uint32_t lastKeyAt    = 0;                 // 最近一次按键淡出的开始时刻

// 把基准色乘上 0~255 的亮度系数后输出，全局峰值封顶在 RGB_MAX
void showScaled(uint32_t color, uint8_t scale) {
  uint8_t eff = (uint16_t)scale * RGB_MAX / 255;
  rgb.setPixelColor(0, rgb.Color(((color >> 16) & 0xFF) * eff / 255,
                                 ((color >> 8)  & 0xFF) * eff / 255,
                                 ( color        & 0xFF) * eff / 255));
  rgb.show();
}

void rgbStartBreathe() { rgbMode = RGB_BREATHE; }
void rgbStartFlash(uint32_t color) { rgbMode = RGB_FLASH; rgbColor = color; rgbAt = millis(); }
void rgbStartFade(uint32_t color)   { rgbMode = RGB_FADE;  rgbColor = color; rgbAt = millis(); lastKeyAt = rgbAt; }
void rgbStartSolid(uint32_t color)  { rgbMode = RGB_SOLID; rgbColor = color; lastKeyAt = millis(); }
void rgbOff() { rgbMode = RGB_OFF; rgb.setPixelColor(0, 0); rgb.show(); }

// 每 15ms 刷新一次灯效（非阻塞）
void rgbUpdate(uint32_t now) {
  static uint32_t last = 0;
  if (now - last < 15) return;
  last = now;

  // 总闸：最后一次按键 10s 内为静默期，期间只允许按键色/熄灭，
  // 呼吸和连接绿灯（含蓝牙闪断触发的那批）一律不出现
  bool quiet = (now - lastKeyAt < RGB_QUIET_MS);

  switch (rgbMode) {
    case RGB_OFF:
      if (!quiet) rgbStartBreathe();
      break;
    case RGB_BREATHE: {
      if (quiet) {  // 静默期把呼吸压掉
        rgb.setPixelColor(0, 0);
        rgb.show();
        break;
      }
      // 正弦半波呼吸，s^2 让两端更柔
      float phase = (float)(now % rgbBreathMs) / rgbBreathMs;
      float s = sin(phase * PI);          // 0→1→0
      showScaled(C_BLUE, (uint8_t)(s * s * 255));
      break;
    }
    case RGB_FLASH:
      if (quiet) { rgbMode = RGB_BREATHE; break; }  // 静默期里连绿灯都省了
      if (now - rgbAt < RGB_FLASH_MS) {
        showScaled(rgbColor, 255);
      } else {
        rgbStartBreathe();
      }
      break;
    case RGB_SOLID:  // 按住期间常亮，松开时由按键释放逻辑转入淡出
      showScaled(rgbColor, 255);
      break;
    case RGB_FADE: {
      uint32_t gone = now - rgbAt;
      if (gone < RGB_FADE_MS) {
        showScaled(rgbColor, 255 - (uint8_t)(gone * 255 / RGB_FADE_MS));
      } else {
        // 淡出完毕：静默期内熄灭，静默期满由 OFF→BREATHE 恢复呼吸
        (now - lastKeyAt < RGB_QUIET_MS) ? rgbOff() : rgbStartBreathe();
      }
      break;
    }
  }
}

struct Btn {
  uint8_t pin;
  Func fn;
  bool down;        // 去抖后的稳定状态
  bool raw;         // 上次原始采样
  uint32_t lastRaw; // 原始电平最后变化时刻（去抖）
  uint32_t pressAt; // 本次按下时刻
  uint32_t lastRep; // 上次连发时刻
  bool lpFired;     // 长按单发功能是否已触发
};

static Btn btns[] = {
    {4, FN_ENTER, false, true, 0, 0, 0, false},
    {5, FN_BACKSPACE, false, true, 0, 0, 0, false},
    {6, FN_COPY, false, true, 0, 0, 0, false},
    {7, FN_PASTE, false, true, 0, 0, 0, false},
    {3, FN_SPACE, false, true, 0, 0, 0, false},
    {20, FN_SELECT_ALL, false, true, 0, 0, 0, false},
    {1, FN_ESC, false, true, 0, 0, 0, false},
    {10, FN_SWITCH, false, true, 0, 0, 0, false},
};

const uint32_t DEBOUNCE_MS     = 25;  // 去抖
const uint32_t REPEAT_DELAY_MS = 350; // 退格长按：首次连发延迟
const uint32_t REPEAT_RATE_MS  = 60;  // 退格连发间隔
const uint32_t LP_SELECT_MS    = 350;  // 复制键长按：触发 Ctrl+A

// 自动睡眠：无按键活动超过此时长即进入深度睡眠（编译期可用 -DSLEEP_AFTER_MS=... 覆盖做测试）
#ifndef SLEEP_AFTER_MS
#define SLEEP_AFTER_MS (30UL * 60UL * 1000UL)  // 默认 30 分钟无按键入睡
#endif
// 唤醒：C3 无 ext0，用 ext1 + ANY_LOW——回车(4)/空格(3)/退格(5) 任一拉低即唤醒
// （深度睡眠仅 GPIO0~5 支持 RTC 唤醒，切屏(10)/Ctrl+A(20)/ESC(1) 唤不醒）
const uint64_t WAKE_MASK = (1ULL << 3) | (1ULL << 4) | (1ULL << 5);
uint32_t lastActivityAt = 0;

// 关灯进深度睡眠；唤醒 = 复位重启，BLE 自动回连（bond 在 NVS）
void goSleep() {
  rgbOff();
  digitalWrite(LED_PIN, HIGH);  // 板载 LED 灭
  Serial.println("idle -> deep sleep; press Enter/Space/Backspace to wake");
  Serial.flush();
  delay(50);
  // C3 无 ext0/ext1，用其专用 deep sleep GPIO 唤醒：回车(4)/空格(3)/退格(5) 任一拉低即唤醒
  esp_deep_sleep_enable_gpio_wakeup(WAKE_MASK, ESP_GPIO_WAKEUP_GPIO_LOW);
  esp_deep_sleep_start();
}

void sendFunc(Func f) {
  if (!Keyboard.isConnected()) return;  // 未连接时忽略
  switch (f) {
    case FN_ENTER:
      Keyboard.press(KEY_RETURN);
      delay(15);
      Keyboard.releaseAll();
      rgbStartSolid(0x00FF00);  // 绿
      break;
    case FN_BACKSPACE:
      Keyboard.press(KEY_BACKSPACE);
      delay(15);
      Keyboard.releaseAll();
      rgbStartSolid(0xFF0000);  // 红（长按连删时每次重发，保持常亮）
      break;
    case FN_COPY:
      Keyboard.press(KEY_LEFT_GUI);
      Keyboard.press('c');
      delay(30);
      Keyboard.releaseAll();
      rgbStartSolid(0x0080FF);  // 蓝
      break;
    case FN_PASTE:
      Keyboard.press(KEY_LEFT_GUI);
      Keyboard.press('v');
      delay(30);
      Keyboard.releaseAll();
      rgbStartSolid(0xFFFF00);  // 黄
      break;
    case FN_SELECT_ALL:  // GPIO20 独立键，或复制键长按触发：Ctrl+A（用户自定义=截屏）
      Keyboard.press(KEY_LEFT_CTRL);
      Keyboard.press('a');
      delay(30);
      Keyboard.releaseAll();
      rgbStartSolid(0xFF00FF);  // 品红
      break;
    case FN_ESC:  // GPIO1 独立 ESC 键
      Keyboard.press(KEY_ESC);
      delay(15);
      Keyboard.releaseAll();
      rgbStartSolid(0xFFA500);  // 琥珀
      break;
    case FN_SPACE:
      Keyboard.press(' ');
      delay(15);
      Keyboard.releaseAll();
      rgbStartSolid(0xFFFFFF);  // 白
      break;
    case FN_SWITCH:  // F13：Mac 端捕获后切显示器输入源
      Keyboard.press(KEY_F13);
      delay(15);
      Keyboard.releaseAll();
      rgbStartFade(C_CYAN);  // 按下即青色反馈；脚本随后回传 M/S 改为主/副屏色
      break;
  }
  // 发送确认：板载 LED 闪一下
  digitalWrite(LED_PIN, HIGH);
  delay(8);
  digitalWrite(LED_PIN, LOW);
}

void setup() {
  Serial.begin(115200);
  pinMode(LED_PIN, OUTPUT);
  digitalWrite(LED_PIN, HIGH);  // 未连接时常灭（低电平亮）
  for (auto &b : btns) pinMode(b.pin, INPUT_PULLUP);
  rgb.begin();
  rgbOff();  // 清掉上电瞬间数据线悬空可能产生的杂色
  Keyboard.begin();
  lastActivityAt = millis();
  Serial.println("BLE keypad ready: GPIO4=Enter(唤醒键) GPIO5=Backspace GPIO6=Cmd+C(长按Ctrl+A) GPIO7=Cmd+V GPIO3=Space(唤醒键) GPIO20=Ctrl+A GPIO1=ESC GPIO10=F13切屏 GPIO0=WS2812");
}

void loop() {
  static bool wasConnected = false;
  bool connected = Keyboard.isConnected();
  if (connected != wasConnected) {
    wasConnected = connected;
    bleOn = connected;
    Serial.println(connected ? "BLE connected" : "BLE disconnected");
    digitalWrite(LED_PIN, connected ? LOW : HIGH);  // 常亮=已连接
    if (connected) {
      rgbBreathMs = RGB_BREATH_SLOW_MS;  // 回连：回到慢呼吸
      rgbStartFlash(C_GREEN);            // 绿灯闪一下作为连接确认
    } else {
      rgbBreathMs = RGB_BREATH_FAST_MS;  // 断连：快呼吸提醒
      rgbStartBreathe();
    }
  }

  // Mac 端切屏脚本回传：'M'=主屏(USB-C) 'S'=副屏(HDMI) 'E'=切换失败→补发 ESC
  while (Serial.available()) {
    char c = Serial.read();
    if (c == 'M') rgbStartFade(C_CYAN);
    else if (c == 'S') rgbStartFade(C_PURPLE);
    else if (c == 'E') {
      Keyboard.press(KEY_ESC);
      delay(15);
      Keyboard.releaseAll();
    }
  }

  uint32_t now = millis();
  for (auto &b : btns) {
    bool raw = (digitalRead(b.pin) == LOW);
    if (raw != b.raw) {
      b.raw = raw;
      b.lastRaw = now;
    }
    // 电平稳定超过去抖窗口才承认状态变化
    if (now - b.lastRaw > DEBOUNCE_MS && raw != b.down) {
      b.down = raw;
      lastActivityAt = now;  // 任何物理按键活动（不论 BLE 是否连接）都刷新睡眠计时
      if (b.down) {  // 刚按下：立即触发
        b.pressAt = now;
        b.lastRep = now;
        b.lpFired = false;
        sendFunc(b.fn);
      } else if (rgbMode == RGB_SOLID) {
        rgbStartFade(rgbColor);  // 松开：从当前颜色开始淡出
      }
    }
    // 复制键长按：Ctrl+A（单击仍是 ⌘C，互不影响）
    if (b.down && b.fn == FN_COPY && !b.lpFired &&
        now - b.pressAt > LP_SELECT_MS) {
      b.lpFired = true;
      sendFunc(FN_SELECT_ALL);
    }
    // 退格长按连续删除
    if (b.down && b.fn == FN_BACKSPACE &&
        now - b.pressAt > REPEAT_DELAY_MS &&
        now - b.lastRep >= REPEAT_RATE_MS) {
      b.lastRep = now;
      sendFunc(FN_BACKSPACE);
    }
  }
  rgbUpdate(now);
  if (now - lastActivityAt >= SLEEP_AFTER_MS) goSleep();
  delay(2);
}
