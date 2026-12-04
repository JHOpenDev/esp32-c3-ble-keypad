#!/bin/zsh
# 切换显示器输入源：USB-C(21) <-> HDMI(17)
# 触发者：C3-Keypad 的 GPIO10 按键（发 F13），由 Hammerspoon 捕获后调用
#
# 关键坑：切到 HDMI 后，显示器会掐断 USB-C 的 DP 视频链路，macOS 的显示列表里
# 会暂时没有这台显示器，默认路径的 m1ddc 会报 "Could not find a suitable
# external display"。此时改用序列号直连 DDC 服务兜底。
M1DDC=/opt/homebrew/bin/m1ddc
# 显示器 EDID 序列号自动获取（取 display list all 里第一台显示器）；
# 有多台外接显示器时，可改成固定值：SER=你的显示器序列号
SER=$($M1DDC display list all 2>/dev/null | sed -n 's/.*(\([A-Za-z0-9]*\)).*/\1/p' | head -1)
LOG="$HOME/.switch-display.log"
log() { echo "$(date '+%F %T') $*" >> "$LOG"; }

# 切换窗口保护：显示器切走后这台 Mac（合盖）会因"失去显示器"立刻休眠，
# 导致切不回来。-s = 阻止系统睡眠（仅交流电下有效，本机常插电），90 秒后照旧。
caffeinate -s -t 90 >/dev/null 2>&1 &

# 把当前屏幕状态回传给 C3-Keypad 的 WS2812 灯：'M'=主屏(青) 'S'=副屏(紫)
notify_board() {
  local port
  port=$(ls /dev/cu.usbmodem* 2>/dev/null | head -1)
  [ -n "$port" ] || return 0
  stty -f "$port" 115200 >/dev/null 2>&1
  printf "$1" > "$port" 2>/dev/null
}

# 读取当前输入源：默认路径 → serial 直连兜底
read_cur() {
  local i cur
  for i in 1 2 3; do
    cur=$($M1DDC --read-wait 150 get input 2>/dev/null)
    [[ "$cur" =~ ^[0-9]+$ ]] && { echo "$cur"; return 0; }
    sleep 0.3
  done
  for i in 1 2 3; do
    cur=$($M1DDC --read-wait 150 display serial=$SER get input 2>/dev/null)
    [[ "$cur" =~ ^[0-9]+$ ]] && { echo "$cur"; return 0; }
    sleep 0.3
  done
  return 1
}

# 写输入源：同样带 serial 直连兜底
write_input() {
  $M1DDC set input $1 >/dev/null 2>&1 && return 0
  $M1DDC display serial=$SER set input $1 >/dev/null 2>&1 && return 0
  return 1
}

cur=$(read_cur)
if [ -z "$cur" ]; then
  echo "无法读取输入源"
  log "trigger: read failed"
  exit 1   # 失败退出码 → Hammerspoon 注入 ESC（不依赖板子插在哪）
fi

case "$cur" in
  21) if write_input 17; then
        echo "已切到 HDMI（另一台）"; notify_board 'S'; log "trigger: 21 -> 17"
        exit 0
      else
        echo "切换失败"; log "trigger: 21 -> 17 WRITE FAILED"
        exit 1
      fi ;;
  17) if write_input 21; then
        echo "已切到 USB-C（这台 M1）"; notify_board 'M'; log "trigger: 17 -> 21"
        exit 0
      else
        echo "切换失败"; log "trigger: 17 -> 21 WRITE FAILED"
        exit 1
      fi ;;
  *)  echo "未知输入源 ($cur)"; log "trigger: unknown cur=$cur"
      exit 1 ;;
esac
