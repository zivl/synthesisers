# SynthPanel v1 — C3 + PCM5102A + 6 pots + 2 encoders

A carrier board and front panel for the next synth. It gets **stereo line-level audio** from a PCM5102A DAC, **6 pots**, and **2 push-encoders**, all on the ESP32-C3 Super Mini with 0.42" OLED. The only extra chip is one 74HC4051.

> This is a **different wiring from the MAX98357A sketches** in the top-level README. Only the I²S pins are the same, so the DSP code from `Acid303v2` and the others ports over directly.

---

## 1. Pin budget

The C3 exposes 13 GPIOs. GPIO 5/6 go to the onboard OLED, which leaves **11 usable pins**. Only **GPIO 0–4** can do ADC.

| Need | Pins |
|---|---|
| PCM5102A (BCK, LRCK, DIN) | 3 |
| 2 encoders, quadrature A/B, direct with interrupts | 4 |
| 74HC4051 mux: 6 pots + 2 encoder switches (COM + S0/S1/S2) | 4 |
| **Total** | **11 of 11** |

Every pin is used. The cost is that **BOOT (GPIO 9) and the LED (GPIO 8) become mux select lines**:

- BOOT still works as a flashing button at reset. At runtime, pressing it only makes a pot read glitch for a moment, with no damage, because GPIO 9 is driven **open-drain**.
- The onboard LED glows dimly while the mux scans. That's cosmetic. Remove the LED's resistor if it bothers you.

---

## 2. GPIO map (source of truth for this board)

| GPIO | Function | Dir | Notes |
|---|---|---|---|
| 0 | MUX `Z` (COM) | in, ADC1_CH0 | the only ADC pin in use |
| 2 | MUX `S0` | out, push-pull | **strapping pin**: add a 10 kΩ pull-up to 3V3 so it reads HIGH at boot |
| 8 | MUX `S1` | out, push-pull | strapping pin + onboard LED (active-low). The LED glows dimly during the scan |
| 9 | MUX `S2` | out, **open-drain** | BOOT button on this pin. Add a 10 kΩ pull-up to 3V3. Open-drain means pressing BOOT can't short a driven HIGH |
| 1 | ENC1 A | in, interrupt | |
| 3 | ENC1 B | in, interrupt | |
| 4 | ENC2 A | in, interrupt | |
| 21 (TX) | ENC2 B | in, interrupt | UART0 TX, free with `CDCOnBoot=cdc` |
| 7 | PCM5102A `BCK` | out | same as the MAX98357A sketches |
| 10 | PCM5102A `LCK` (LRCK) | out | same |
| 20 (RX) | PCM5102A `DIN` | out | same |
| 5 / 6 | OLED SDA / SCL | — | onboard |

None of the strapping pins (2, 8, 9) is driven by anything at reset: the mux select inputs are high-impedance, and the pull-ups hold 2 and 9 HIGH. That gives a normal SPI boot.

---

## 3. Schematic (netlist form)

### 3.1 Power

| Net | Source | Feeds |
|---|---|---|
| `5V` | C3 `5V` pad (USB) | PCM5102A `VIN` only. The DAC board's own LDOs make clean 3.3 V for the analog section |
| `3V3` | C3 `3V3` pad | 74HC4051, all pots, all pull-ups |
| `GND` | C3 `GND` | everything. Run the DAC ground on its own wire back to the C3 GND pad (star ground) |

Decoupling: **100 nF** across the 74HC4051's VCC/GND, and **10 µF** on the 3V3 rail near the pot header.

> Rule from the main README still applies: **everything that drives a C3 input runs from 3V3**. The DAC is on 5V, but it only *receives* signals from the C3.

### 3.2 PCM5102A DAC module

These settings assume the common purple **GY-PCM5102** board: a front row of `VIN GND LCK DIN BCK SCK`, solder jumpers `H1L–H4L` on the back, and a 3.5 mm jack. The listing couldn't be loaded, so check the silkscreen against this table.

| DAC pin | To | Notes |
|---|---|---|
| VIN | 5V | |
| GND | GND | |
| BCK | GPIO 7 | keep under ~10 cm. A 33 Ω series resistor at the C3 end helps if you hear noise |
| LCK | GPIO 10 | |
| DIN | GPIO 20 | |
| SCK | **GND** | selects the internal PLL (clock from BCK). Many boards have a solder bridge next to SCK: bridge it, or wire SCK to GND |

Back-side jumpers. Bridge them all, because floating pins are a common cause of "no sound":

