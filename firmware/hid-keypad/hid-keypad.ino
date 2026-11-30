/*
 * ESP32-C3 四键 BLE HID 键盘（macOS）
 *
 * 接线：每个按键一脚接 GPIO，另一脚接 GND（固件用内部上拉，无需电阻）
 *   GPIO4  回车 Enter          （单击一次回车）
 *   GPIO5  退格 Backspace      （单击删一个字符，长按连续删除）
 *   GPIO6  复制 Cmd+C
 *   GPIO7  粘贴 Cmd+V
 *   GPIO10 切屏 F13            （Mac 端 Hammerspoon 捕获后执行 m1ddc 切换显示器输入源）
 *
 * 蓝牙名称：C3-Keypad，Mac 配对一次，断电后自动回连
 * 板载 LED（GPIO8，低电平亮）：常亮=已连接，每次发送闪一下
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

BleKeyboard Keyboard("C3-Keypad", "Espressif", 100);

const int LED_PIN = 8;  // 板载 LED，低电平点亮

enum Func : uint8_t { FN_ENTER, FN_BACKSPACE, FN_COPY, FN_PASTE, FN_SWITCH };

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
    case FN_SWITCH:  // F13：Mac 端捕获后切显示器输入源
      Keyboard.press(KEY_F13);
      delay(15);
      Keyboard.releaseAll();
      break;
  }
  // 发送确认：LED 闪一下
  digitalWrite(LED_PIN, HIGH);
  delay(8);
  digitalWrite(LED_PIN, LOW);
}

void setup() {
  Serial.begin(115200);
  pinMode(LED_PIN, OUTPUT);
  digitalWrite(LED_PIN, HIGH);  // 未连接时常灭（低电平亮）
  for (auto &b : btns) pinMode(b.pin, INPUT_PULLUP);
  Keyboard.begin();
  Serial.println("BLE keypad ready: GPIO4=Enter GPIO5=Backspace(长按连删) GPIO6=Cmd+C GPIO7=Cmd+V GPIO10=F13切屏");
}

void loop() {
  static bool wasConnected = false;
  bool connected = Keyboard.isConnected();
  if (connected != wasConnected) {
    wasConnected = connected;
    Serial.println(connected ? "BLE connected" : "BLE disconnected");
    digitalWrite(LED_PIN, connected ? LOW : HIGH);  // 常亮=已连接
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
  delay(2);
}
