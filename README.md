# Deck

Softvér pre LilyGO T-Display S3: vlastný firmvér s plynulým UI + appka pre Windows, ktorá dosku nainštaluje, pripojí k WiFi a posiela jej dáta z počítača.

## Čo vie
- **Hodiny** s dátumom a počasím, animované prepínanie číslic
- **Počasie** (Open-Meteo, bez API kľúča) s hodinovou predpoveďou
- **Výkon počítača** – CPU, GPU (NVIDIA), RAM v krúžkoch
- **Práve hrá** – Spotify, prehliadač, čokoľvek cez Windows media session, s obalom albumu
- Tlačidlá: krátko = ďalšia/predošlá appka · dlho horné = jas · dlho spodné v *Práve hrá* = play/pauza
- Appka: inštalácia cez USB priamo v okne, výber WiFi, živý náhľad displeja, aktualizácie cez WiFi, beží v lište

## Build
Dvojklik na `build.bat` → zbuilduje firmvér (PlatformIO), potom appku (Tauri) a otvorí priečinok s inštalátorom.
`dev.bat` spustí appku vo vývojovom režime. Výstup buildu je v `build.log`.

Potrebné: PlatformIO, Node.js, Rust, Visual Studio Build Tools (C++).

## Štruktúra
- `firmware/` – C++ (Arduino + LovyanGFX), vlastný AA renderer v `src/gfx`, appky v `src/ui`
- `firmware/sim/` – simulátor UI do PNG (g++), `tools/gen_assets.py` generuje fonty (Inter) a ikony (Phosphor)
- `app/` – Tauri 2 + Svelte 5; Rust backend v `src-tauri/src`

## Protokol
- WebSocket `ws://deck.local:81` – JSON správy `config`, `stats`, `media`, `nav`, `shot`, OTA; binárne rámce pre obal albumu (typ 1), OTA (2), snímku obrazovky (3)
- UDP 47811 – discovery (`DECK?`)
- USB sériová linka – riadky JSON (`info`, `scan`, `wifi`, `config`), odpovede s prefixom `@deck `

## Releases (GitHub)
Jeden príkaz: `npm run release` (1.4.0 → 1.4.1), `npm run release -- minor` (→ 1.5.0) alebo `npm run release -- 2.0.0`.

Skript zvýši verziu appky (a firmvéru, iba ak sa firmvér zmenil), commitne, otaguje a pushne. GitHub Actions potom zbuilduje firmvér, UI aj Windows inštalátor a vydá Release (`Deck_x.y.z_x64-setup.exe`, `ui.zip`, `deck-full.bin`, `deck-app.bin`, `manifest.json`). Appka si update nájde v **Device**:
- zmenilo sa len UI/firmvér → stiahne sa pár MB a appka sa reštartuje,
- zmenil sa Rust (`app/src-tauri`) → stiahne sa inštalátor, nainštaluje sa sám a Deck sa znova otvorí.

Workflow sa upravuje v `scripts/release-workflow.yml` (skript ho kopíruje do `.github/workflows`).

**Jednorazové nastavenie:** nový prázdny repozitár na GitHube (môže byť verejný – releasy sťahujú appky bez prihlásenia), potom v priečinku projektu:
```
git init -b main
git remote add origin https://github.com/<ty>/deck.git
git add -A && git commit -m "Deck"
git push -u origin main
npm run release -- 1.4.0
```