| Jumper | Pin | Set to | Meaning |
|---|---|---|---|
| H1L | FLT | **L** | normal-latency FIR filter |
| H2L | DEMP | **L** | de-emphasis off |
| H3L | XSMT | **H** | **un-muted**. If this floats you get silence |
| H4L | FMT | **L** | I²S format |

If your board has these as pins on a second header instead of jumpers, wire them the same way: FLT, DEMP and FMT to GND, and XSMT to 3V3.

Output: the onboard **3.5 mm stereo jack is line-level (~2.1 Vrms)**. Use it with a mixer, powered speakers, an audio interface, or headphones. The chip is rated for ≥1 kΩ loads, so headphones work but sound quieter and thinner than through a proper headphone amp.

### 3.3 74HC4051 — analog mux (U1)

| Pin | Name | To |
|---|---|---|
| 16 | VCC | 3V3 |
| 8 | GND | GND |
| 7 | VEE | **GND** |
| 6 | E (enable, active-low) | **GND** |
| 3 | Z (COM) | GPIO 0 |
| 11 | S0 | GPIO 2 |
| 10 | S1 | GPIO 8 |
| 9 | S2 | GPIO 9 |
| 13 | Y0 | POT 1 wiper |
| 14 | Y1 | POT 2 wiper |
| 15 | Y2 | POT 3 wiper |
| 12 | Y3 | POT 4 wiper |
| 1 | Y4 | POT 5 wiper |
| 5 | Y5 | POT 6 wiper |
| 2 | Y6 | ENC1 SW: 10 kΩ pull-up to 3V3, switch to GND |
| 4 | Y7 | ENC2 SW: 10 kΩ pull-up to 3V3, switch to GND |

Put a **100 nF cap from each pot wiper to GND**, at the board end. It gives the ADC's sample capacitor a stiff source after each channel switch and removes most of the pot noise. The 74HC4051's on-resistance at 3.3 V is about 100–200 Ω, which doesn't matter here.

### 3.4 Encoders (EC11, 20 detents / 20 pulses)

20/20 means **one full quadrature cycle (4 edges) per detent**, so divide the decoded count by 4.

Bare 5-pin EC11: the 3-pin side is `A · C · B`, and the 2-pin side is the push switch.

| Encoder pin | ENC1 | ENC2 |
|---|---|---|
| A | GPIO 1 | GPIO 4 |
| C (middle) | GND | GND |
| B | GPIO 3 | GPIO 21 |
| SW 1 | GND | GND |
| SW 2 | MUX Y6 | MUX Y7 |

Each A/B line gets a **10 kΩ pull-up to 3V3**. The C3's internal pull-ups (~45 kΩ) work, but external ones give cleaner edges. Optionally, add **10 nF to GND on each A/B line** (RC = 100 µs) as hardware debounce. The firmware state table handles bounce anyway.

If yours are **breakout modules** (`CLK DT SW + GND`, KY-040 style), power `+` from **3V3, never 5V**. CLK = A, DT = B. Their onboard pull-ups in parallel with the board's are harmless.

### 3.5 Pots (B10k linear)

Each pot: CCW leg → GND, CW leg → 3V3, wiper → MUX Yn. Daisy-chain 3V3 and GND across the pots on the panel side, so only one wire per pot comes back plus a shared pair. The six pots together draw about 2 mA.

---

## 4. Board split and connectors

Two boards joined by ribbon headers. The control panel can then be redone without touching the electronics.

```
              MAIN BOARD (perfboard, ~6 × 5 cm)
 ┌──────────────────────────────────────────────────────────┐
 │  ┌─────────────┐                      ┌──────────────┐    │
 │  │  ESP32-C3   │ ◄── USB-C at edge    │  PCM5102A    │ ◄── 3.5 mm jack
 │  │  + OLED     │     (power + flash)  │  (socketed)  │     at edge
 │  │ (socketed)  │                      └──────────────┘    │
 │  └─────────────┘                                          │
 │   ┌───────────┐   pull-ups 10k ×8    100nF   10µF          │
 │   │ U1 4051   │   wiper caps 100nF ×6                     │
 │   └───────────┘                                           │
 │   J1 POTS (1×8)          J2 ENCODERS (2×4 IDC)            │
 └──────────────────────────────────────────────────────────┘
          │ ribbon                 │ ribbon
              FRONT PANEL (pots + encoders + OLED window)
```

Socket the C3, the DAC and the 74HC4051 on female headers / a DIP socket, so you can swap the DAC if it's faulty (see "hardware-first debugging" in the main README).

### J1 — POTS, 1×8 2.54 mm (JST-XH-8 or Dupont)

