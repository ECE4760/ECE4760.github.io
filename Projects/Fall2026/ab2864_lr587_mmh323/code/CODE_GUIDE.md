# Smart Thermal Bottle: firmware guide

ECE 5730 final project. A bottle base that heats or cools a water bottle with a Peltier module. A **Raspberry Pi Pico 2 (RP2350)** reads the water temperature, drives the Peltier through an H-bridge, shows everything on a small colour screen and takes input from a rotary knob or from a laptop over USB.

This guide explains how the code is put together so you can read it without running it first.

---

## 1. What’s in this folder

| File | Lines | What it is |
|---|---|---|
| `bottle_ui.c` | ~1,120 | **The whole program.** Peltier control, screen, knob, sensor loop, USB commands. |
| `firmware/ds18b20.c` / `ds18b20.h` | ~240 | Driver for the DS18B20 water-temperature probe (1-Wire protocol, written from scratch). |
| `firmware/font_glcd.c` | ~290 | A 5 × 7 pixel font table used to draw text on the screen. Data only. |
| `firmware/CMakeLists.txt`, `pico_sdk_import.cmake` | — | Build setup for the Pico SDK. |
| `pwm_combined_with_bottle_ui.uf2` | — | **Ready-built firmware.** Drag it onto the Pico to run it without compiling. |

Code written with an AI assistant is marked in the source with `BEGIN AI GENERATED CODE` / `END AI GENERATED CODE` comments and a timestamp, per the team’s rule.

---

## 2. The hardware it talks to

```
  Laptop ──USB (power + commands)──┐
                                   ▼
  DS18B20 probe ──GP26──► ┌──────────────────┐ ──GP0/GP1/GP2──► VNH5019 H-bridge ──► Peltier
  Rotary knob ──GP12/13─► │  Pico 2 (RP2350) │                        ▲
  Push button ──GP14────► │                  │ ──SPI──► ILI9340 screen │
                          └──────────────────┘                  12 V supply ──► fan
```

### Pin map

| Part | Signal | Pico pin | Notes |
|---|---|---|---|
| **H-bridge (VNH5019)** | INA / INB | GP0 / GP1 | Which way current flows = cool or heat |
| | PWM | GP2 | 10 kHz; duty = Peltier power % |
| | Enable sense | GP4 | Read-only, turned off in software (`TEC_USE_ENABLE_SENSE 0`) |
| **Fan** | PWM | GP6 | Set to 100 % at startup. The Sunon fan is 2-wire, so in practice it’s wired straight to 12 V |
| **Water probe (DS18B20)** | DQ | GP26 | 4.7 kΩ pull-up to 3.3 V |
| **Rotary knob** | A / B | GP12 / GP13 | Common leg to GND |
| **Push button** | SW | GP14 *(or any spare pin, see §6)* | Other leg to GND |
| **Screen (ILI9340, 240 × 320)** | SCK | GP19 | Driven by software SPI (see §5) |
| | MOSI / SDI | GP18 | |
| | CS | GP22 | |
| | D/C | GP20 | |
| | RESET | GP21 | |
| | LED (backlight) | GP16 | High = on |

---

## 3. How the program runs

There’s **no operating system and no threads**. `main()` sets everything up, then runs one loop forever, once every **5 ms**:

```c
while (true) {
    read any USB serial characters  → serial_input() → handle_serial_line()
    every 20 ms: input_poll()       → knob clicks + button
    sensor_poll()                   → DS18B20 state machine (never blocks)
    every 100 ms: model_step()      → decide COOLING / HEATING / READY
    tec_poll()                      → set H-bridge direction + PWM
    ui_draw()                       → redraw only what changed on screen
    every 1–2 s: print a status line to USB serial
    sleep until the next 5 ms tick
}
```

The only code that runs outside this loop is a small **interrupt** for the knob (`enc_irq`). It fires on every edge of the knob’s A/B wires and adds up quarter-steps, so no click is missed even while the loop is busy drawing.

Because every step is short and nothing waits, the screen, sensor and knob all stay responsive at the same time.

---

## 4. Reading the main file, section by section

The file is split by banner comments (`/* ===== ... ===== */`). In order:

