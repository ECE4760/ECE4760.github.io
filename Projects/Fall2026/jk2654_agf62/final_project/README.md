# Final project: OOK / ASK / BFSK / 8-FSK / BPSK modem loopback on one Pico 2

One Pico 2 sends text out of an aux socket with on-off keying (OOK), amplitude-shift keying (ASK), binary frequency-shift keying (BFSK), 8-ary frequency-shift keying (8-FSK) or binary phase-shift keying (BPSK), and reads it back through a second aux socket on its own ADC. The receiver finds the mode from the preamble alone, so the same code works when TX and RX later run on separate Picos.

| Part | What it does |
|---|---|
| TX ISR (50 kHz) | DDS sine to MCP4822 channel A; per symbol sets the amplitude (OOK, ASK), frequency (BFSK, 8-FSK) or phase (BPSK); 1.28 ms amplitude ramps; idle = mid-scale (~1.02 V) |
| RX thread | ADC0 at 25 kHz via DMA into a ring buffer; Goertzel amplitude and phase per 5 ms block; start-edge sync; decodes preamble, packets and checksums; prints the message |
| Serial thread | Mode commands, or a line (≤ 254 chars) to send |
| LED thread | Onboard LED blinks at 1 Hz when idle, solid while sending |

## Modes

| Mode | Bit 1 | Bit 0 | RX decision |
|---|---|---|---|
| OOK | 2 kHz, amplitude 2047 | silence | 2 kHz level > 0.5 × reference |
| ASK | 2 kHz, amplitude 2047 | 2 kHz, amplitude 1023 | 2 kHz level > 0.75 × reference |
| BFSK | 1200 Hz (mark) | 2200 Hz (space) | 1200 Hz level > 2200 Hz level |
| 8-FSK | 3 bits per symbol: tone 2200 + 200 × s Hz, s = 0–7 (2200–3600 Hz) | | strongest of the 8 tones; its index s = 3 bits |
| BPSK | 2 kHz at 0° | 2 kHz at 180° | phase of the 2 kHz tone vs. the start symbol: same → 1, opposite → 0 |

Amplitudes are DAC swing around mid-scale. Through the cable, 2047 arrives as about 1270 ADC counts and 1023 as about 635. The reference is the level (and, for BPSK, the phase) of the first preamble symbol. 8-FSK sends 3 bits per symbol, so it is about 3× faster than the 1-bit modes; data bits are padded with up to 2 zeros to fill the last symbol. BPSK follows slow phase drift from symbol to symbol, so it also works between two Picos with slightly different clocks.

## Message format (MSB first)

```
| preamble | N packets | count | payload | CRC-16 | count | payload | CRC-16 | ...
   8 sym      8 bits     8 bits  8/byte   16 bits
  OOK 2 kHz   └────────────── in the selected mode ──────────────┘
```

- Preamble: `1010` sync + mode code. OOK `10100011`, ASK `10100101`, BFSK `10100110`, 8-FSK `10101001`, BPSK `10101010`. Its first symbol is the start edge that times the whole message.
- N = number of packets (1–8). Each packet holds 32 payload bytes; the last holds the rest.
- CRC-16-CCITT (poly 0x1021, start 0xFFFF) over the packet's count and payload; packet 0's CRC also covers N. RX runs the CRC over the received CRC bytes too: 0 means intact.
- One preamble per message; packets follow back to back with no resync.

## Circuit

Parts: the Lab 1 (Birdsong) DAC wiring, two SJ1-3553NG 3.5 mm sockets, one 3.5 mm male-male aux cable, one 1 kΩ resistor. SJ1-3553NG pins: 1 = sleeve, 2 = tip, 3 = ring.

```
Pico 2 (Lab 1 wiring, unchanged)         MCP4822
  GP5  pin 7  ───────────────────────── 2 CS
  GP6  pin 9  ───────────────────────── 3 SCK
  GP7  pin 10 ───────────────────────── 4 SDI
  GP8  pin 11 ───────────────────────── 5 LDAC
  3V3  pin 36 ───────────────────────── 1 VDD
  GND  pin 38 ───────────────────────── 7 VSS
                                         8 VOUTA ──┬── Socket A pin 2 (tip)
                                                   └── Socket A pin 3 (ring)
  GND ───────────────────────────────────────────────── Socket A pin 1 (sleeve)

                Socket A  ══ aux cable ══  Socket B

  GP26/ADC0 pin 31 ── 1 kΩ ──────────────────────────── Socket B pin 2 (tip)
  AGND      pin 33 ──────────────────────────────────── Socket B pin 1 (sleeve)

  GP2 pin 4: ISR timing probe (scope)
  GP0 pin 1 / GP1 pin 2: UART0 TX / RX to the USB-serial adapter (115200)
```