| Pin | Signal |
|---|---|
| 1 | 3V3 |
| 2 | POT 1 wiper |
| 3 | POT 2 wiper |
| 4 | POT 3 wiper |
| 5 | POT 4 wiper |
| 6 | POT 5 wiper |
| 7 | POT 6 wiper |
| 8 | GND |

### J2 — ENCODERS, 2×4 2.54 mm keyed IDC (8-way ribbon)

| Pin | Signal | Pin | Signal |
|---|---|---|---|
| 1 | GND | 2 | 3V3 (only needed for KY-040-type modules) |
| 3 | ENC1 A | 4 | ENC1 B |
| 5 | ENC1 SW | 6 | ENC2 SW |
| 7 | ENC2 A | 8 | ENC2 B |

On the main board, the two SW lines go to MUX Y6/Y7 with their 10k pull-ups.

---

## 5. Suggested front-panel layout

```
 ┌───────────────────────────────────────────────────────────┐
 │  ┌──────┐                                                 │
 │  │ OLED │           (ENC1)                (ENC2)          │
 │  └──────┘           PAGE                  VALUE           │
 │  USB-C ▸            push = PLAY/STOP      push = SHIFT    │
 │                                                           │
 │   (P1)     (P2)     (P3)        (P4)     (P5)     (P6)    │
 │   CUTOFF   RESO     ENV         DECAY    DRIVE    FX/MIX  │
 │                                              LINE OUT ◂   │
 └───────────────────────────────────────────────────────────┘
```

- **Pots = 6 hands-on performance knobs** for each page. ENC1 picks the page (e.g. FILTER / OSC / DRUMS / FX / SEQ), so 6 pots × N pages are all reachable. Use **soft-takeover**: a parameter doesn't jump until the pot crosses its stored value, and the OLED shows "▲/▼ to pick up".
- **ENC2 = endless, stepped values**: BPM, step/note editing, pattern select. Hold SHIFT (ENC2 push) + turn for fine or alternate values. SHIFT + ENC1 push = new random pattern.
- **Stereo DAC**: the effects can now be stereo. Ping-pong delay, chorus, and drums panned against the bass are all within reach on the C3.

### Variant: 7 analog inputs

Put both encoder switches on **one** mux channel through a resistor ladder. For example: a 10k pull-up, with SW1 to GND through 22k and SW2 to GND through 4.7k. That gives distinct voltages for none / SW1 / SW2 / both. The other channel becomes free for an expression pedal (TRS: tip = wiper, ring = 3V3, sleeve = GND) or a 7th pot.

---

## 6. Firmware notes

- **I²S**: `i2s.setPins(7, 10, 20); i2s.begin(I2S_MODE_STD, SR, I2S_DATA_BIT_WIDTH_16BIT, I2S_SLOT_MODE_STEREO);` then write **interleaved L/R** `int16_t` frames. For mono synths, write the same sample to both slots rather than relying on mono slot mode, which may play on one side only.
- **Encoders**: `attachInterrupt(pin, isr, CHANGE)` on all four A/B pins. The `ARDUINO_ISR_ATTR` handler reads both pins with `REG_READ(GPIO_IN_REG)`, runs a 16-entry quadrature state table, and updates a `volatile int32_t` counter. Divide by 4 per detent.
- **Mux select**: `pinMode(9, OUTPUT_OPEN_DRAIN)`, and `OUTPUT` for 2 and 8. Set the 3 select bits with one `GPIO_OUT_W1TS_REG` / `GPIO_OUT_W1TC_REG` write each.
- **Pot / switch scan** (main loop, not ISR): select channel → `delayMicroseconds(10)` → `analogRead(0)`. Read one channel per loop pass, and cycle Y0–Y7.
  - Pots: IIR smooth + ±8-count hysteresis. Then hand each value to the audio code as a per-sample-interpolated target (see CLAUDE.md: no per-buffer snapshots).
  - Switches (Y6/Y7): `< 1000` of 4095 = pressed, with ~20 ms debounce.

---

## 7. Extra BOM (beyond what you have)

| Qty | Part | ≈ cost |
|---|---|---|
| 1 | 74HC4051 (or CD74HC4051E), DIP-16 + socket | $0.30 |
| 8 | 10 kΩ: 4 encoder A/B pull-ups, 2 switch pull-ups, GPIO 2 + GPIO 9 pull-ups | |
| 7 | 100 nF ceramic (6 wipers + mux decoupling) | |
| 1 | 10 µF (3V3 rail) | |
| 4 | 10 nF ceramic (optional encoder A/B debounce) | |
| — | Female headers for C3 + DAC, 1×8 header + 2×4 IDC + ribbon, perfboard ~6×5 cm | |
