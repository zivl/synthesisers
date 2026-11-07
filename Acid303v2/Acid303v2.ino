// Acid303v2 — TB-303-style acid line + drum machine for the ESP32-C3 Super Mini.
//
// Hardware: 3× B10k pots + MAX98357A I²S amp (+ onboard OLED, BOOT button).
//   Pot 1 (GPIO 0) CUTOFF  — exponential 50 Hz … 3 kHz
//   Pot 2 (GPIO 1) BEAT    — drum intensity: off → kick → +hats → +clap → +16ths → full
//   Pot 3 (GPIO 3) ENV     — "acid" macro: env-mod depth + filter decay together
//   BOOT  (GPIO 9)         — press for a fresh random pattern
//
// Changes vs Acid303 (v1):
//   - PolyBLEP band-limited saw (no aliasing buzz on high notes)
//   - per-sample smoothing of every pot-driven parameter (no zipper noise)
//   - 2× oversampled Chamberlin SVF (stable up to ~9 kHz cutoff with high Q)
//   - real 303 slide/tie: slid notes glide exponentially and don't retrigger envelopes
//   - gate-based amp envelope with short attack/release (no note clicks)
//   - cubic soft-clip on the output for grit
//   - pattern slowly evolves (one step mutates every MUTATE_BARS bars)
//   - synthesized drums (sine kick, noise hats, clap) with kick sidechain ducking on the bass

#include <Wire.h>
#include <U8g2lib.h>
#include <ESP_I2S.h>
#include <math.h>

static inline uint32_t inc_for_hz(float hz);
static int32_t         hz_to_f_q16(float hz);
static int32_t         coef_for_ms(float ms);
static inline int32_t  soft_clip(int32_t x);
static void            randomize_pattern();
static void            mutate_pattern();
static void            start_step(int step);
static void            trigger_drums(int step);
static void            read_pots();
static void            read_button();
static void            render_display();
void setup();
void loop();

U8G2_SSD1306_72X40_ER_F_HW_I2C u8g2(U8G2_R0, U8X8_PIN_NONE);
I2SClass i2s;

constexpr int I2S_BCLK = 7;
constexpr int I2S_LRC  = 10;
constexpr int I2S_DIN  = 20;

constexpr int POT_CUTOFF_PIN = 0;
constexpr int POT_BEAT_PIN   = 1;
constexpr int POT_ENV_PIN    = 3;
constexpr int BOOT_BTN_PIN   = 9;   // active-LOW; only matters at reset, free at runtime

constexpr int SAMPLE_RATE = 32000;
constexpr int FILTER_RATE = SAMPLE_RATE * 2;   // SVF runs twice per sample
constexpr int AUDIO_BUF = 256;
int16_t audioBuf[AUDIO_BUF];

constexpr float BPM = 130.0f;
constexpr int STEPS = 16;
constexpr uint32_t SAMPLES_PER_STEP =
    (uint32_t)((double)SAMPLE_RATE * 60.0 / (BPM * 4.0));
constexpr uint32_t GATE_SAMPLES = SAMPLES_PER_STEP * 55 / 100;
constexpr int MUTATE_BARS = 4;      // 0 = never mutate

// Resonance is no longer on a pot: fixed squelchy setting (q = 1/Q)
constexpr float RESO_Q = 0.07f;

// ---- Pattern (semitones relative to A2; REST = no note) ----

constexpr int8_t REST = -128;
constexpr int SEMI_MIN = -5;        // E2
constexpr int SEMI_MAX = 24;        // A4
uint32_t semi_inc[SEMI_MAX - SEMI_MIN + 1];

int8_t pat_note[STEPS]  = {0, REST, 0, 12, 0, REST, 3, 3, 0, REST, 0, -2, 0, REST, 0, -1};
bool   pat_accent[STEPS] = {1, 0, 0, 0, 0, 0, 1, 0, 0, 0, 0, 0, 1, 0, 0, 0};
bool   pat_slide[STEPS]  = {0, 0, 0, 1, 0, 0, 1, 0, 0, 0, 0, 1, 0, 0, 0, 0};

// Weighted pool for the generator: root-heavy A minor/phrygian
const int8_t NOTE_POOL[] = {0, 0, 0, 0, 0, 12, 12, 3, 3, 7, 10, -2, 5, 1, 15};
constexpr int NOTE_POOL_N = sizeof(NOTE_POOL) / sizeof(NOTE_POOL[0]);

