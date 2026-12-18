local info, err

function tick()
  if not config.user or config.user == "" then err = "Add your email in the Deck app" return end
  imap.check({ host = config.host, port = tonumber(config.port) or 993, user = config.user, pass = config.password },
    function(ok, r)
      if not ok then err = r return end
      err = nil
      local before = store.get("unseen", 0)
      if r.unseen > before and r.from ~= "" then notify("New mail from " .. r.from) end
      store.set("unseen", r.unseen)
      info = r
    end)
end

function draw(g)
  g.icon("mail", 28, 28, { color = C.blue })
  g.text(46, 34, "Mail", { size = 17 })
  if err then
    g.text(160, 100, err, { size = 14, color = C.gray, align = "center", maxw = 290 })
    return
  end
  if not info then
    g.text(160, 100, "Checking…", { size = 14, color = C.gray, align = "center" })
    return
  end
  if info.unseen == 0 then
    g.icon("check", 160, 86, { size = 40, color = C.green })
    g.text(160, 136, "Inbox zero", { size = 17, align = "center" })
    return
  end
  local w = g.text(18, 104, tostring(info.unseen), { size = 56 })
  g.text(26 + w, 104, "unread", { size = 17, color = C.gray })
  g.text(18, 136, info.from, { size = 14, maxw = 284 })
  g.text(18, 156, info.subject, { size = 12, color = C.gray, maxw = 284 })
end