| Section (search for the banner) | What it does |
|---|---|
| **Peltier / fan setup** (top, `PIN_TEC_INA` …) | `tec_init()` sets up GP0/GP1 as direction outputs and GP2 as 10 kHz PWM. `tec_apply(direction, duty)` is the **only** function that touches the H-bridge. When the direction changes it switches off, waits **500 ms** (`TEC_CHANGEOVER_MS`), then turns on the other way, so the bridge never flips instantly under load. `fan_init()` sets the fan to 100 %. |
| **display pins and driver** | Talks to the ILI9340 screen. `tft_write()` sends bytes, `tft_init()` sends the start-up command list (power settings, colour format, orientation). |
| **tiny graphics layer** | `fill_rect`, `draw_char`, `draw_text`: everything on screen is built from filled rectangles and the 5 × 7 font, scaled up. `put_text` only redraws text that changed, which stops flicker. |
| **bottle model + real sensor** | The program’s state: `mode`, `state`, `target_c`, `water_c`, `fault`. `sensor_poll()` reads the probe. `model_step()` is the thermostat (see §7). |
| **scripted demo** | Type `d` to loop through a scripted sequence of modes, targets and a fault screen. It only changes settings, never the real temperature. Any key stops it. |
| **screen** | `ui_static()` draws the fixed layout once; `ui_draw()` updates the state badge, big temperature, target, power bar and status line. |
| **rotary encoder + push switch** | Knob decoding, button debouncing, and the short-press / long-press actions (see §6). |
| **TEC control and USB commands** | `tec_poll()` turns the current mode into a direction and power. `handle_serial_line()` handles every typed command (see §8). |
| **pin finder tools** (`pf_…`, `btn_watch`, `tft_sck_scan`) | Bench-debugging commands used while the display and button wiring were being traced. Not needed for normal use (see §9). |
| `main()` | Setup in order: Peltier, fan, USB, screen, knob, then the loop above. |

---

## 5. The screen and “software SPI”

The screen normally uses the Pico’s built-in SPI hardware, which only works on certain pins. During assembly the wires were braided, and the data wire (MOSI) ended up on **GP18**, which the hardware can’t use for that job. Rather than re-crimp the cable, `tft_write()` now **bit-bangs** SPI: it sets the data pin, pulses the clock pin, and repeats for every bit, at about 10 MHz.

```c
for each byte:
    for each of 8 bits (most significant first):
        MOSI = bit
        SCK high, short wait, SCK low
```

It’s slower than hardware SPI, but this screen mostly redraws small numbers, so you can’t tell the difference. The clock pin is a variable (`tft_sck`) so it could be changed from the serial port while debugging.

---

## 6. The knob and the button

**Turning** (GP12/GP13): the interrupt `enc_irq` decodes the two signals with a 16-entry lookup table (a standard quadrature decoder). One physical click = 4 quarter-steps = **1 °F change in the target**. If a click ever moves it twice, change `ENC_QUARTERS_PER_DETENT` to 2. If clockwise lowers the target, set `ENC_DIR` to −1.

**Pressing:** the button is checked every 20 ms and must read the same twice in a row (debouncing).

| Action | Result |
|---|---|
| Short press | Mode: **OFF → COOL → HEAT → OFF** |
| Hold ~1 s | ON / OFF |
| Hold 5 s | Power-edit mode: short presses step the power 0 → 5 → 10 → 15 → 20 % |

**Any spare pin works as the button.** `BTN_PINS[]` lists GP14 plus every unused pin (GP15, GP5, GP8–11, GP27, GP28). All of them have pull-ups, and if *any* of them is pulled to ground, that counts as a press. Wire the button from whichever pin is convenient to GND; no code change needed.

---

## 7. Modes, states and the thermostat

Two separate ideas:

- **Mode** = what the user chose: `OFF`, `COOL`, `HEAT`, `AUTO`.
- **State** = what the bottle is actually doing: `STANDBY`, `READY`, `COOLING`, `HEATING`, `FAULT`. This is the big coloured badge on screen.

`model_step()` runs 10 times a second:

```
if a fault is active           → FAULT (Peltier off)
else if mode is OFF            → STANDBY
else compare water to target:
    water warmer than target + 0.5 °C and cooling allowed → COOLING
    water colder than target − 0.5 °C and heating allowed → HEATING
    otherwise                                             → READY
```

The **0.5 °C band** (`HYST_C`) stops it switching back and forth when the water sits right at the target. Once it starts cooling, it keeps going until it actually reaches the target.

**Typed `H` / `C`** work differently. They set a **manual override** that runs the Peltier in that direction at the chosen power no matter what the target is. That’s handy for a demo, because you can show heating or cooling straight away.