uint32_t samples_into_step = 0;
int      current_step = -1;
int      bar_count = 0;
int      mutated_step = -1;         // highlighted on the OLED for one bar
bool     tie_out = false;           // current step slides into the next → hold gate

// ---- Drum patterns per BEAT level (bit s = step s) ----
//   0 off · 1 four-on-the-floor · 2 + offbeat hats · 3 + clap on 2 & 4
//   4 + 16th hats, offbeats open · 5 + extra kick, hats on every step

constexpr int BEAT_LEVELS = 6;
const uint16_t KICK_MASK[BEAT_LEVELS]  = {0, 0x1111, 0x1111, 0x1111, 0x1111, 0x5111};
const uint16_t CHAT_MASK[BEAT_LEVELS]  = {0, 0,      0x4444, 0x4444, 0xAAAA, 0xBBBB};
const uint16_t OHAT_MASK[BEAT_LEVELS]  = {0, 0,      0,      0,      0x4444, 0x4444};
const uint16_t CLAP_MASK[BEAT_LEVELS]  = {0, 0,      0,      0x1010, 0x1010, 0x1010};
int beat_level = 0;

// ---- Voice state ----

uint32_t osc_phase = 0;
uint32_t osc_inc = 0;
uint32_t osc_target_inc = 0;
bool     sliding = false;
constexpr int SLIDE_SHIFT = 10;     // τ ≈ 1024 samples ≈ 32 ms

enum AmpStage : uint8_t { AMP_RELEASE, AMP_ATTACK, AMP_HOLD };
AmpStage amp_stage = AMP_RELEASE;
int32_t  amp_q24 = 0;               // 1.0 = 1 << 24
int32_t  amp_peak_q24 = 0;
int32_t  amp_attack_step = 0;
int32_t  amp_hold_coef = 0;         // Q24 per-sample exponential decay coefficients
int32_t  amp_release_coef = 0;

int32_t  fenv_q24 = 0;
int32_t  fenv_coef = 0;
bool     cur_accent = false;

int32_t svf_low = 0;
int32_t svf_band = 0;

// Parameter targets (written once per buffer) and per-sample smoothed values (Q24)
int32_t cutoff_target_q24 = 0, cutoff_q24 = 0;
int32_t envamt_target_q24 = 0, envamt_q24 = 0;
int32_t reso_q16 = 0;
int     fenv_decay_ms = 250;

int32_t F_MIN = 0;
int32_t F_MAX = 0;

// ---- Drum state ----

constexpr int SINE_BITS = 10;
int16_t sine_lut[1 << SINE_BITS];

uint32_t kick_phase = 0;
int32_t  kick_amp_q24 = 0, kick_pitch_q24 = 0;
int32_t  kick_amp_coef = 0, kick_pitch_coef = 0;
uint32_t kick_base_inc = 0, kick_sweep_inc = 0;

uint32_t noise_state = 0x12345678;
int32_t  hat_lp = 0;
int32_t  hat_amp_q24 = 0, hat_coef = 0, hat_gain = 0;
int32_t  chat_coef = 0, ohat_coef = 0;

int32_t  clap_lp1 = 0, clap_lp2 = 0;
int32_t  clap_amp_q24 = 0, clap_coef = 0;
int32_t  clap_burst_coef = 0, clap_tail_coef = 0;
int32_t  clap_t = -1;               // samples since trigger, −1 = idle
constexpr int32_t CLAP_BURST_GAP = SAMPLE_RATE * 9 / 1000;

// ---- Pots: slow EMA for audio, fast EMA only for change detection ----

uint16_t pot_val[3]  = {0, 0, 0};
uint16_t pot_fast[3] = {0, 0, 0};
const int POT_PINS[3] = {POT_CUTOFF_PIN, POT_BEAT_PIN, POT_ENV_PIN};
static const char* const POT_NAMES[] = {"CUT", "BEAT", "ENV"};

int      active_pot_idx       = -1;
uint32_t pot_display_until_ms = 0;
constexpr int      POT_CHANGE_THRESH = 20;
constexpr uint32_t POT_DISPLAY_MS   = 2000;

bool     boot_prev = false;
uint32_t new_pattern_until_ms = 0;

static inline uint32_t inc_for_hz(float hz) {
  return (uint32_t)((double)hz * 4294967296.0 / (double)SAMPLE_RATE);
}

