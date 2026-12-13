# ESP32-C6-LCD-1.47 — One-Button Arcade & Real-Time Physics Bundle

[![Build & Deploy](https://github.com/AieatAssam/esp32c6-arcade-physics/actions/workflows/build-and-deploy.yml/badge.svg)](https://github.com/AieatAssam/esp32c6-arcade-physics/actions/workflows/build-and-deploy.yml)
[![ESP-IDF v6.1.1](https://img.shields.io/badge/ESP--IDF-v6.1.1-E7352C?logo=espressif&logoColor=white)](https://github.com/espressif/esp-idf/releases/tag/v6.1.1)
[![Web Flasher](https://img.shields.io/badge/Web_Flasher-GitHub_Pages-00ebff?logo=googlechrome&logoColor=black)](https://aieatassam.github.io/esp32c6-arcade-physics/)

An **8-in-1** visual showcase (**4 one-button arcade games** + **4 integer/fixed-point real-time physics simulations**) built with **ESP-IDF v6.1.1** for the **Waveshare ESP32-C6-LCD-1.47** (`320×172` rounded-corner ST7789 IPS LCD, single `BOOT` button, WS2812 RGB LED).

> **[Flash directly from your browser via USB →](https://aieatassam.github.io/esp32c6-arcade-physics/)** (Chrome / Edge desktop via ESP Web Tools)

![All 9 live hardware captures](captures/contact_sheet.png)

---

## Install in 10 Seconds

### Option A: Flash in Browser (No Toolchain Required)
1. Plug your **Waveshare ESP32-C6-LCD-1.47** into USB-C.
2. Open **[https://aieatassam.github.io/esp32c6-arcade-physics/](https://aieatassam.github.io/esp32c6-arcade-physics/)** in Chrome or Edge.
3. Click **Flash to ESP32-C6 via USB** and select the USB JTAG/serial debug unit port.
   *(If the port does not enter bootloader automatically, hold `BOOT`, tap `RESET`, and release `BOOT`.)*

### Option B: Flash Prebuilt Release Binary via `esptool`
Download `arcade_physics_esp32c6_merged.bin` from [GitHub Releases](https://github.com/AieatAssam/esp32c6-arcade-physics/releases/latest) and flash at offset `0x0`:

```bash
esptool --chip esp32c6 --port /dev/cu.usbmodem101 --baud 921600 --before usb-reset --after hard-reset write-flash 0x0 arcade_physics_esp32c6_merged.bin
```

---

## Live Hardware Benchmark & Modes

Measured directly on `ESP32-C6FH4` (`160 MHz` single-core RV32IMAC, no FPU) with ping-pong double-buffered SPI DMA (`dbl=1`, `140,780` bytes free heap):

| Mode | Measured FPS | Highlights |
|---|---:|---|
| **0. Carousel Launcher** | **36 FPS** | Spring-animated glassmorphic cards with live animated miniature previews & NVS trophy badges |
| **1. Cyber Flap** | **40 FPS** | 3-layer parallax neon skyline, crescent moon, pixel-art cyber-bird, curved ribbon trail, glowing gates |
| **2. Neon Dash** | **38 FPS** | OutRun retro sun, 3D perspective floor grid, 90°-spinning cube with double jump & boost pads |
| **3. Cave Thruster** | **39 FPS** | Bioluminescent crystal cavern, banked delta starship with plasma thruster flame & `+5` energy cores |
| **4. Orbit Sling** | **39 FPS** | 3D-lit planets, tilted Saturn rings, dashed gravity capture wells, tangent launch vector & combos |
| **5. Falling Sand** | **33 FPS** | `160×86` 11-element cellular automaton (sand, water, fire, steam, lava, growing vines, gunpowder, meteors) |
| **6. Fluid Vortex** | **32 FPS** | 2D Navier-Stokes solver with vorticity confinement, warm-started pressure, 6×6 bilinear SRAM LUT & 4 palettes |
| **7. Gravity Cosmos** | **38 FPS** | 220-body persistent-trail swarm (Binary Singularity, Murmuration Boids, Magnetic Dipole, Cosmic Pinball) |
| **8. Wave Tank** | **30 FPS** | `160×86` 2D wave PDE with specular caustics (Zen Rain Pond, Double-Slit, Phased Twin, Focal Ellipse) |

---

## One-Button Controls (`BOOT` on `GPIO 9`)

- **Carousel Launcher**
  - **Short Tap:** Advance to next card
  - **Hold (~0.55 s):** Launch selected game or simulation
- **Games (Persistent High Scores via NVS)**
  - **Cyber Flap:** Tap to flap through neon laser gates
  - **Neon Dash:** Tap to jump (brief hold boosts apex), tap mid-air for **double jump**
  - **Cave Thruster:** Hold to fire plasma thruster, release to glide; collect `+5` energy cores
  - **Orbit Sling:** Tap to release probe along tangent toward the next planet's gravity ring
  - *Game Over:* **Short Tap** = instant retry · **Hold (~0.6 s)** = return to Launcher
  - *Mid-game:* **Long Hold (~3.0 s)** = return to Launcher
- **Physics Simulations (Active Immediately on Entry)**
  - **Falling Sand:** **Tap** cycles events (`METEOR STRIKE`, `VOLCANO ERUPT`, `MONSOON RAIN`, `VINE BLOOM`, `POWDER BLAST`, `NEW TERRAIN`) · **Double-Tap** generates fresh terrain
  - **Fluid Vortex:** **Tap** injects swirl burst & cycles palettes · **Double-Tap** fires radial shockwave · **Brief Hold** boosts flow
  - **Gravity Cosmos:** **Tap** cycles regimes · **Double-Tap** triggers supernova scatter
  - **Wave Tank:** **Tap** cycles presets (`ZEN RAIN POND`, `DOUBLE-SLIT`, `PHASED TWIN`, `FOCAL ELLIPSE`) · **Double-Tap** cycles colormaps
  - *Exit to Launcher:* **Hold (~1.5 s)**

### USB Serial / Browser Remote Commands (`115200` baud)
`0` = Launcher · `1`–`8` = Direct mode launch · `n`/`p` = Next/Prev · `b`/Space = Button tap · `d` = Double-tap · `r` = Reset · `+`/`-` = Backlight ±10% · `s` = Status telemetry · `f` = Raw `320×172` RGB565 frame dump (used by [`tools/capture_frames.py`](tools/capture_frames.py)).

---

## Verified Hardware Pinout (Waveshare ESP32-C6-LCD-1.47)

| Peripheral | Pin / Config |
|---|---|
| MCU | `ESP32-C6FH4` (QFN32 rev v0.1), 160 MHz RV32IMAC, 4 MB Flash |
| ST7789 SPI2 | `MOSI = GPIO 6`, `SCLK = GPIO 7`, `CS = GPIO 14`, `DC = GPIO 15`, `RST = GPIO 21`, `40 MHz` DMA |
| Panel Init | `320×172`, `RGB` + `LITTLE` endian, gap `(0, 34)`, `swap_xy(true)`, `mirror(true, false)`, `invert_color(true)` |
| Backlight PWM | `GPIO 22` (LEDC 5 kHz, 10-bit) |
| microSD CS | `GPIO 4` (pulled HIGH to isolate shared SPI2 bus) |
| `BOOT` Button | `GPIO 9` (active-LOW with pull-up) |
| WS2812 RGB LED | `GPIO 8` (RMT 10 MHz) |

---

## Building From Source (ESP-IDF v6.1.1)

```bash
git clone https://github.com/AieatAssam/esp32c6-arcade-physics.git
cd esp32c6-arcade-physics

# Activate ESP-IDF v6.1.1
idf.py set-target esp32c6
idf.py build
idf.py merge-bin -o arcade_physics_esp32c6_merged.bin

# Flash merged image (or use @flash_args inside build/)
esptool --chip esp32c6 --port /dev/cu.usbmodem101 --baud 921600 --before usb-reset --after hard-reset write-flash 0x0 build/arcade_physics_esp32c6_merged.bin
```
