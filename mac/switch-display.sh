#!/bin/zsh
# 切换显示器输入源：USB-C(21) <-> HDMI(17)
# 触发者：C3-Keypad 的 GPIO10 按键（发 F13），由 Hammerspoon 捕获后调用
M1DDC=/opt/homebrew/bin/m1ddc
LOG="$HOME/.switch-display.log"
log() { echo "$(date '+%F %T') $*" >> "$LOG"; }

# 把当前屏幕状态回传给 C3-Keypad 的 WS2812 灯：'M'=主屏(青) 'S'=副屏(紫)
# 板子必须插在这台 Mac 的 USB 口上才有串口；插别处供电时此调用静默跳过
notify_board() {
  local port
  port=$(ls /dev/cu.usbmodem* 2>/dev/null | head -1)
  [ -n "$port" ] || return 0
  stty -f "$port" 115200 >/dev/null 2>&1
  printf "$1" > "$port" 2>/dev/null
}

# 刚切换完的一两秒内 DDC 读取可能报 no valid reply，重试几次
cur=""
for i in 1 2 3; do
  cur=$($M1DDC --read-wait 150 get input 2>/dev/null)
  [ -n "$cur" ] && break
  sleep 0.4
done

case "$cur" in
  21) $M1DDC set input 17 >/dev/null 2>&1 && echo "已切到 HDMI（另一台）"; log "trigger: 21 -> 17"; notify_board 'S' ;;
  17) $M1DDC set input 21 >/dev/null 2>&1 && echo "已切到 USB-C（这台 M1）"; log "trigger: 17 -> 21"; notify_board 'M' ;;
  *)  echo "读取输入源失败 (cur=$cur)"; log "trigger: read failed cur=$cur" ;;
esac