// Chamberlin coefficient f = 2·sin(π·fc / fs), at the oversampled filter rate
static int32_t hz_to_f_q16(float hz) {
  return (int32_t)(2.0f * sinf((float)PI * hz / (float)FILTER_RATE) * 65536.0f);
}

// Q24 coefficient for x -= x·c each sample → time constant of `ms`
static int32_t coef_for_ms(float ms) {
  float samples = ms * (float)SAMPLE_RATE / 1000.0f;
  if (samples < 1.0f) samples = 1.0f;
  return (int32_t)(16777216.0f / samples);
}

// Cubic soft clip, Q15 in/out (input beyond ±1.0 saturates)
static inline int32_t soft_clip(int32_t x) {
  if (x >  32768) x =  32768;
  if (x < -32768) x = -32768;
  int32_t x3 = (int32_t)(((int64_t)x * x * x) >> 30);
  int32_t y = (3 * x - x3) >> 1;
  return y > 32767 ? 32767 : y;
}

static void randomize_pattern() {
  for (int s = 0; s < STEPS; s++) {
    bool rest = (s % 4 != 0) && random(100) < 30;   // downbeats always play
    pat_note[s]   = rest ? REST : NOTE_POOL[random(NOTE_POOL_N)];
    pat_accent[s] = !rest && random(100) < 25;
    pat_slide[s]  = !rest && random(100) < 18;
  }
  mutated_step = -1;
}

static void mutate_pattern() {
  int s = random(STEPS);
  switch (random(4)) {
    case 0:
      pat_note[s] = NOTE_POOL[random(NOTE_POOL_N)];
      break;
    case 1:
      if (s % 4 != 0) pat_note[s] = (pat_note[s] == REST) ? NOTE_POOL[random(NOTE_POOL_N)] : REST;
      break;
    case 2:
      pat_accent[s] = !pat_accent[s];
      break;
    default:
      pat_slide[s] = !pat_slide[s];
      break;
  }
  mutated_step = s;
}

static void start_step(int step) {
  int prev = (step - 1 + STEPS) % STEPS;
  int next = (step + 1) % STEPS;
  bool has_note = pat_note[step] != REST;
  bool tie_in = pat_slide[prev] && pat_note[prev] != REST && has_note;
  tie_out = pat_slide[step] && has_note && pat_note[next] != REST;

  if (!has_note) {
    amp_stage = AMP_RELEASE;
    return;
  }

  osc_target_inc = semi_inc[pat_note[step] - SEMI_MIN];

  if (tie_in) {
    // 303 slide: pitch glides, envelopes keep running
    sliding = true;
    return;
  }

  // Fresh note: osc keeps its phase (no reset click), envelopes retrigger
  sliding = false;
  osc_inc = osc_target_inc;
  cur_accent = pat_accent[step];

  amp_peak_q24 = cur_accent ? (1 << 24) : (int32_t)(0.62f * (1 << 24));
  int32_t rise = amp_peak_q24 - amp_q24;
  if (rise > 0) {
    amp_attack_step = rise / (SAMPLE_RATE / 1000 * 2);   // 2 ms attack
    amp_stage = AMP_ATTACK;
  } else {
    amp_stage = AMP_HOLD;
  }

  fenv_q24 = 1 << 24;
  // Accent forces a short, punchy filter decay like the real 303
  int ms = cur_accent ? min(fenv_decay_ms, 200) : fenv_decay_ms;
  fenv_coef = coef_for_ms((float)ms);
}

static void trigger_drums(int step) {
  uint16_t bit = 1u << step;
  if (KICK_MASK[beat_level] & bit) {
    kick_amp_q24   = 1 << 24;
    kick_pitch_q24 = 1 << 24;
  }
  if (OHAT_MASK[beat_level] & bit) {
    hat_amp_q24 = 1 << 24;
    hat_coef    = ohat_coef;
    hat_gain    = 9000;
  } else if (CHAT_MASK[beat_level] & bit) {
    hat_amp_q24 = 1 << 24;
    hat_coef    = chat_coef;
    hat_gain    = (step % 4 == 2) ? 9000 : 5000;   // offbeats louder than 16ths
  }
  if (CLAP_MASK[beat_level] & bit) {
    clap_t = 0;
  }
}

