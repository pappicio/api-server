-- The WLED strip on the touchscreen. OC WLED signs up to Moonraker as the agent "oc_wled" and this page asks it there:
-- nothing goes through Klipper, so a print is never touched. Put here by oc-tunneled-wled, with the API Server.
local STATES = {
  idle = "Idle", heating = "Heating", ready = "Ready", printing = "Printing", paused = "Paused", complete = "Complete",
  cancelled = "Cancelled", cooldown = "Cooling down", error = "Error", klipper_wait = "Waiting for Klipper", klipper_ok = "Klipper ready",
}
local TESTS = {{"heating", "Heating"}, {"printing", "Printing"}, {"paused", "Paused"}, {"complete", "Complete"}}

local page = ui.page {title = "WLED"}
local line = page:text {text = "Looking for the strip...", colour = "dim"}
local power, level, tile
local open, asked, sent, seen = false, nil, 0, {}

-- only what has changed: a value set again would move what a finger holds
local function show(widget, key, value)
  local id = tostring(widget.id) .. key
  if seen[id] ~= value then
    seen[id] = value
    widget:set(key, value)
  end
end

local function draw(s, problem)
  local text, colour = nil, "dim"
  if not s then
    text, colour = problem, "warning"
  elseif not s.chosen then
    text, colour = "No WLED chosen yet: open the OC WLED page in a browser", "warning"
  elseif not s.enabled then
    text, colour = "OC WLED is switched off in its page", "warning"
  elseif not s.strip then
    text, colour = "The strip does not answer", "warning"
  else
    text = (s.testing and "Trying: " or "Now: ") .. (STATES[s.state] or tostring(s.state))
  end
  show(line, "text", text)
  show(line, "colour", colour)
  show(tile, "value", not s and "-" or not s.on and "Off" or s.strip and math.floor(s.brightness + 0.5) .. "%" or "No strip")
  if s then
    show(power, "value", s.on)
    show(level, "value", s.brightness)
  end
end

local function ask(method, arguments)
  if method == "state" and asked and os.time() - asked < 10 then
    return  -- still waiting for the answer before
  end
  if method ~= "state" then
    sent = sent + 1
  end
  local mine = sent
  asked = os.time()
  printer.call("server.extensions.request", {agent = "oc_wled", method = method, arguments = arguments or {}}, function(state, error)
    asked = nil
    if mine == sent then  -- not an answer from before the last tap
      draw(type(state) == "table" and state or nil, error and "OC WLED is not answering")
    end
  end)
end

power = page:switch {
  text = "Strip", value = false,
  on_change = function(self, on)
    seen[tostring(self.id) .. "value"] = on
    ask("power", {on = on})
  end,
}
level = page:slider {
  text = "Brightness", min = 1, max = 100, value = 50, format = "%.0f%%",
  on_change = function(self, value)
    seen[tostring(self.id) .. "value"] = value
    ask("brightness", {value = value})
  end,
}
page:text {text = "Try an effect for 10 seconds", colour = "dim"}
local row = page:row()
for _, test in ipairs(TESTS) do
  row:button {text = test[2], on_tap = function() ask("test", {state = test[1]}) end}
end

tile = ui.tile {id = "wled", title = "WLED", icon = "light", colour = "accent", page = page, value = "-"}

page:set {
  on_open = function() open = true; ask("state") end,
  on_close = function() open = false end,
}
local turn = 0
every(2, function()
  turn = turn + 1
  if open or turn % 5 == 0 then
    ask("state")
  end
end)
ask("state")
