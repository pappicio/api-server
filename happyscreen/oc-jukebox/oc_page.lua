-- A page that a plugin of OpenCreator fills by itself: the same file in every page that uses it. The plugin signs up to
-- Moonraker as an agent and this asks it there: nothing goes through Klipper. What it answers:
--   buttons: {rev, items = {{id, kind, text, colour, confirm, ...}}, ...and all of state}
--   state:   {rev, line = {text, colour}, values = {id = value}, hidden = {ids}, status = {id = {text, colour}}}
-- Kinds, and their value: button (another text), switch (true or false), bar and slider (a number; min, max, format), text (the
-- text), graph (series = {{name, colour, format, and object, field, scale for a value of Klipper}}, min, max, span in seconds;
-- its value, if it is not Klipper's: one number for each series, false for none).
-- A switch made with "status" has next to it its text in "status" of the state.
-- "confirm" is a text: the button, or the switch when it goes off, then takes two taps.
local CONFIRM = 5  -- s, between the two

return function(plugin)
  local page = ui.page {title = plugin.name}
  local line = page:text {text = "Looking for " .. plugin.name .. "...", colour = "dim"}
  local open, asked, sent, rev = false, nil, 0, nil
  local rows, first, shown = {}, nil, {}  -- first: the one that was tapped once
  local grown = false  -- more rows than when the page was opened

  local ask

  local function say(text, colour)
    text, colour = text or "", colour or "dim"
    if shown.text ~= text or shown.colour ~= colour then
      shown = {text = text, colour = colour}
      line:set {text = text, colour = colour}
    end
  end

  local function show(row, value)
    if value == nil then
      return
    end
    if row.kind == "graph" then
      row.widget:set("push", value)
    elseif row.value ~= value then
      row.value = value
      row.widget:set((row.kind == "button" or row.kind == "text") and "text" or "value", value)
    end
  end

  -- A button that waits for its second tap says so itself: the line at the top may be out of sight.
  local function forget()
    local row = first
    first = nil
    if row and row.kind == "button" then
      row.widget:set("text", row.value or row.text)
    end
  end

  local function tapped(row, value)
    if row.kind == "switch" or row.kind == "slider" then
      row.value = value
    end
    if row.confirm and first ~= row and not (row.kind == "switch" and value) then
      forget()
      first = row
      if row.kind == "switch" then
        show(row, true)
      else
        row.widget:set("text", "Tap again to confirm")
      end
      say(row.confirm, "warning")
      after(CONFIRM, function()
        if first == row then
          forget()
          ask("state")
        end
      end)
      return
    end
    forget()
    say(row.text .. "...", "accent")
    ask("tap", {id = row.id, value = value})
  end

  local function place(items)
    for _, row in pairs(rows) do
      local all = row.box or row.widget
      all:remove()
    end
    rows, first, grown = {}, nil, true
    for _, item in ipairs(items) do
      local row = {id = item.id, kind = item.kind, text = item.text, confirm = item.confirm}
      if item.kind == "switch" then
        row.value = false
        row.box = item.status and page:row() or nil
        row.widget = (row.box or page):switch {text = item.text, value = false, on_change = function(_, on) tapped(row, on) end}
        if row.box then
          row.about, row.said = row.box:text {text = "", colour = "dim"}, {}
        end
      elseif item.kind == "bar" then
        row.value = 0
        row.widget = page:bar {text = item.text, value = 0, min = item.min, max = item.max, format = item.format or "%.0f%%",
                               colour = item.colour}
      elseif item.kind == "slider" then
        row.widget = page:slider {text = item.text, value = item.min or 0, min = item.min, max = item.max, format = item.format or "%.0f",
                                  on_change = function(_, value) tapped(row, value) end}
      elseif item.kind == "text" then
        row.widget = page:text {text = "", colour = item.colour}
      elseif item.kind == "graph" then
        row.widget = page:graph {series = item.series, min = item.min, max = item.max, span = item.span, height = item.height}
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
      if first ~= row then
        show(row, (state.values or {})[id])
      end
      local now = row.about and (state.status or {})[id]
      if now and (row.said.text ~= now.text or row.said.colour ~= now.colour) then
        row.said = now
        row.about:set {text = now.text, colour = now.colour}
      end
      if (row.hidden or false) ~= (hidden[id] or false) then
        row.hidden = hidden[id] or false
        local all = row.box or row.widget
        all:set("hidden", row.hidden)
        grown = grown or not row.hidden
      end
    end
    if grown and open then  -- the screen looks if a page has to scroll only when it opens
      page:close()
      page:open()
    end
    grown = false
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
        wrong = type(wrong) == "string" and wrong ~= "" and wrong
        if method == "tap" and wrong then
          ui.notify(wrong, true)
        end
        say(method == "tap" and wrong or plugin.name .. " is not answering", "warning")
        return
      end
      if state.items then
        rev = state.rev
        place(state.items)
      end
      draw(state)
      if method == "tap" and state.line and state.line.colour == "danger" then
        ui.notify(state.line.text, true)  -- the line may be out of sight
      end
      if state.rev ~= rev then
        ask("buttons")
      end
    end)
  end

  ui.tile {id = plugin.agent, title = plugin.name, icon = plugin.icon, colour = plugin.colour, page = page}
  page:set {
    on_open = function() open = true; forget(); ask("state", {opened = true}) end,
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
