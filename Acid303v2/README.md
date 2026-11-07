# Acid303v2

A TB-303-style acid bassline plus a drum machine for the **ESP32-C3 Super Mini with 0.42" OLED**, driven by **3 pots** and a **MAX98357A I²S amp**. No touch sensors: the pattern evolves on its own, and the onboard BOOT button rolls a new one.

---

## Parts

| Qty | Part |
|---|---|
| 1 | ESP32-C3 Super Mini with 0.42" OLED (OLED is onboard) |
| 1 | MAX98357A I²S mono amp breakout |
| 1 | Speaker, 4–8 Ω, ~3 W |
| 3 | B10k linear potentiometers |
| — | Breadboard + jumper wires |

---

## Wiring

### Power rails

| Rail | From the C3 |
|---|---|
| 5V | `5V` pin (USB power) |
| 3V3 | `3V3` pin |
| GND | `GND` pin |

> **Rule:** anything that sends a signal *into* the C3 (the pots) must be powered from **3V3**. The C3's pins are **not 5V-tolerant**. The amp is the only part on 5V.

### MAX98357A amp

| Amp pin | Connect to | Notes |
|---|---|---|
| VIN | **5V** | The 3V3 regulator can't supply enough current for usable volume |
| GND | GND | |
| BCLK | **GPIO 7** | |
| LRC | **GPIO 10** | |
| DIN | **GPIO 20** (pad labelled `RX`) | |
| GAIN | leave unconnected | 9 dB. Tie to GND for 6 dB (quieter), or to VIN for 15 dB |
| SD | leave unconnected | **Never tie to GND.** That shuts the amp off |
| SPK+ / SPK− | speaker | Bridged output: **neither speaker wire goes to GND** |

### Pots (B10k, ×3)

Every pot is wired the same way: **one outer leg → 3V3, the other outer leg → GND, middle leg (wiper) → GPIO**.

| Pot | Wiper → | Control |
|---|---|---|
| 1 | **GPIO 0** | CUTOFF |
| 2 | **GPIO 1** | BEAT |
| 3 | **GPIO 3** | ENV |

If a pot works backwards (turning clockwise lowers the value), swap its two outer legs.

> Don't move a pot to **GPIO 2**, 8 or 9. Those are boot strapping pins, and a pot wiper sitting low at power-up can stop the board from booting.

### OLED

Already wired on the board (SDA = GPIO 5, SCL = GPIO 6). Nothing to connect.

### Pin summary

| GPIO | Use |
|---|---|
| 0 | Pot 1: CUTOFF |
| 1 | Pot 2: BEAT |
| 3 | Pot 3: ENV |
| 5 / 6 | OLED SDA / SCL (onboard) |
| 7 | I²S BCLK |
| 9 | BOOT button (onboard): new pattern |
| 10 | I²S LRC |
| 20 (RX) | I²S DIN |

### Diagram

```
                ESP32-C3 Super Mini
               ┌───────────────────┐
   5V rail ────┤ 5V           GPIO0├──── Pot 1 wiper (CUTOFF)
  3V3 rail ────┤ 3V3          GPIO1├──── Pot 2 wiper (BEAT)
  GND rail ────┤ GND          GPIO3├──── Pot 3 wiper (ENV)
               │             GPIO7 ├──── Amp BCLK
               │            GPIO10 ├──── Amp LRC
               │         GPIO20(RX)├──── Amp DIN
               └───────────────────┘

  Pot (×3):  3V3 ── [outer] [wiper→GPIO] [outer] ── GND

  MAX98357A: VIN→5V  GND→GND  GAIN,SD→(open)  SPK+/SPK−→speaker
```

---

## Controls

| Control | What it does |
|---|---|
| **CUTOFF** (pot 1) | Base filter cutoff, 50 Hz → 3 kHz. Exponential, so the bassy low end has more travel |
| **BEAT** (pot 2) | Drum intensity, in 6 zones (see below). Fully counter-clockwise = bassline only |
| **ENV** (pot 3) | The "acid" knob: turns up filter sweep depth (up to +6 kHz) **and** sweep decay (80 ms → 1 s) together |
| **BOOT** button | Generates a brand-new random pattern |

Accented notes are louder, sweep 50% further and get a short punchy decay (≤ 200 ms), like on a real 303.

---

## OLED display

```
303v2   D3    130      ← title, drum level (0–5), BPM
 ▪                     ← playhead (moves along the 16 steps)
   .                   ← dot = the step that just mutated
 ■ □   ■ □             ← notes: height = pitch, filled = accent, outline = normal
 ─     ──              ← underline = slide into the next step
CUT [██████    ]       ← last-turned pot (shown for 2 s) / "NEW PATTERN"
```

---

## BEAT knob levels

Pot 2 is split into 6 equal zones. A little hysteresis stops the level flickering when the knob rests on a boundary.

