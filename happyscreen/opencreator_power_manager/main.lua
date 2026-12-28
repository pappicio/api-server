-- The devices of OpenCreator Power Manager on the touchscreen. It signs up to Moonraker as the agent "oc_power_manager" and
-- this page asks it there: nothing goes through Klipper. The API Server puts this page here and takes it away. Its rules
-- for switching off (no print, hotends cold) are the plugin's own; here an off takes two taps.
local CONFIRM = 5  -- s, between the two

local page = ui.page {title = "Power Manager"}
local line = page:text {text = "Looking for the devices...", colour = "dim"}
local open, asked, sent, version = false, nil, 0, nil
local rows, first = {}, nil  -- first: the device whose off was tapped once

local function say(text, colour)
  line:set {text = text, colour = colour or "dim"}
end

local ask

-- what the switch shows is what the device says, not what was tapped
local function show(row, on)
  if row.switch and row.on ~= on then
    row.on = on
    row.switch:set("value", on)
  end
end

local function draw(devices)
  local text, colour = "Off: tap twice", "dim"
  for _, device in ipairs(devices) do
    local row = rows[device.id]
    if row then
      row.busy = device.busy
      -- one that does not say how it is stays as it was tapped
      if not device.busy and first ~= device.id and device.state ~= "unknown" then
        show(row, device.state == "on")
      end
      if device.busy then
        text, colour = row.name .. ": wait...", "accent"
      elseif device.said ~= "" then
        text, colour = row.name .. ": " .. device.said, "danger"
      elseif device.state == "unknown" and colour == "dim" and row.switch then
        text = row.name .. ": it does not say if it is on"
      end
    end
  end
  if not first then
    say(text, colour)
  end
end

local function tapped(id, on)
  local row = rows[id]
  row.on = on
  if on or first == id then
    first = nil
    say(row.name .. (on and ": turning on..." or ": turning off..."), "accent")
    ask("switch", {id = id, on = on})
    return
  end
  first = id
  show(row, true)
  say("Tap " .. row.name .. " again to turn it off", "warning")
  after(CONFIRM, function()
    if first == id then
      first = nil
      ask("state")
    end
  end)
end

local function place(items)
  for _, row in pairs(rows) do
    row.widget:remove()
  end
  rows, first = {}, nil
  for _, item in ipairs(items) do
    local id, row = item.id, {name = item.text}
    if item.only == "" then
      row.switch = page:switch {text = item.text, value = false, on_change = function(_, on) tapped(id, on) end}
      row.on = false
    else
      -- one way only: it wakes a computer, or shuts one down
      local on = item.only == "on"
      row.button = page:button {text = item.text .. (on and ": turn on" or ": shut down"), on_tap = function() tapped(id, on) end}
    end
    row.widget = row.switch or row.button
    rows[id] = row
  end
end

function ask(method, arguments)
  if method == "state" and asked and os.time() - asked < 10 then
    return  -- still waiting for the answer before
  end
  if method ~= "state" then
    sent = sent + 1
  end
  local mine = sent
  asked = os.time()
  printer.call("server.extensions.request", {agent = "oc_power_manager", method = method, arguments = arguments or {}}, function(state)
    asked = nil
    if mine ~= sent then
      return  -- from before the last tap
    end
    if type(state) ~= "table" or not state.devices then
      say("Power Manager is not answering", "warning")
      return
    end
    if state.items then
      version = state.buttons
      place(state.items)
    end
    if #state.devices == 0 and not next(rows) then
      say("No devices yet: tick them in the page of Power Manager, in a browser", "warning")
    else
      draw(state.devices)
    end
    if state.buttons ~= version then
      ask("buttons")
    end
  end)
end

ui.tile {id = "power", title = "Power", icon = "power", colour = "success", page = page}

page:set {
  on_open = function() open = true; first = nil; ask("state", {opened = true}) end,
  on_close = function() open = false end,
}
-- only while it is open: closed, the devices are left alone
every(2, function()
  if open then
    ask("state")
  end
end)
ask("buttons")
