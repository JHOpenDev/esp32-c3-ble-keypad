#!/bin/zsh
# 切换显示器输入源：USB-C(21) <-> HDMI(17)
# 触发者：C3-Keypad 的 GPIO10 按键（发 F13），由 Hammerspoon 捕获后调用
M1DDC=/opt/homebrew/bin/m1ddc

# 刚切换完的一两秒内 DDC 读取可能报 no valid reply，重试几次
cur=""
for i in 1 2 3; do
  cur=$($M1DDC --read-wait 150 get input 2>/dev/null)
  [ -n "$cur" ] && break
  sleep 0.4
done

case "$cur" in
  21) $M1DDC set input 17 >/dev/null 2>&1 && echo "已切到 HDMI（另一台）" ;;
  17) $M1DDC set input 21 >/dev/null 2>&1 && echo "已切到 USB-C（这台 M1）" ;;
  *)  echo "读取输入源失败 (cur=$cur)" ;;
esac