- No capacitors or bias network: the cable carries the DAC's 0–2.05 V signal, already inside the ADC's 0–3.3 V range.
- The 1 kΩ only protects GP26 if something else gets plugged into socket B.
- If the Lab 1 slide pot is still on GP26, disconnect its wiper (or move socket B to GP27, pin 32, and set `ADC_CHAN 1`). The keypad on GP9–15 can stay.
- With only one socket on hand, wire VOUTA → 1 kΩ → GP26 directly; the signal is identical.
- To hear the tones as well, put a 3.5 mm Y splitter on socket A and plug in the speakers.

## Run

1. VS Code → Raspberry Pi Pico extension → Import Project → this folder; Compile, then Run (or double-tap reset for BOOTSEL).
2. Open a serial terminal at 115200 on the USB-serial adapter (Enter must send CR).
3. Select a mode with `1:OOK`, `2:ASK`, `3:BFSK`, `4:MFSK` or `5:BPSK` (any case; `2: ASK` and `3::BFSK` also work) and optionally a noise level with `noise:0`–`noise:7`. Both stay until changed; boot mode is OOK with no noise. Any other line is sent. Expected (100 symbols/s):

```
TX> 4:MFSK
Mode: MFSK
TX> Hi!
TX [MFSK, noise 0]: 3 bytes, 1 packets, 65 total bits, 27 symbols, 0.27 s
RX symbols: 002
RX bits: 10101001 [MFSK] 00000001 (1 packets)
RX symbols: 0151032220421370
00000011 01001000 01101001 00100001 00010001 01111100 OK
RX [MFSK]: "Hi!" (1/1 packets OK, tone 1270 threshold)
TX> 5:BPSK
Mode: BPSK
TX> Hi!
TX [BPSK, noise 0]: 3 bytes, 1 packets, 64 total bits, 64 symbols, 0.64 s
RX bits: 10101010 [BPSK] 00000001 (1 packets)
00000011 01001000 01101001 00100001 00010001 01111100 OK
RX [BPSK]: "Hi!" (1/1 packets OK, tone 1271 threshold)
```

"total bits" includes 8-FSK's pad bits (65 = 64 + 1 pad); seconds = symbols / `SYM_RATE`.

Each output line prints when it is complete: the preamble and detected mode with N, then one line per packet (count, payload, CRC) ending in `OK` or `CRC FAIL`. In 8-FSK mode an `RX symbols:` line above each bits line lists the received symbol values (tone index 0–7, tone = 2200 + 200 × value Hz); each digit is 3 bits of the line below (e.g. `2` = `010`), and a symbol whose bits cross into the next line is listed with the line where it starts. Bytes of a failed packet print as `?` in the final line. `RX: unknown preamble` or `RX: bad header` means the message was rejected at the start.

The tone value is the start symbol's received amplitude in ADC LSB (the reference the OOK/ASK thresholds scale from): about 1270 full scale through the cable. Nothing printed means the start edge never crossed `START_AMP` (200).

Scope checks: socket A tip shows a sine of ±1.0 V around 1.02 V while sending (±0.5 V for ASK 0 bits) and a flat 1.02 V when idle; GP2 pulses at 50 kHz, a few µs wide.

## Noise injection

`noise:<level>` (any case, colon required) adds noise to every DAC sample in the TX ISR, in all modes and also between messages. The level stays until changed; `noise:0` turns it off. The `TX [...]` line shows the current level.

SNR here = signal power / noise power per sample (whole 0–25 kHz band). The signal is turned down as the noise goes up so signal peak + noise peak always fit the DAC (no clipping); the RX thresholds scale with the measured start-symbol level, so this is fair to every mode. The receiver's Goertzel only looks at a 200 Hz-wide band, so it effectively sees about 18 dB more SNR than the per-sample figure.

