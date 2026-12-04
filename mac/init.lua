-- C3-Keypad GPIO10 按键 → F13 → 切换显示器输入源
-- 切换失败时注入 ESC（打给本机最前面的窗口），板子插哪台电脑都生效
require("hs.ipc")  -- 允许 /opt/homebrew/bin/hs 命令行通信

hs.hotkey.bind({}, "f13", function()
  print(os.date("%H:%M:%S") .. " F13 触发")
  local out, ok = hs.execute(os.getenv("HOME") .. "/bin/switch-display.sh 2>&1")
  out = (out:gsub("[\r\n]+$", ""))
  if not ok then
    hs.eventtap.keyStroke({}, "escape")  -- 需要辅助功能授权
    hs.alert.show(out .. " → 已发送 ESC", 1.5)
  else
    hs.alert.show(out, 1.5)
  end
end)

-- 睡眠策略（用户规则）：外接显示器在 → 允许睡眠；显示器不在（切到另一台）→ 禁止睡眠
-- 否则合盖的这台 Mac 会因"失去显示器"立刻睡着，导致切不回来
local function extPresent()
  for _, s in ipairs(hs.screen.allScreens()) do
    local n = s:name() or ""
    if n:find("U27U2P") then return true end
  end
  return false
end

local function applySleepPolicy()
  local present = extPresent()
  hs.caffeinate.set("system", not present)  -- 显示器不在 → 阻止系统睡眠
  print(("sleep policy: U27U2P present=%s, preventSleep=%s"):format(
    tostring(present), tostring(not present)))
end

screenWatcher = hs.screen.watcher.new(function()
  -- 布局变化后尽快应用（0.3s），并在 1.5s 后复查一次纠偏
  hs.timer.doAfter(0.3, applySleepPolicy)
  hs.timer.doAfter(1.5, applySleepPolicy)
end):start()

applySleepPolicy()

hs.alert.show("Hammerspoon 已加载：F13 = 切屏", 2)
