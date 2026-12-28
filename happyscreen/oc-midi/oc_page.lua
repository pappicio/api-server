-- A page that a plugin of OpenCreator fills by itself: the same file in every page that uses it. The plugin signs up to
-- Moonraker as an agent and this asks it there: nothing goes through Klipper. What it answers:
--   buttons: {rev, items = {{id, kind = "button"|"switch"|"bar", text, colour, confirm}}, ...and all of state}
--   state:   {rev, line = {text, colour}, values = {id = value}, hidden = {ids}}
-- "confirm" is a text: the button, or the switch when it goes off, then takes two taps.
local CONFIRM = 5  -- s, between the two

return function(plugin)
  local page = ui.page {title = plugin.name}
  local line = page:text {text = "Looking for " .. plugin.name .. "...", colour = "dim"}
  local open, asked, sent, rev = false, nil, 0, nil
  local rows, first, shown = {}, nil, {}  -- first: the one that was tapped once

  local ask

  local function say(text, colour)
    text, colour = text or "", colour or "dim"
    if shown.text ~= text or shown.colour ~= colour then
      shown = {text = text, colour = colour}
      line:set {text = text, colour = colour}
    end
  end

  local function show(row, value)
    if value ~= nil and row.value ~= value then
      row.value = value
      row.widget:set("value", value)
    end
  end

  local function tapped(row, value)
    if row.kind == "switch" then
      row.value = value
    end
    if row.confirm and first ~= row and not (row.kind == "switch" and value) then
      first = row
      show(row, row.kind == "switch" or nil)
      say(row.confirm, "warning")
      after(CONFIRM, function()
        if first == row then
          first = nil
          ask("state")
        end
      end)
      return
    end
    first = nil
    say(row.text .. "...", "accent")
    ask("tap", {id = row.id, value = value})
  end

  local function place(items)
    for _, row in pairs(rows) do
      row.widget:remove()
    end
    rows, first = {}, nil
    for _, item in ipairs(items) do
      local row = {id = item.id, kind = item.kind, text = item.text, confirm = item.confirm}
      if item.kind == "switch" then
        row.value = false
        row.widget = page:switch {text = item.text, value = false, on_change = function(_, on) tapped(row, on) end}
      elseif item.kind == "bar" then
        row.value = 0
        row.widget = page:bar {text = item.text, value = 0, format = item.format or "%.0f%%", colour = item.colour}
      else
        row.widget = page:button {text = item.text, colour = item.colour, on_tap = function() tapped(row) end}
      end
      rows[item.id] = row
    end
  end

  local function draw(state)
    local hidden = {}
    for _, id in ipairs(state.hidden or {}) do
      hidden[id] = true
    end
    for id, row in pairs(rows) do
      if first ~= row and row.kind ~= "button" then
        show(row, (state.values or {})[id])
      end
      if (row.hidden or false) ~= (hidden[id] or false) then
        row.hidden = hidden[id] or false
        row.widget:set("hidden", row.hidden)
      end
    end
    if not first and state.line then
      say(state.line.text, state.line.colour)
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
    printer.call("server.extensions.request", {agent = plugin.agent, method = method, arguments = arguments or {}}, function(state, wrong)
      asked = nil
      if mine ~= sent then
        return  -- from before the last tap
      end
      if type(state) ~= "table" or not state.rev then
        wrong = type(wrong) == "table" and wrong.message or wrong
        say(method == "tap" and type(wrong) == "string" and wrong ~= "" and wrong or plugin.name .. " is not answering", "warning")
        return
      end
      if state.items then
        rev = state.rev
        place(state.items)
      end
      draw(state)
      if state.rev ~= rev then
        ask("buttons")
      end
    end)
  end

  ui.tile {id = plugin.agent, title = plugin.name, icon = plugin.icon, colour = plugin.colour, page = page}
  page:set {
    on_open = function() open = true; first = nil; ask("state", {opened = true}) end,
    on_close = function() open = false end,
  }
  -- only while it is open
  every(2, function()
    if open then
      ask("state")
    end
  end)
  ask("buttons")
end