static void read_pots() {
  int best = -1, best_d = POT_CHANGE_THRESH - 1;
  for (int i = 0; i < 3; i++) {
    uint16_t raw = (uint16_t)analogRead(POT_PINS[i]);
    pot_val[i]  = (uint16_t)((pot_val[i] * 7u + raw) >> 3);
    pot_fast[i] = (uint16_t)((pot_fast[i] + raw) >> 1);
    int d = abs((int)pot_fast[i] - (int)pot_val[i]);
    if (d > best_d) { best_d = d; best = i; }
  }
  if (best >= 0) {
    active_pot_idx       = best;
    pot_display_until_ms = millis() + POT_DISPLAY_MS;
  }

  float p_cut = pot_val[0] / 4095.0f;
  float p_env = pot_val[2] / 4095.0f;

  float cutoff_hz = 50.0f * powf(3000.0f / 50.0f, p_cut);
  cutoff_target_q24 = hz_to_f_q16(cutoff_hz) << 8;

  // ENV macro: depth up to +6 kHz worth of f, decay 80 ms → 1 s
  envamt_target_q24 = (int32_t)(p_env * (float)hz_to_f_q16(6000.0f)) << 8;
  fenv_decay_ms = 80 + (int)(p_env * p_env * 920.0f);

  // BEAT: 6 equal zones, with hysteresis so a pot resting on a boundary doesn't flicker
  constexpr int ZONE = 4096 / BEAT_LEVELS;
  constexpr int HYST = 60;
  int v = pot_val[1];
  int lo = beat_level * ZONE - HYST;
  int hi = (beat_level + 1) * ZONE + HYST;
  if (v < lo || v >= hi) {
    beat_level = v / ZONE;
    if (beat_level >= BEAT_LEVELS) beat_level = BEAT_LEVELS - 1;
  }
}

static void read_button() {
  bool down = digitalRead(BOOT_BTN_PIN) == LOW;
  if (down && !boot_prev) {
    randomize_pattern();
    new_pattern_until_ms = millis() + 800;
  }
  boot_prev = down;
}

static void render_display() {
  u8g2.clearBuffer();
  u8g2.setFont(u8g2_font_5x7_tr);

  u8g2.setCursor(0, 7);
  u8g2.print("303v2");
  u8g2.setCursor(34, 7);
  u8g2.print('D');
  u8g2.print(beat_level);
  u8g2.setCursor(52, 7);
  u8g2.print((int)BPM);

  // Step grid: playhead on top, pitch as height, accent = filled, slide = underline
  for (int s = 0; s < STEPS; s++) {
    int x = s * 4 + 4;
    if (s == current_step) u8g2.drawBox(x, 10, 3, 2);
    if (s == mutated_step) u8g2.drawPixel(x + 1, 13);
    if (pat_note[s] != REST) {
      int y = 28 - (pat_note[s] - SEMI_MIN) * 12 / (SEMI_MAX - SEMI_MIN);
      if (pat_accent[s]) u8g2.drawBox(x, y, 3, 3);
      else               u8g2.drawFrame(x, y, 3, 3);
    }
    if (pat_slide[s]) u8g2.drawHLine(x, 31, 4);
  }

  uint32_t now = millis();
  if (now < new_pattern_until_ms) {
    u8g2.setCursor(0, 39);
    u8g2.print("NEW PATTERN");
  } else if (now < pot_display_until_ms && active_pot_idx >= 0) {
    u8g2.setCursor(0, 39);
    u8g2.print(POT_NAMES[active_pot_idx]);
    u8g2.drawFrame(21, 34, 50, 4);
    int fill = (int)((uint32_t)pot_val[active_pot_idx] * 50 / 4095);
    if (fill > 0) u8g2.drawBox(21, 34, fill, 4);
  }

  u8g2.sendBuffer();
}

