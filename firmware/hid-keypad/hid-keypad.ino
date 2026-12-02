/*
 * ESP32-C3 五键 BLE HID 键盘 + WS2812 状态灯（macOS）
 *
 * 接线：每个按键一脚接 GPIO，另一脚接 GND（固件用内部上拉，无需电阻）
 *   GPIO4  回车 Enter          （单击一次回车）
 *   GPIO5  退格 Backspace      （单击删一个字符，长按连续删除）
 *   GPIO6  复制 Cmd+C
 *   GPIO7  粘贴 Cmd+V
 *   GPIO3  空格 Space
 *   GPIO10 切屏 F13            （Mac 端 Hammerspoon 捕获后执行 m1ddc 切换显示器输入源）
 *   （GPIO1 留给以后的电池电压检测 ADC；GPIO2/9 是 strapping 脚不要接键）
 *   GPIO0  WS2812 灯 DIN       （VCC→5V/3V3，GND→GND，一颗灯电流很小）
 *
 * 蓝牙名称：C3-Keypad，Mac 配对一次，断电后自动回连
 *
 * WS2812 灯效（非阻塞状态机）：
 *   蓝色慢呼吸          蓝牙未连接，等待回连
 *   绿灯闪一下后熄灭    蓝牙连接成功（熄灭省电）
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

// Arduino 预处理器会把自动生成的函数原型插到文件头部，
// 枚举必须放在所有函数之前，否则 sendFunc(Func) 找不到类型
enum Func : uint8_t { FN_ENTER, FN_BACKSPACE, FN_COPY, FN_PASTE, FN_SPACE, FN_SWITCH };

BleKeyboard Keyboard("C3-Keypad", "Espressif", 100);

const int LED_PIN = 8;  // 板载 LED，低电平点亮（保留：常亮=已连接，发送闪一下）

// ---- WS2812 ----
const int    RGB_PIN   = 0;
const int    RGB_COUNT = 1;
const uint8_t RGB_MAX  = 60;  // 全亮基准（0~255），WS2812 很亮，压低省电护眼

Adafruit_NeoPixel rgb(RGB_COUNT, RGB_PIN, NEO_GRB + NEO_KHZ800);

const uint32_t C_BLUE  = 0x0000FF;  // (0, 0, 255)  比例基准，实际输出乘系数
const uint32_t C_GREEN = 0x00FF28;
const uint32_t C_CYAN  = 0x00FFFF;  // 主屏
const uint32_t C_PURPLE = 0xB414FF; // 副屏

enum RgbMode : uint8_t { RGB_OFF, RGB_BREATHE, RGB_FLASH, RGB_FADE };
RgbMode  rgbMode  = RGB_BREATHE;  // 上电未连接：蓝色呼吸
uint32_t rgbColor = 0;            // FLASH/FADE 的基准色
uint32_t rgbAt    = 0;            // 当前动效开始时刻
bool     bleOn    = false;

const uint32_t RGB_FLASH_MS    = 150;   // 绿灯闪烁时长
const uint32_t RGB_FADE_MS     = 1200;  // 反馈淡出时长
const uint32_t RGB_BREATH_MS   = 3000;  // 呼吸周期

// 把基准色乘上 0~255 的亮度系数后输出
void showScaled(uint32_t color, uint8_t scale) {
  rgb.setPixelColor(0, rgb.Color(((color >> 16) & 0xFF) * scale / 255,
                                 ((color >> 8)  & 0xFF) * scale / 255,
                                 ( color        & 0xFF) * scale / 255));
  rgb.show();
}

void rgbStartBreathe() { rgbMode = RGB_BREATHE; }
void rgbStartFlash(uint32_t color) { rgbMode = RGB_FLASH; rgbColor = color; rgbAt = millis(); }
void rgbStartFade(uint32_t color)   { rgbMode = RGB_FADE;  rgbColor = color; rgbAt = millis(); }
void rgbOff() { rgbMode = RGB_OFF; rgb.setPixelColor(0, 0); rgb.show(); }

// 每 15ms 刷新一次灯效（非阻塞）
void rgbUpdate(uint32_t now) {
  static uint32_t last = 0;
  if (now - last < 15) return;
  last = now;

  switch (rgbMode) {
    case RGB_OFF:
      break;
    case RGB_BREATHE: {
      // 正弦半波呼吸，s^2 让两端更柔
      float phase = (float)(now % RGB_BREATH_MS) / RGB_BREATH_MS;
      float s = sin(phase * PI);          // 0→1→0
      showScaled(C_BLUE, (uint8_t)(s * s * 255));
      break;
    }
    case RGB_FLASH:
      if (now - rgbAt < RGB_FLASH_MS) {
        showScaled(rgbColor, 255);
      } else {
        bleOn ? rgbOff() : rgbStartBreathe();
      }
      break;
    case RGB_FADE: {
      uint32_t gone = now - rgbAt;
      if (gone < RGB_FADE_MS) {
        showScaled(rgbColor, 255 - (uint8_t)(gone * 255 / RGB_FADE_MS));
      } else {
        rgbOff();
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
};

static Btn btns[] = {
    {4, FN_ENTER, false, true, 0, 0, 0},
    {5, FN_BACKSPACE, false, true, 0, 0, 0},
    {6, FN_COPY, false, true, 0, 0, 0},
    {7, FN_PASTE, false, true, 0, 0, 0},
    {3, FN_SPACE, false, true, 0, 0, 0},
    {10, FN_SWITCH, false, true, 0, 0, 0},
};

const uint32_t DEBOUNCE_MS     = 25;  // 去抖
const uint32_t REPEAT_DELAY_MS = 350; // 退格长按：首次连发延迟
const uint32_t REPEAT_RATE_MS  = 60;  // 退格连发间隔

void sendFunc(Func f) {
  if (!Keyboard.isConnected()) return;  // 未连接时忽略
  switch (f) {
    case FN_ENTER:
      Keyboard.press(KEY_RETURN);
      delay(15);
      Keyboard.releaseAll();
      break;
    case FN_BACKSPACE:
      Keyboard.press(KEY_BACKSPACE);
      delay(15);
      Keyboard.releaseAll();
      break;
    case FN_COPY:
      Keyboard.press(KEY_LEFT_GUI);
      Keyboard.press('c');
      delay(30);
      Keyboard.releaseAll();
      break;
    case FN_PASTE:
      Keyboard.press(KEY_LEFT_GUI);
      Keyboard.press('v');
      delay(30);
      Keyboard.releaseAll();
      break;
    case FN_SPACE:
      Keyboard.press(' ');
      delay(15);
      Keyboard.releaseAll();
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
  Serial.println("BLE keypad ready: GPIO4=Enter GPIO5=Backspace GPIO6=Cmd+C GPIO7=Cmd+V GPIO3=Space GPIO10=F13切屏 GPIO0=WS2812");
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
      rgbStartFlash(C_GREEN);  // 绿灯闪一下后熄灭（未连接则回呼吸）
    } else {
      rgbStartBreathe();
    }
  }

  // Mac 端切屏脚本回传：'M'=主屏(USB-C) 'S'=副屏(HDMI)
  while (Serial.available()) {
    char c = Serial.read();
    if (c == 'M') rgbStartFade(C_CYAN);
    else if (c == 'S') rgbStartFade(C_PURPLE);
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
      if (b.down) {  // 刚按下：立即触发
        b.pressAt = now;
        b.lastRep = now;
        sendFunc(b.fn);
      }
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
  delay(2);
}
