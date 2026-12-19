# Deck app format

A Deck app is one JSON file with the extension `.deckapp`. It runs **on the Deck itself** (an ESP32‑S3 with a 320×170 color display, WiFi, two buttons), so it keeps working when the computer is off. The logic is written in **Lua 5.4**.

## File

```json
{
  "deck": 1,
  "id": "bitcoin",                 // a-z 0-9 - _ (max 28), unique
  "name": "Bitcoin",
  "version": "1.0.0",
  "author": "Your name",
  "description": "One sentence shown in the app.",
  "icon": "bitcoin",               // one of the icon names below
  "color": "#F7931A",              // accent color of the app tile
  "interval": 120,                 // seconds between tick() calls (min 10)
  "settings": [                    // values the user fills in, available as config.<key>
    { "key": "currency", "label": "Currency", "type": "select", "options": ["usd", "eur"], "default": "usd" },
    { "key": "token", "label": "API token", "type": "secret" }     // types: text, secret, select, number
  ],
  "script": "-- Lua code, see below"
}
```

## Lua API

The script defines any of these functions:

| function | when |
|---|---|
| `setup()` | once after loading |
| `tick()` | right away, then every `interval` seconds (also while the widget isn't visible) |
| `draw(g)` | whenever the widget is on screen and needs repainting. Only draw here. |
| `button(kind)` | user held the bottom button while the widget is visible (`kind == "long"`) |

### Drawing (`g`, only inside `draw`)
Screen is `W`×`H` = 320×170, black background, origin top‑left. `y` of text is the **baseline**.
Colors are `0xRRGGBB` numbers or `"#RRGGBB"` strings. Palette: `C.white C.gray C.gray2 C.gray3 C.card C.black C.orange C.yellow C.green C.blue C.cyan C.pink C.red C.purple C.teal`.

- `g.fill(color)` · `g.gradient(topColor, bottomColor)` – background
- `g.text(x, y, str, {size=14, color=C.white, align="left"|"center"|"right", alpha=255, maxw=nil})` → width. Sizes: 12, 14, 17, 22, 34 (all text), 56 and 92 (**digits and `: . , - + / % ° $ €` only**). `maxw` cuts with "…".
- `g.measure(str, size)` → width
- `g.rect(x, y, w, h, {color, radius=0, alpha})`
- `g.circle(cx, cy, r, {color, alpha})`
- `g.ring(cx, cy, r, thickness, percent, {color, track})` – progress ring, starts at 12 o'clock
- `g.wedge(cx, cy, r, fromDeg, sweepDeg, {color, alpha})` – filled pie slice / cone; degrees clockwise from 12 o'clock
- `g.bar(x, y, w, h, percent, {color, track, radius})`
- `g.line(x1, y1, x2, y2, {color, width=2})`
- `g.spark(x, y, w, h, values, {color, width=2, fill=true})` – line chart of a number list
- `g.icon(name, cx, cy, {size=24|40, color})` – centered icon
- `g.weather(wmoCode, isDay, cx, cy, size)` – weather glyph, size 0 (small), 1, 2 (large)
- `g.animate()` – call during draw to get the next frame (~60 fps) for animations; otherwise the screen redraws only after tick/callbacks

### Network (asynchronous – never blocks)
- `http.get(url, [{headers={...}}], function(status, body) ... end)`
- `http.post(url, body, [{headers={...}}], function(status, body) ... end)`
  HTTPS works. `status` is the HTTP code, or `-1` on network errors (then `body` is the error text). Max 256 kB responses, 6 requests in flight per widget.
- `imap.check({host, port=993, user, pass, mailbox="INBOX"}, function(ok, r) end)` – `r = {unseen=, from=, subject=}` of the newest unread mail, or the error text when `ok` is false. Use an app password.
- `json.decode(str)` → table (or `nil, err`) · `json.encode(table)` → string

### Other
- `config.<key>` – user settings (strings unless the default is a number)
- `store.get(key, [default])` / `store.set(key, value)` – small persistent values (survive reboots)
- `time()` → `{year, month, day, hour, min, sec, wday (0=Sunday), epoch, valid}` (local time)
- `millis()` – ms since boot
- `notify(text)` – brings this widget to the front and shows a toast (use for new mail, alerts…)
- `redraw()` – request a repaint · `log(text)` – debug log
- Standard Lua: `string`, `table`, `math`, `utf8`, `coroutine`. No `os`, `io`, `load`, `require`.

### PC audio
`audio()` → what the computer is playing, live (~25×/s), or `nil` until it arrives / when the Deck app isn't running:
`{l, r, peakL, peakR, corr, bands}` — `l`/`r` RMS level and `peakL`/`peakR` peak (linear, 1.0 = 0 dBFS; dB = `20*math.log(v,10)`),
`corr` stereo phase correlation −1..1 (missing during silence), `bands` = 16 spectrum bands 30 Hz–16 kHz, each 0..1 (−72..0 dB),
`bandPan` = where each band sits (−1 left … +1 right), `bandCorr` = each band's phase correlation (+1 in phase … −1 out of phase).
Call it in `draw` together with `g.animate()`; the PC only streams while an app reads it. Use it for meters, visualizers, mastering tools — no HTTP helper needed.

### Icons
mail bell star heart github chart check warning calendar home bitcoin coins cloud sun moon music cpu wifi bolt thermometer car train airplane coffee rocket game twitch youtube timer clock user users chat trophy fire globe code package battery plug leaf drop wind eye heartbeat euro dollar trend-up trend-down play pause bus basketball soccer newspaper lightbulb door lock shield download upload server link bookmark gift cart tag flag

## Reliability rules (Deck is a small microcontroller — follow these strictly)
- **Network:** at most 1–2 requests per `tick()`, and `interval` of 30 s or more (60+ for most data). Never start a new request while the previous one hasn't answered — keep a `busy` flag. Never loop requests over a list (one per item): use one API call that returns everything, or spread items over ticks.
- **Responses must be small:** under ~32 KB. Use API parameters to limit fields/results. Bodies over 256 KB are refused. Don't poll big JSON lists (flight radars, full feeds).
- **Always handle failure:** `status` can be `-1` (offline, timeout, "device busy") or any HTTP error; keep showing the last good data and a short error, never `error()`.
- **No heavy work in `draw`:** draw runs every frame. Do parsing, sorting and math in the network callback or `tick`, store the result, and only draw it in `draw`.
- **Numbers:** guard divisions (`x / math.max(n, 1)`), never pass NaN/inf to `g.*` (it's an error).
- **Memory:** keep at most a few hundred values in tables; trim history arrays (e.g. last 60 points).
- An app that crashes Deck is turned off automatically until a new version is saved.

## Style guide (to look like the built-in apps)
- Header: icon at (28, 28) size 24 in the accent color, title at x=46 baseline 34, size 17. Right-aligned secondary info at x=302.
- One big number (size 34/56/92) as the hero, secondary text in `C.gray`, size 12–14.
- Margins 18 px left/right. Keep it calm: black background, one accent color.
- Always handle loading and error states in `draw` (e.g. "Loading…" centered in gray).
- Fetch in `tick`, store results in local variables, only read them in `draw`.

## Example

```lua
local price, err
function tick()
  http.get("https://api.coingecko.com/api/v3/simple/price?ids=bitcoin&vs_currencies=usd", function(status, body)
    if status ~= 200 then err = "Couldn't load (" .. status .. ")" return end
    price = json.decode(body).bitcoin.usd
    err = nil
  end)
end
function draw(g)
  g.icon("bitcoin", 28, 28, {color = 0xF7931A})
  g.text(46, 34, "Bitcoin", {size = 17})
  if not price then g.text(160, 100, err or "Loading…", {size = 14, color = C.gray, align = "center"}) return end
  g.text(18, 110, string.format("$%.0f", price), {size = 56})
end
```