void setup() {
  Serial.begin(115200);
  pinMode(BOOT_BTN_PIN, INPUT_PULLUP);

  Wire.begin(5, 6);
  Wire.setClock(400000);
  u8g2.begin();

  for (int s = SEMI_MIN; s <= SEMI_MAX; s++) {
    semi_inc[s - SEMI_MIN] = inc_for_hz(110.0f * powf(2.0f, s / 12.0f));
  }
  for (int i = 0; i < (1 << SINE_BITS); i++) {
    sine_lut[i] = (int16_t)(32767.0f * sinf(2.0f * (float)PI * i / (1 << SINE_BITS)));
  }

  F_MIN = hz_to_f_q16(30.0f);
  F_MAX = hz_to_f_q16(9000.0f);
  reso_q16 = (int32_t)(RESO_Q * 65536.0f);
  amp_hold_coef    = coef_for_ms(900.0f);
  amp_release_coef = coef_for_ms(4.0f);

  // Kick: 45 Hz body, pitch drops from +150 Hz with τ 35 ms, long boomy amp τ 300 ms
  kick_base_inc   = inc_for_hz(45.0f);
  kick_sweep_inc  = inc_for_hz(150.0f);
  kick_pitch_coef = coef_for_ms(35.0f);
  kick_amp_coef   = coef_for_ms(300.0f);
  chat_coef       = coef_for_ms(28.0f);
  ohat_coef       = coef_for_ms(140.0f);
  clap_burst_coef = coef_for_ms(3.0f);
  clap_tail_coef  = coef_for_ms(110.0f);

  // Prime pot targets so the smoothers start where the knobs are
  for (int i = 0; i < 32; i++) read_pots();
  cutoff_q24 = cutoff_target_q24;
  envamt_q24 = envamt_target_q24;
  active_pot_idx = -1;
  pot_display_until_ms = 0;

  i2s.setPins(I2S_BCLK, I2S_LRC, I2S_DIN);
  if (!i2s.begin(I2S_MODE_STD, SAMPLE_RATE, I2S_DATA_BIT_WIDTH_16BIT, I2S_SLOT_MODE_MONO)) {
    Serial.println("I2S begin failed");
  } else {
    Serial.printf("Acid303v2: %d BPM, %d Hz\n", (int)BPM, SAMPLE_RATE);
  }
}