### Safety checks
`tec_can_run()` must be true before the Peltier gets any power:
- the probe has given a good reading in the last 2 seconds;
- the water is below **45 °C** (`TARGET_MAX`, scald limit);
- no fault is active and the demo isn’t running.

If the probe stops answering, a **SENSOR fault** latches and the Peltier shuts off. It clears by itself when readings come back.

---

## 8. Talking to it over USB

Open any serial monitor (VS Code Serial Monitor, Arduino IDE, `screen`) at **115200 baud**, line ending **CR+LF**. Type a command and press Enter.

| Command | What it does |
|---|---|
| `H` | Heat now (Peltier on, heating) |
| `C` | Cool now |
| `O` or `x` | Off |
| `A` | Auto: heat or cool toward the target |
| `0`–`100` | Set the power % (default 20) |
| `t 70` | Set the target to 70 °F. `t 21c` sets it in °C. Limited to 41–113 °F (5–45 °C). Use this when the knob isn’t connected |
| `w` / `s` | Target up / down 1 °F |
| `debug` | Toggle detailed output |
| `?` or `help` | Status, plus the level of every button pin |

**Normal output**, every 2 s:
```
Water 75.2 F (24.0 C) | Mode HEAT | Peltier heating 20% | Target 60.8 F
```

**Debug output**: the raw sensor line every second, plus every knob click and button edge:
```
raw=0x0180  C=24.0000  F=75.20  | 10 reads/s, 0 errors | state=STANDBY mode=OFF target=60.8F
ENC turn CW  1 click(s) | total 3 | target 63.8 F
ENC button PRESSED (GP14)
```

---

## 9. Bench-debugging commands

These were added while tracing braided wires. They’re safe to leave in; they stop the Peltier first. **Restart the Pico after using them.**

| Command | What it does |
|---|---|
| `scan` | Tries all 5,040 ways the screen’s six wires could sit on GP16–22 and asks the screen for its ID |
| `pull` | Shows which pins have something external pulling them |
| `lite` / `lite N` | Raises one pin at a time to find the backlight |
| `sckscan` | Each possible clock pin paints the screen a different colour; the colour left names the right pin |
| `btn` / `btn free` | Watches every spare pin for 20 s and prints whichever one the button changes |

---

## 10. The temperature probe driver (`ds18b20.c`)

The DS18B20 uses **1-Wire**: one data wire, with every bit sent as a carefully timed low pulse. The driver follows the datasheet timings:

- **Reset:** hold the line low 480 µs, release, check that the sensor answers.
- **Write a 1:** low 6 µs, then release. **Write a 0:** low 60 µs.
- **Read:** low 6 µs, release, sample at 15 µs.

Each bit runs with interrupts briefly off, so the knob interrupt can’t stretch a pulse and corrupt the reading. Every reading is checked with the sensor’s CRC; bad ones are thrown away and counted as errors.

`sensor_poll()` in the main file runs it as a **non-blocking state machine**: start a conversion, check each loop whether it’s done, read it, start again. At 9-bit resolution that’s about **10 readings a second** in 0.5 °C steps. Type `b` to change the resolution; at 12-bit it’s 0.0625 °C steps but only 1–2 readings a second.

---

## 11. Building and flashing

**Easiest:** hold the Pico’s **BOOTSEL** button while plugging in USB. It appears as a drive; drag `pwm_combined_with_bottle_ui.uf2` onto it.

**From source** (VS Code + Raspberry Pi Pico extension, SDK 2.3.1, board `pico2`): open the `firmware` folder, then **Compile Project** and **Run Project (USB)**.

Command line, if the Pico SDK is installed:
```bash
cmake -S firmware -B build -G Ninja -DPICO_BOARD=pico2
ninja -C build
```

The current source builds with **no errors and no warnings** on Pico SDK 2.3.1 / Arm GCC 15.2.

---

## 12. Known limits

- **The Peltier is fed PWM pulses, not smooth DC.** Each pulse is the full ~5 A, so it makes more waste heat than steady DC at the same average power. Fine for the demo; a filter after the H-bridge would make it more efficient.
- **The fan always runs at full speed.** No fan control and no fan-speed reading.
- **There’s only one temperature probe**, in the water. Nothing measures the heatsink, so the 60 °C thermal switch on the hot side is the hardware backstop.
- **The knob and push button** aren’t working on the current build, so the USB commands are the dependable way to run a presentation: `t 70` for the target, `H` / `C` / `A` / `O` for the mode, and a number for the power.
