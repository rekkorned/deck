local price, change, hist, err

local SYMBOL = { usd = "$", eur = "€", czk = "Kč " }

function tick()
  local cur = config.currency or "usd"
  http.get("https://api.coingecko.com/api/v3/simple/price?ids=bitcoin&vs_currencies=" .. cur ..
           "&include_24hr_change=true", function(status, body)
    if status ~= 200 then err = "Couldn't load price (" .. status .. ")" return end
    local d = json.decode(body)
    price = d.bitcoin[cur]
    change = d.bitcoin[cur .. "_24h_change"] or 0
    err = nil
  end)
  http.get("https://api.coingecko.com/api/v3/coins/bitcoin/market_chart?vs_currency=" .. cur .. "&days=1",
    function(status, body)
      if status ~= 200 then return end
      local p = json.decode(body).prices
      hist = {}
      local step = math.max(1, #p // 60)
      for i = 1, #p, step do hist[#hist + 1] = p[i][2] end
    end)
end

local function thousands(n)
  local s = string.format("%.0f", n)
  return (s:reverse():gsub("(%d%d%d)", "%1,"):reverse():gsub("^,", ""))
end

function draw(g)
  g.icon("bitcoin", 28, 28, { color = 0xF7931A })
  g.text(46, 34, "Bitcoin", { size = 17 })
  if not price then
    g.text(160, 100, err or "Loading…", { size = 14, color = C.gray, align = "center" })
    return
  end
  local up = change >= 0
  local col = up and C.green or C.red
  g.text(302, 34, string.format("%s%.2f%%", up and "+" or "", change), { size = 17, color = col, align = "right" })
  g.text(18, 92, (SYMBOL[config.currency] or "") .. thousands(price), { size = 34 })
  if hist then g.spark(18, 110, 284, 50, hist, { color = col }) end
end