void loop() {
  read_pots();
  read_button();

  for (int i = 0; i < AUDIO_BUF; i++) {
    // ---- Sequencer ----
    if (samples_into_step == 0) {
      current_step = (current_step + 1) % STEPS;
      if (current_step == 0) {
        bar_count++;
        if (MUTATE_BARS > 0) {
          if (bar_count % MUTATE_BARS == 0) mutate_pattern();
          else mutated_step = -1;
        }
      }
      start_step(current_step);
      trigger_drums(current_step);
    }
    if (samples_into_step == GATE_SAMPLES && !tie_out) amp_stage = AMP_RELEASE;
    if (++samples_into_step >= SAMPLES_PER_STEP) samples_into_step = 0;

    // ---- Parameter smoothing (τ ≈ 128 samples ≈ 4 ms) ----
    cutoff_q24 += (cutoff_target_q24 - cutoff_q24) >> 7;
    envamt_q24 += (envamt_target_q24 - envamt_q24) >> 7;

    // ---- Oscillator: PolyBLEP saw ----
    if (sliding) {
      int32_t d = (int32_t)(osc_target_inc - osc_inc);
      osc_inc += d >> SLIDE_SHIFT;
      if (d > -1024 && d < 1024) { osc_inc = osc_target_inc; sliding = false; }
    }
    int32_t t  = (int32_t)(osc_phase >> 16);   // Q16 0..1
    int32_t dt = (int32_t)(osc_inc >> 16);
    int32_t saw = (t << 1) - 65536;            // Q16 −1..1
    if (dt > 0) {
      if (t < dt) {
        int32_t x = (t << 16) / dt;
        saw -= x + x - (int32_t)(((int64_t)x * x) >> 16) - 65536;
      } else if (t > 65536 - dt) {
        int32_t x = (int32_t)((int64_t)(t - 65536) * 65536 / dt);
        saw -= (int32_t)(((int64_t)x * x) >> 16) + x + x + 65536;
      }
    }
    osc_phase += osc_inc;
    saw >>= 1;                                 // Q15

    // ---- Amp envelope ----
    switch (amp_stage) {
      case AMP_ATTACK:
        amp_q24 += amp_attack_step;
        if (amp_q24 >= amp_peak_q24) { amp_q24 = amp_peak_q24; amp_stage = AMP_HOLD; }
        break;
      case AMP_HOLD:
        amp_q24 -= (int32_t)(((int64_t)amp_q24 * amp_hold_coef) >> 24);
        break;
      default:
        amp_q24 -= (int32_t)(((int64_t)amp_q24 * amp_release_coef) >> 24);
        break;
    }
    int32_t voice = (saw * (amp_q24 >> 9)) >> 15;

    // ---- Filter envelope → cutoff ----
    fenv_q24 -= (int32_t)(((int64_t)fenv_q24 * fenv_coef) >> 24);
    int32_t env_amt = envamt_q24 >> 8;
    if (cur_accent) env_amt += env_amt >> 1;
    int32_t f = (cutoff_q24 >> 8) + (int32_t)(((int64_t)(fenv_q24 >> 8) * env_amt) >> 16);
    if (f < F_MIN) f = F_MIN;
    if (f > F_MAX) f = F_MAX;

    // ---- 2× oversampled Chamberlin SVF ----
    for (int k = 0; k < 2; k++) {
      svf_low += (int32_t)(((int64_t)f * svf_band) >> 16);
      int32_t high = voice - svf_low - (int32_t)(((int64_t)reso_q16 * svf_band) >> 16);
      svf_band += (int32_t)(((int64_t)f * high) >> 16);
      if (svf_band >  (1 << 21)) svf_band =  (1 << 21);
      if (svf_band < -(1 << 21)) svf_band = -(1 << 21);
    }
    if (svf_low >  (1 << 21)) svf_low =  (1 << 21);
    if (svf_low < -(1 << 21)) svf_low = -(1 << 21);

    int32_t bass = soft_clip(svf_low);

    // ---- Drums ----
    // Kick: pitch-swept sine
    kick_pitch_q24 -= (int32_t)(((int64_t)kick_pitch_q24 * kick_pitch_coef) >> 24);
    kick_amp_q24   -= (int32_t)(((int64_t)kick_amp_q24   * kick_amp_coef)   >> 24);
    kick_phase += kick_base_inc + (uint32_t)(((uint64_t)kick_sweep_inc * (uint32_t)kick_pitch_q24) >> 24);
    int32_t kick = (sine_lut[kick_phase >> (32 - SINE_BITS)] * (kick_amp_q24 >> 9)) >> 15;
    // Drive into the soft clip: adds harmonics so the low end is audible on small speakers
    kick = soft_clip((kick * 3) >> 1);

    // Shared white noise (xorshift32)
    noise_state ^= noise_state << 13;
    noise_state ^= noise_state >> 17;
    noise_state ^= noise_state << 5;
    int32_t noise = (int32_t)noise_state >> 16;

    // Hats: noise minus its low-passed self → bright hiss
    hat_lp += (noise - hat_lp) >> 1;
    hat_amp_q24 -= (int32_t)(((int64_t)hat_amp_q24 * hat_coef) >> 24);
    int32_t hat = ((((noise - hat_lp) >> 1) * (hat_amp_q24 >> 9)) >> 15) * hat_gain >> 14;

    // Clap: band-passed noise, three quick bursts then a tail
    clap_lp1 += (noise - clap_lp1) >> 2;
    clap_lp2 += (clap_lp1 - clap_lp2) >> 4;
    if (clap_t >= 0) {
      if (clap_t == 0 || clap_t == CLAP_BURST_GAP || clap_t == 2 * CLAP_BURST_GAP) {
        clap_amp_q24 = 1 << 24;
        clap_coef = (clap_t == 2 * CLAP_BURST_GAP) ? clap_tail_coef : clap_burst_coef;
      }
      if (++clap_t > 2 * CLAP_BURST_GAP) clap_t = -1;
    }
    clap_amp_q24 -= (int32_t)(((int64_t)clap_amp_q24 * clap_coef) >> 24);
    int32_t clap = ((((clap_lp1 - clap_lp2) >> 1) * (clap_amp_q24 >> 9)) >> 15) * 3;

    // ---- Mix: kick ducks the bass (up to −55%), then glue clip + master ----
    int32_t duck_q16 = 65536 - (int32_t)(((int64_t)(kick_amp_q24 >> 8) * 36045) >> 16);
    bass = (int32_t)(((int64_t)bass * duck_q16) >> 16);
    int32_t mix = ((bass * 18) >> 5) + ((kick * 30) >> 5) + hat + clap;
    int32_t y = (soft_clip(mix) * 29) >> 5;    // ≈ 0.9 headroom
    audioBuf[i] = (int16_t)y;
  }

  i2s.write((uint8_t*)audioBuf, sizeof(audioBuf));

  static uint8_t buffer_count = 0;
  if (++buffer_count >= 4) {
    buffer_count = 0;
    render_display();
  }
}