| Level | Knob position | Adds |
|---|---|---|
| 0 | fully CCW | No drums, bassline only |
| 1 | | Kick on every beat (four-on-the-floor) |
| 2 | | + closed hats on the offbeats |
| 3 | | + clap on beats 2 and 4 |
| 4 | | + 16th-note hats, offbeat hats open |
| 5 | fully CW | + extra kick before the bar ends, hats on every step |

---

## Sequencer

- 16 steps of 16th notes at **130 BPM**, A minor / phrygian, root A2 (110 Hz)
- Gate is 55% of a step. A step with **slide** holds the gate and glides (~30 ms) into the next note without retriggering the envelopes
- **Evolving pattern:** every `MUTATE_BARS` (4) bars, one random step changes its note, rest, accent or slide. Downbeats (steps 1, 5, 9, 13) never become rests
- Starts from the same groove as `Acid303` pattern A

---

## Build & upload

```bash
# from the repo root
arduino-cli lib install "U8g2"            # once
arduino-cli compile --fqbn "esp32:esp32:esp32c3:CDCOnBoot=cdc" Acid303v2/
arduino-cli board list                    # port changes on every replug
arduino-cli upload -p /dev/cu.usbmodem<NNN> --fqbn "esp32:esp32:esp32c3:CDCOnBoot=cdc" Acid303v2/
arduino-cli monitor -p /dev/cu.usbmodem<NNN> --config baudrate=115200
```

`CDCOnBoot=cdc` is required, otherwise serial output goes to GPIO 20/21 instead of USB.

---

## Tweaking (constants at the top of `Acid303v2.ino`)

| Constant | Default | Meaning |
|---|---|---|
| `BPM` | 130 | Tempo |
| `MUTATE_BARS` | 4 | Bars between mutations. `0` freezes the pattern |
| `GATE_SAMPLES` | 55% of a step | Note length |
| `SLIDE_SHIFT` | 10 | Slide speed (higher = slower glide) |
| `NOTE_POOL` | A minor/phrygian | Notes the generator picks from (semitones from A2; repeats = higher odds) |
| `pat_note` / `pat_accent` / `pat_slide` | v1 pattern A | Starting pattern |
| `RESO_Q` | 0.07 | Fixed resonance (1/Q). Lower = squelchier; ~0.035 is close to self-oscillation, 0.3+ is soft |
| `KICK_MASK` / `CHAT_MASK` / `OHAT_MASK` / `CLAP_MASK` | see BEAT table | Drum pattern per level (bit *n* = step *n*) |
| mix line in `loop()` | bass 0.56, kick 0.94 | Bass/drum balance |
| `y = (soft_clip(mix) * 29) >> 5` | ≈ 0.9 | Master volume |

---

## Sound engine

- **Oscillator:** PolyBLEP band-limited sawtooth (no aliasing buzz). Phase is not reset on new notes, so there are no clicks
- **Filter:** Chamberlin state-variable low-pass, **2× oversampled** (64 kHz internal), so it stays stable up to ~9 kHz with high resonance
- **Envelopes:** exponential. Amp has a 2 ms attack, slow decay while the gate is held and a 4 ms release. Filter decay is set by ENV
- **Smoothing:** pots are read once per 256-sample buffer, and every derived parameter glides per-sample (~4 ms), so there's no zipper noise
- **Resonance:** fixed at `RESO_Q` (pot 2 is now the drum knob)
- **Drums:** kick = sine dropping from 195 Hz to 45 Hz (τ 35 ms, decay τ 300 ms), driven into a soft clip for audible harmonics on small speakers. Hats = high-passed white noise (closed 28 ms, open 140 ms). Clap = band-passed noise, three 9 ms bursts then a 110 ms tail
- **Sidechain:** the kick ducks the bass by up to 55% for that pumping feel
- **Output:** cubic soft clip on the bass, a second soft clip on the full mix, then about 0.9 master gain
- Sample rate **32 kHz**, 16-bit mono I²S. All per-sample math is integer fixed-point (the C3 has no FPU)

---

## Troubleshooting

| Symptom | Check |
|---|---|
| Silence, OLED works | Amp VIN on **5V**? SD pin left open (not GND)? DIN on GPIO **20**, not 21? |
| Board boot-loops, serial shows `Stack protection fault` in `setup()` | Toolchain issue, not hardware: Arduino's `ctags` must be the bundled one (see below) |
| Pot does nothing / jumps around | Wiper on the right GPIO? Outer legs on **3V3** and GND (not 5V)? |
| Pot works backwards | Swap its outer legs |
| Hiss, crackle or grain on a new amp | Try another MAX98357A board before changing code. Cheap modules vary |
| Too loud / too quiet | GAIN pin (see the amp table), or the master volume constant |
| No serial output | FQBN missing `CDCOnBoot=cdc`. Port number changed after a replug |

**ctags note (macOS):** if every sketch crashes at boot, check `~/Library/Arduino15/packages/builtin/tools/ctags/5.8-arduino11/ctags`. It must run the bundled `ctags.x86` (via Rosetta), **not** Homebrew's universal-ctags. Universal-ctags makes Arduino generate `setup(); loop();` *inside* `setup()`, which recurses until the stack overflows.