| Level | SNR | Signal peak (DAC codes) | Noise rms (DAC codes) | What it represents |
|---|---|---|---|---|
| 0 | off | 2047 | 0 | Clean cable (only the DAC/ADC's own few-LSB noise) |
| 1 | 20 dB | 1642 | 115 | Light noise: sine clearly visible on a scope with fuzz |
| 2 | 10 dB | 1152 | 257 | Moderate noise: sine still obvious, noticeably noisy |
| 3 | 6 dB | 917 | 324 | Heavy noise: signal power 4× the noise |
| 4 | 3 dB | 747 | 374 | Signal power only 2× the noise; ASK starts to fail |
| 5 | 0 dB | 592 | 419 | Noise as strong as the signal; sine barely visible on a scope |
| 6 | −3 dB | 458 | 457 | Noise 2× the signal; tests preamble detection |
| 7 | −6 dB | 347 | 489 | Noise 4× the signal; start detection mostly fails |

1 DAC code ≈ 0.5 mV, so level 1 is about 0.82 V peak signal with 58 mV rms noise; at the ADC, signal and noise are both ×0.62 in ADC LSB.

Simulated packet success (6 seeds × 4 messages of 64 chars per cell):

| Level | OOK | ASK | BFSK | 8-FSK | BPSK |
|---|---|---|---|---|---|
| 50 sym/s: 0–3 | 100% | 100% | 100% | 100% | 100% |
| 4 (3 dB) | 100% | 98% | 100% | 100% | 100% |
| 5 (0 dB) | 100% | 29% | 100% | 100% | 100% |
| 6 (−3 dB) | 94% | 0% | 88% | 100% | 100% |
| 7 (−6 dB) | 4% | 0% | 17% | 38% | 17% |
| 100 sym/s: 1 (20 dB) | 100% | 100% | 100% | 100% | 100% |
| 2 (10 dB) | 100% | 50% | 100% | 100% | 100% |
| 3 (6 dB) | 75% | 54% | 83% | 73% | 63% |

At 100 sym/s results fall off from level 3 in every mode because each decision block can overlap the next symbol (see Limits), so noise there mostly tests symbol timing, not the modulation. Use 50 sym/s to compare modulation schemes. Level 7 is limited by start detection: the start tone is barely above `START_AMP`.

### Automated noise sweep: `noise_test.py`

Runs the whole table on the board over the serial port: for each level and mode it sends the same four 64-character messages, reads each `RX [...]` line and counts packets OK (a missing RX line, `unknown preamble` or `bad header` counts as 0 of 2).

1. Set `SYM_RATE` (50 to compare modulations), rebuild, flash; wire as above.
2. Install pyserial once: `pip install pyserial`.
3. Close the serial terminal (the script needs the port). Find the port with `python -m serial.tools.list_ports`.
4. Run from this folder, e.g. `python noise_test.py COM5` (all levels and modes, 4 messages per cell, ~30 min at 50 sym/s). `--reps 6` gives 24 messages per cell like the simulation; `--levels 4-7 --modes 2,3` reruns chosen cells.
5. Results: `noise_<date>_summary.csv` (the table), `noise_<date>_messages.csv` (every message) and `noise_<date>_serial.log` (raw terminal output). Ctrl+C stops early and keeps what was measured.

## Two Picos over the air: `ota_test.py`

Both Picos run this same firmware with the same `SYM_RATE`. The board that gets a typed line transmits; the other board's receiver prints what it heard. Pico A = TX (speaker), Pico B = RX (mic).

```
Pico A (TX)  Lab 1 DAC wiring as in Circuit → socket A → powered speakers (3.5 mm plug)
             GP26 pin 31 ── AGND pin 33        (keeps its own receiver quiet)
Pico B (RX)  electret mic amp (e.g. Adafruit 1063, MAX4466): VCC → 3V3 pin 36, GND → AGND pin 33,
             OUT ── 1 kΩ ── GP26 pin 31        (OUT idles at 1.65 V, inside the ADC range; the Goertzel ignores DC)
Each Pico    own USB-serial adapter on GP0 / GP1 / GND → its own COM port
Wired (E1)   socket A on Pico A ══ aux cable ══ socket B on Pico B (socket B wired as in Circuit; the sleeve shares GND)
```

`ota_test.py` sends the mode commands and messages to Pico A, reads Pico B and scores each message: packets OK, exact text, bit errors before the CRC (from the printed bits), and the received tone level. It sends `noise:0` to both boards first.

```
python ota_test.py --tx COM5 --rx COM6 --exp E2 --label 1.0m              all modes, 3 reps x 4 messages of 64 chars
python ota_test.py --tx COM5 --rx COM6 --exp E4 --label 1.0m_fan --note "fan on, 58 dBA"
python ota_test.py --tx COM5 --rx COM6 --exp E6 --label 1.0m --long --reps 2   one 254-char message (8 packets) per rep
python ota_test.py --summary                                              tables of everything recorded so far
```

Options: `--modes 1-5` (or e.g. `2,4`), `--reps N`, `--out file.csv`. Every message is appended as a row to `ota_results.csv` (exp, label, note, rate, mode, rep, message, packets OK/sent, exact, outcome, tone, bit errors, bits compared); raw output goes to `<exp>_<label>_TX.log` and `_RX.log`. Ctrl+C stops early and keeps the rows. Outcomes: `n/m OK`, `unknown preamble` / `bad header` (rejected at the start), `no result line` (N or a count was corrupted, RX still waiting), `not detected` (start edge never crossed `START_AMP`). The summary shows packets OK %, BER before CRC, messages lost (nothing decoded) and the median tone per setup and mode.

### Experiments (no injected noise)

One setup = all 5 modes × 3 reps × 4 messages = 24 packets (6912 bits) per mode, about 12 min at 50 sym/s, 7 min at 100, 22 min at 25. Distance = speaker front to mic, on axis, same height.

| Run | Exp | Purpose | Setup | Rate | Labels | Command extras | Time |
|---|---|---|---|---|---|---|---|
| 1 | E1 | Two-board baseline (separate clocks, no acoustics) | Aux cable A → B | 50 | `wired` | | 12 min |
| 2 | E0 | Set volume and mic gain; check all modes work | Air, 0.5 m | 50 | `0.5m_cal` | `--reps 1` | 10 min |
| 3 | E2 | Range: success, BER and tone vs distance | Air, quiet room | 50 | `0.5m` `1.0m` `2.0m` `3.0m` `4.0m`, then +1 m until all modes < 50% | | 12 min each |
| 4 | E4 | Ambient noise (fan, talking, music) | Air, 1 m and 2 m | 50 | `1.0m_noise` `2.0m_noise` | `--note "<source>, <dBA>"` | 24 min |
| 5 | E5 | Orientation / blockage | Air, 1 m | 50 | `1.0m_90deg` `1.0m_blocked` | `--reps 2` | 16 min |
| 6 | E6 | Long messages (8 chained packets) | Air, 1 m and farthest E2 distance with all modes ≥ 95% | 50 | `1.0m` `<d>m` | `--long --reps 2` | 14 min |
| 7 | E3 | Symbol rate | Air, 0.5 m and 2 m | 100 | `0.5m` `2.0m` | | 14 min |
| 8 | E1 | Baseline at 100 | Aux cable | 100 | `wired` | | 7 min |
| 9 | E3 | Symbol rate | Air, 0.5 m and 2 m | 25 | `0.5m` `2.0m` | | 44 min |

Runs 1–6 use one build at 50 sym/s, 7–8 one at 100, 9 one at 25 (the 50 sym/s E3 points come from E2). Keep the volume and gain set in E0 for every later air run. About 3.5 h in total.

Steps:

1. Set `SYM_RATE`, build, and flash the same `.uf2` to both Picos.
2. Find the ports: `python -m serial.tools.list_ports`. Open a terminal on each at 115200, press reset on each and check both boot lines show the same symbols/s. Note which COM port is Pico A.
3. E0 only: with Pico B 0.5 m from the speaker, type a short message on Pico A and read `tone` in Pico B's `RX [...]` line. Adjust speaker volume and the mic gain trimmer until the tone is 1000–1500 and the text is exact; with nothing sent Pico B should stay quiet. Mark both settings.
4. Close both terminals (the script needs the ports), set up the distance or condition, and run the command for that row from this folder.
5. Check the printed table, then move to the next label or row. After each session (or anytime): `python ota_test.py --summary`.

Tone below about 250 means start detection is close to failing (`START_AMP` 200); the tone column shows whether a range limit comes from start detection or from bit errors.

## Settings (top of final_project.c)

| Define | Default | Notes |
|---|---|---|
| `SYM_RATE` | 50 | 25, 50 or 100 symbols/s; 100 has the least timing margin |
| `TONE_HZ` | 2000 | Preamble, OOK and ASK tone, BPSK carrier |
| `MARK_HZ` / `SPACE_HZ` | 1200 / 2200 | BFSK 1 / 0 |
| `MFSK_F0` / `MFSK_DF` | 2200 / 200 | 8-FSK tone 0 and spacing (tones 2200–3600 Hz; keep 2000 Hz out so data never looks like a start edge) |
| `AMP_MAX` / `ASK_LO` | 2047 / 1023 | ASK 1 / 0 amplitude; the RX threshold follows automatically |
| `START_AMP` | 200 | Start-edge threshold in ADC LSB |
| `ADC_CHAN` | 0 | ADC0 = GP26 |

Keep every frequency a multiple of 200 Hz so a 125-sample block holds whole cycles.

## Limits

- One line of up to 254 characters per message; text typed while a message is sending is ignored.
- Timing comes from the single start edge. A bit error in N or the last packet's count can keep RX listening past the end of the message (flagged by a failed CRC).
- At 100 symbols/s each symbol is only 2 blocks long, so a decision block can run up to ~1.4 ms into the next symbol. Clean wire loopback decodes fine; with heavy noise ASK suffers first, and the clock mismatch two Picos can tolerate drops to about ±60 ppm. 50 symbols/s has a 3.6 ms margin.
