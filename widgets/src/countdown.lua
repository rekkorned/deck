-- days since 1970-01-01 for a civil date (works without os.time)
local function days(y, m, d)
  if m <= 2 then y = y - 1 end
  local era = y // 400
  local yoe = y - era * 400
  local doy = (153 * (m + (m > 2 and -3 or 9)) + 2) // 5 + d - 1
  local doe = yoe * 365 + yoe // 4 - yoe // 100 + doy
  return era * 146097 + doe - 719468
end

function draw(g)
  local y, m, d = tostring(config.date):match("(%d+)-(%d+)-(%d+)")
  if not y then
    g.text(160, 90, "Set a date in the Deck app", { size = 14, color = C.gray, align = "center" })
    return
  end
  local t = time()
  local left = days(tonumber(y), tonumber(m), tonumber(d)) - days(t.year, t.month, t.day)
  g.icon("calendar", 28, 28, { color = C.purple })
  g.text(46, 34, config.title, { size = 17, maxw = 250 })
  if left > 0 then
    local w = g.text(18, 126, tostring(left), { size = 92 })
    g.text(28 + w, 126, left == 1 and "day" or "days", { size = 22, color = C.gray })
  elseif left == 0 then
    g.text(160, 110, "It's today!", { size = 34, align = "center" })
  else
    g.text(160, 110, "Done", { size = 34, color = C.gray, align = "center" })
  end
end
