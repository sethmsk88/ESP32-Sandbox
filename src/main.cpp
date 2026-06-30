#include <Arduino.h>

#define LED_RING
#define BOARD_ESP32_FEATHER

#define OTA_ENABLED
// #define PIN_FINDER  // Comment out to restore normal operation
#define ANIMATIONS

#ifndef PIN_FINDER
#include <FastLED.h>
#endif
#ifdef ANIMATIONS
#include <Preferences.h>
#endif
#ifdef OTA_ENABLED
#include "OTA.h"
volatile const char OTA_DEVICE_MARKER[] = "OTAID:" OTA_DEVICE_ID;
#endif

#ifdef LED_RING
  #define LED_TYPE WS2812
  #define NUM_LEDS 24
  #define COLOR_ORDER GRB
#endif

#ifdef ANIMATIONS
  #define DEFAULT_LED_COUNT 75  // default strip length if no saved config exists
  #define MAX_ANIM_LEDS    300  // max configurable strip length from OTA UI
  #define SK9822_DATA_PIN D6  // adjust pin numbers for your board
  #define SK9822_CLK_PIN  D8
  #define WS2812_DATA_PIN D0  // WS2812 comparison strip
  #define SK9822_ENABLED        // comment out to disable SK9822 strip
  // #define WS2812_ENABLED     // uncomment to enable WS2812 strip
  #define BTN_PREV D3           // navigate to previous animation
  #define BTN_NEXT D5           // navigate to next animation
#endif

#define DATA_PIN 10
#define BTN_PIN 9

int ledState = LOW; // tracks the current state of LED
int lastButtonState; // the previous state of button
int currentButtonState; // the current state of button

#ifndef PIN_FINDER
#ifdef ANIMATIONS
CRGB leds[MAX_ANIM_LEDS];
#else
CRGB leds[NUM_LEDS];
#endif
CRGB color;
#endif

// ============================================================
// PIN FINDER
// Cycles through safe GPIO pins sending a WS2812 pulse so you
// can visually identify which pin drives your LED strip.
// Toggle: comment/uncomment #define PIN_FINDER at the top.
// ============================================================
#ifdef PIN_FINDER
// GPIO pins safe to test as outputs on ESP32-D0WDQ6.
// Omits input-only pins (34-39), flash pins (6-11), and strapping pins (0, 2, 5, 12, 15).
static const uint8_t TEST_PINS[] = {
  4, 13, 14, 16, 17, 18, 19, 21, 22, 23, 25, 26, 27, 32, 33
};
static const uint8_t NUM_TEST_PINS = sizeof(TEST_PINS) / sizeof(TEST_PINS[0]);
static uint8_t pinIndex = 0;

// Bit-bang a WS2812 signal on the given pin.
// Timing is approximate but sufficient to trigger the LED strip.
void ws2812Send(uint8_t pin, uint32_t grbColor, uint16_t numLeds) {
  digitalWrite(pin, LOW);
  delayMicroseconds(60);
  for (uint16_t led = 0; led < numLeds; led++) {
    for (int bit = 23; bit >= 0; bit--) {
      if ((grbColor >> bit) & 1) {
        digitalWrite(pin, HIGH);
        delayMicroseconds(1);
        digitalWrite(pin, LOW);
      } else {
        digitalWrite(pin, HIGH);
        digitalWrite(pin, LOW);
        delayMicroseconds(1);
      }
    }
  }
  digitalWrite(pin, LOW);
}

void pinFinderSetup() {
  Serial.println("=== PIN FINDER MODE ===");
  Serial.println("Each pin will be tested for 2 seconds. Watch the LEDs and note the pin number printed here.");
}

void pinFinderLoop() {
  uint8_t pin = TEST_PINS[pinIndex];
  Serial.print("Testing DATA_PIN = ");
  Serial.println(pin);

  pinMode(pin, OUTPUT);
  ws2812Send(pin, 0x00FF0000, NUM_LEDS); // GRB red = full green channel
  delay(2000);
  ws2812Send(pin, 0x00000000, NUM_LEDS); // blank
  pinMode(pin, INPUT);

  pinIndex = (pinIndex + 1) % NUM_TEST_PINS;
  if (pinIndex == 0) Serial.println("--- Cycled all pins, repeating ---");
}
#endif
// ============================================================

// ============================================================
// ANIMATIONS
// FastLED animation suite; works with any registered strip.
// Eleven animations:
//   0 – Meteor:            fast comet with a fading trail
//   1 – Sine scroll:       smooth rainbow wave at full refresh rate
//   2 – Twinkle:           random sparkle at max fps
//   3 – Color wipe:        fill strip LED-by-LED as fast as possible
//   4 – Strobe:            full-strip white/black at max refresh rate
//   5 – Bouncing ball:     sub-pixel physics, smooth on SK9822
//   6 – Plasma:            layered sine waves producing a colour field
//   7 – VU meter:          rapidly bouncing level bar
//   8 – Random pixel race: all LEDs chasing random targets simultaneously
//   9 – RGB test:          cycles R/G/B/W/Off to verify channel wiring
//  10 – White breathe:     pulses 20%→80% white over 6 s (power draw test)
// Buttons: BTN_PREV (D3) = prev, BTN_NEXT (D5) = next
// Toggle: comment/uncomment #define ANIMATIONS at the top.
// ============================================================
#ifdef ANIMATIONS

static const uint16_t MIN_ANIM_LEDS = 1;
static const char* LED_CFG_NAMESPACE = "animcfg";
static const char* LED_CFG_KEY_COUNT = "led_count";
static uint16_t activeLedCount = DEFAULT_LED_COUNT;

static uint16_t clampLedCount(int32_t count) {
  if (count < (int32_t)MIN_ANIM_LEDS) return MIN_ANIM_LEDS;
  if (count > (int32_t)MAX_ANIM_LEDS) return MAX_ANIM_LEDS;
  return (uint16_t)count;
}

static void loadLedConfig() {
  Preferences prefs;
  if (!prefs.begin(LED_CFG_NAMESPACE, true)) {
    activeLedCount = DEFAULT_LED_COUNT;
    return;
  }
  activeLedCount = clampLedCount((int32_t)prefs.getUShort(LED_CFG_KEY_COUNT, DEFAULT_LED_COUNT));
  prefs.end();
}

static bool saveLedConfig(uint16_t newCount) {
  Preferences prefs;
  if (!prefs.begin(LED_CFG_NAMESPACE, false)) {
    return false;
  }
  bool ok = prefs.putUShort(LED_CFG_KEY_COUNT, clampLedCount((int32_t)newCount)) > 0;
  prefs.end();
  return ok;
}

static uint16_t otaGetLedCount() {
  return activeLedCount;
}

static bool otaSetLedCount(uint16_t newCount) {
  uint16_t clamped = clampLedCount((int32_t)newCount);
  if (!saveLedConfig(clamped)) {
    return false;
  }
  activeLedCount = clamped;
  return true;
}

static uint8_t animIndex          = 0;
static const uint8_t NUM_ANIMS    = 11;

// ── FPS reporting ────────────────────────────────────────────
#define FPS_REPORT_INTERVAL_MS 6000UL
static uint32_t fpsLastPrintMs = 0;
static uint32_t fpsFrameCount  = 0;

// ── Button debounce ──────────────────────────────────────────
#define BTN_DEBOUNCE_MS 50UL
static int      prevBtnState   = HIGH;
static int      nextBtnState   = HIGH;
static uint32_t prevDebounceMs = 0;
static uint32_t nextDebounceMs = 0;

// Returns true once per press (falling-edge detection with debounce)
bool btnPressed(uint8_t pin, int &lastState, uint32_t &debounceMs, uint32_t now) {
  int reading = digitalRead(pin);
  if (reading != lastState && now - debounceMs > BTN_DEBOUNCE_MS) {
    lastState  = reading;
    debounceMs = now;
    return reading == LOW;
  }
  return false;
}

// ── Animation 0: Meteor ─────────────────────────────────────
// A bright comet laps the strip with a fading trail. Speed is
// set in LEDs/ms; try increasing it to show SK9822's headroom.
static float    meteorPos    = 0.0f;
static uint32_t meteorLastMs = 0;

void meteorAnim() {
  uint32_t now = millis();
  float dt = (float)(now - meteorLastMs);
  meteorLastMs = now;

  meteorPos = fmodf(meteorPos + dt * 0.5f, (float)activeLedCount); // 0.5 LEDs/ms ≈ 1 lap/sec

  fadeToBlackBy(leds, activeLedCount, 80);
  int head = (int)meteorPos;
  leds[head]                    = CRGB(255, 240, 180); // warm-white head
  leds[(head + 1) % activeLedCount] += CRGB(50,  48,  36);  // soft glow just ahead

  FastLED.show();
}

// ── Animation 1: Sine scroll ────────────────────────────────
// A rainbow sine wave scrolls across the strip. The phase
// advances every millisecond, producing a fluid ripple that
// would stutter badly at WS2812 speeds.
static float    sinePhase     = 0.0f;
static uint32_t sineLastMs    = 0;
static float    sineMinSpeed  = 0.006f;  // rad/ms — slowest scroll speed
static float    sineMaxSpeed  = 0.050f;  // rad/ms — fastest scroll speed
static uint32_t sinePeriodMs  = 8000UL; // ms — time for one slow→fast→slow cycle

void sineScrollAnim() {
  uint32_t now = millis();
  float dt = (float)(now - sineLastMs);
  sineLastMs = now;

  // Oscillate scroll speed between sineMinSpeed and sineMaxSpeed over sinePeriodMs
  float t = (float)(now % sinePeriodMs) / (float)sinePeriodMs; // 0..1 over one period
  float speed = sineMinSpeed + (sineMaxSpeed - sineMinSpeed) * (sinf(t * 2.0f * PI) * 0.5f + 0.5f);
  sinePhase += speed * dt;

  for (int i = 0; i < activeLedCount; i++) {
    float v = sinf(sinePhase + (float)i * (2.0f * PI / activeLedCount));
    uint8_t brightness = (uint8_t)((v + 1.0f) * 0.5f * 255.0f);
    uint8_t hue = (uint8_t)(i * 8) + (uint8_t)(sinePhase * 20.0f);
    leds[i] = ColorFromPalette(RainbowColors_p, hue, brightness);
  }

  FastLED.show();
}

// ── Animation 2: Twinkle ────────────────────────────────────
// LEDs randomly flash and fade every frame. At SK9822 refresh
// rates this looks like liquid shimmer; WS2812 produces obvious
// flicker artifacts at the same update interval.
void twinkleAnim() {
  fadeToBlackBy(leds, activeLedCount, 15);
  for (int i = 0; i < 4; i++) {
    leds[random16(activeLedCount)] = CHSV(random8(), 200, 255);
  }
  FastLED.show();
}

// ── Animation 3: Color Wipe ─────────────────────────────────
// Fills the strip one LED at a time then clears it, cycling hue
// each pass. Running flat-out, SK9822 completes each wipe
// noticeably faster than WS2812.
static int     wipePos     = 0;
static bool    wipeFilling = true;
static uint8_t wipeHue     = 0;

void colorWipeAnim() {
  if (wipeFilling) {
    leds[wipePos] = CHSV(wipeHue, 255, 220);
    if (++wipePos >= activeLedCount) { wipePos = activeLedCount - 1; wipeFilling = false; }
  } else {
    leds[wipePos] = CRGB::Black;
    if (--wipePos < 0) { wipePos = 0; wipeFilling = true; wipeHue += 40; }
  }
  FastLED.show();
}

// ── Animation 4: Strobe ─────────────────────────────────────
// Toggles full white/black every single frame. SK9822 achieves
// 500+ Hz; WS2812 tops out ~100 Hz and ghosts at higher rates.
static bool strobeOn = false;

void strobeAnim() {
  fill_solid(leds, activeLedCount, strobeOn ? CRGB::White : CRGB::Black);
  strobeOn = !strobeOn;
  FastLED.show();
}

// ── Animation 5: Bouncing Ball ───────────────────────────────
// Physics ball with gravity and damped bouncing. Sub-pixel
// interpolation between adjacent LEDs produces smooth motion on
// SK9822 that WS2812 renders as visible stepping.
static float    ballPos    = 0.0f;
static float    ballVel    = 0.0f;
static uint32_t ballLastMs = 0;

void bouncingBallAnim() {
  uint32_t now = millis();
  float dt = (float)(now - ballLastMs);
  ballLastMs = now;

  const float gravity = 0.0004f; // LEDs/ms²
  ballVel += gravity * dt;
  ballPos += ballVel * dt;

  if (ballPos >= (float)(activeLedCount - 1)) {
    ballPos = (float)(activeLedCount - 1);
    ballVel = -ballVel * 0.8f;
    if (fabsf(ballVel) < 0.05f) ballVel = -0.18f; // re-kick when nearly stopped
  }
  if (ballPos < 0.0f) { ballPos = 0.0f; ballVel = fabsf(ballVel); }

  fill_solid(leds, activeLedCount, CRGB::Black);
  int     pos  = (int)ballPos;
  uint8_t frac = (uint8_t)((ballPos - (float)pos) * 255.0f);
  leds[pos]                    = CRGB(255 - frac, 60, frac);  // sub-pixel blend
  if (pos + 1 < activeLedCount) leds[pos + 1] = CRGB(frac, 60, 255 - frac);
  FastLED.show();
}

// ── Animation 6: Plasma ──────────────────────────────────────
// Layered sine waves mapped to hue create a morphing colour field.
// Heavy per-frame computation means WS2812 falls behind and the
// two strips visibly drift out of phase over time.
static float    plasmaTime   = 0.0f;
static uint32_t plasmaLastMs = 0;

void plasmaAnim() {
  uint32_t now = millis();
  plasmaTime += (float)(now - plasmaLastMs) * 0.0008f;
  plasmaLastMs = now;

  for (int i = 0; i < activeLedCount; i++) {
    float x = (float)i / (float)activeLedCount;
    float v = sinf(x * 6.28f + plasmaTime)
            + sinf(x * 12.57f - plasmaTime * 1.3f)
            + sinf((x + plasmaTime * 0.4f) * 9.42f);
    leds[i] = CHSV((uint8_t)((v + 3.0f) * (255.0f / 6.0f)), 240, 200);
  }
  FastLED.show();
}

// ── Animation 7: VU Meter ────────────────────────────────────
// A simulated audio level bar driven by layered sines. The bar
// oscillates rapidly; WS2812 misses fast peaks so the two strips
// diverge noticeably at high oscillation rates.
static float    vuTime   = 0.0f;
static uint32_t vuLastMs = 0;

void vuMeterAnim() {
  uint32_t now = millis();
  vuTime += (float)(now - vuLastMs) * 0.004f;
  vuLastMs = now;

  float level = (sinf(vuTime) * 0.5f + 0.5f)
              * (sinf(vuTime * 2.7f) * 0.25f + 0.75f);
  int barLen = (int)(level * (float)activeLedCount);

  fill_solid(leds, activeLedCount, CRGB::Black);
  for (int i = 0; i < barLen && i < activeLedCount; i++) {
    leds[i] = CHSV((uint8_t)map(i, 0, activeLedCount - 1, 96, 0), 255, 200); // green→red
  }
  FastLED.show();
}

// ── Animation 8: Random Pixel Race ───────────────────────────
// Every LED simultaneously chases an independent random target
// colour. All LEDs changing every single frame maximally stresses
// the WS2812 bit-bang timing.
static CRGB raceTargets[MAX_ANIM_LEDS];
static bool raceInit = false;

void randomPixelRaceAnim() {
  if (!raceInit) {
    for (int i = 0; i < activeLedCount; i++) {
      raceTargets[i] = CHSV(random8(), 220, 255);
      leds[i]        = CRGB::Black;
    }
    raceInit = true;
  }

  for (int i = 0; i < activeLedCount; i++) {
    leds[i] = blend(leds[i], raceTargets[i], 6);
    if (abs((int)leds[i].r - (int)raceTargets[i].r) +
        abs((int)leds[i].g - (int)raceTargets[i].g) +
        abs((int)leds[i].b - (int)raceTargets[i].b) < 12) {
      raceTargets[i] = CHSV(random8(), 220, 255);
    }
  }
  FastLED.show();
}

// ── Animation 9: RGB Color Test ──────────────────────────────
// Holds each solid colour for RGB_TEST_HOLD_MS then advances.
// Serial prints the expected colour and raw CRGB values so you
// can verify what the strip actually shows and diagnose wiring
// or colour-order issues (e.g. blue showing as a different hue).
static const uint32_t RGB_TEST_HOLD_MS = 2000UL;
static const CRGB RGB_TEST_COLORS[] = {
  CRGB(255,   0,   0),  // Red
  CRGB(  0, 255,   0),  // Green
  CRGB(  0,   0, 255),  // Blue
  CRGB(255, 255, 255),  // White
};
static const char* RGB_TEST_NAMES[] = {
  "RED   CRGB(255,   0,   0)",
  "GREEN CRGB(  0, 255,   0)",
  "BLUE  CRGB(  0,   0, 255)",
  "WHITE CRGB(255, 255, 255)",
  "OFF   CRGB(  0,   0,   0)",
};
static const uint8_t RGB_TEST_STEPS = 5;
static uint8_t  rgbTestStep   = 0;
static uint32_t rgbTestLastMs = 0;

void rgbTestAnim() {
  uint32_t now = millis();
  if (now - rgbTestLastMs >= RGB_TEST_HOLD_MS) {
    rgbTestStep   = (rgbTestStep + 1) % RGB_TEST_STEPS;
    rgbTestLastMs = now;
    Serial.print("[RGB TEST] ");
    Serial.println(RGB_TEST_NAMES[rgbTestStep]);
    if (rgbTestStep == 2) // Blue step
      Serial.println("  ^ If this does not look blue, the colour order or wiring may be wrong.");
  }
  fill_solid(leds, activeLedCount, RGB_TEST_COLORS[rgbTestStep]);
  FastLED.show();
}

// ── Animation 10: White Breathe ─────────────────────────────
// Pulses all LEDs from 20% to 80% brightness over 6 seconds
// (3 s up, 3 s down). Useful for observing power-related colour
// shifts under a controlled, repeatable load.
#define WHITE_BREATHE_MIN_PCT  0.20f  // 20 % brightness floor
#define WHITE_BREATHE_MAX_PCT  1.00f  // 100 % brightness ceiling
#define WHITE_BREATHE_PERIOD   6000UL // ms for one full cycle

void whiteBreatheAnim() {
  float phase = (float)(millis() % WHITE_BREATHE_PERIOD) / (float)WHITE_BREATHE_PERIOD;
  // cosine gives min at phase=0, peak at phase=0.5, min at phase=1
  float t = (1.0f - cosf(phase * 2.0f * PI)) * 0.5f; // 0..1
  uint8_t b = (uint8_t)((WHITE_BREATHE_MIN_PCT + (WHITE_BREATHE_MAX_PCT - WHITE_BREATHE_MIN_PCT) * t) * 255.0f);
  fill_solid(leds, activeLedCount, CRGB(b, b, b));
  FastLED.show();
}

// ── Shared switch helper ─────────────────────────────────────
void switchAnim(uint8_t newIndex) {
  animIndex = newIndex % NUM_ANIMS;
  fill_solid(leds, activeLedCount, CRGB::Black);
  uint32_t now = millis();
  meteorLastMs = now;
  sineLastMs   = now;
  ballLastMs   = now;
  plasmaLastMs = now;
  vuLastMs     = now;
  wipePos      = 0;
  wipeFilling  = true;
  strobeOn     = false;
  raceInit     = false;
  rgbTestStep   = 0;
  rgbTestLastMs  = now;
  fpsFrameCount  = 0;
  fpsLastPrintMs = now;
  Serial.print("Animation -> ");
  Serial.println(animIndex);
}

// ── Lifecycle ────────────────────────────────────────────────
void animSetup() {
  // Both controllers share the same leds[] array; FastLED.show() pushes to both.
#ifdef SK9822_ENABLED
  FastLED.addLeds<SK9822, SK9822_DATA_PIN, SK9822_CLK_PIN, BGR>(leds, activeLedCount);
#endif
#ifdef WS2812_ENABLED
  FastLED.addLeds<WS2812, WS2812_DATA_PIN, GRB>(leds, activeLedCount);
#endif
#if defined(SK9822_ENABLED) && defined(WS2812_ENABLED)
  FastLED.setMaxPowerInVoltsAndMilliamps(5, 2000); // both strips
#else
  FastLED.setMaxPowerInVoltsAndMilliamps(5, 1000); // one strip
#endif
  FastLED.setBrightness(80);
  fill_solid(leds, activeLedCount, CRGB::Black);
  FastLED.show();

  pinMode(BTN_PREV, INPUT_PULLUP);
  pinMode(BTN_NEXT, INPUT_PULLUP);

  uint32_t now = millis();
  meteorLastMs = now;
  sineLastMs   = now;
}

void animLoop() {
  uint32_t now = millis();

  fpsFrameCount++;
  if (now - fpsLastPrintMs >= FPS_REPORT_INTERVAL_MS) {
    float elapsed = (float)(now - fpsLastPrintMs) / 1000.0f;
    Serial.print("[FPS] Anim ");
    Serial.print(animIndex);
    Serial.print(" | ");
    Serial.print((float)fpsFrameCount / elapsed, 1);
    Serial.println(" fps");
    fpsFrameCount  = 0;
    fpsLastPrintMs = now;
  }

  if (btnPressed(BTN_PREV, prevBtnState, prevDebounceMs, now))
    switchAnim(animIndex + NUM_ANIMS - 1); // wrap backward

  if (btnPressed(BTN_NEXT, nextBtnState, nextDebounceMs, now))
    switchAnim(animIndex + 1);             // wrap forward

  switch (animIndex) {
    case 0: rgbTestAnim();         break;
    case 1: meteorAnim();          break;
    case 2: sineScrollAnim();      break;
    case 3: twinkleAnim();         break;
    case 4: colorWipeAnim();       break;
    case 5: strobeAnim();          break;
    case 6: bouncingBallAnim();    break;
    case 7: plasmaAnim();          break;
    case 8: vuMeterAnim();         break;
    case 9: randomPixelRaceAnim(); break;
    case 10: whiteBreatheAnim();   break;
  }
}
#endif
// ============================================================

void setup() {
  Serial.begin(115200);

#ifdef PIN_FINDER
  pinFinderSetup();
  return;
#endif

#ifdef ANIMATIONS
  loadLedConfig();
#endif

  #ifdef OTA_ENABLED
    startOTAMode();
    #ifdef ANIMATIONS
      setOTAConfigCallbacks(otaGetLedCount, otaSetLedCount, MAX_ANIM_LEDS);
    #endif
  #endif

#ifdef ANIMATIONS
  animSetup();
#endif

  pinMode(BTN_PIN, INPUT);  // Set button pin to input mode

#if !defined(PIN_FINDER) && !defined(ANIMATIONS)
  FastLED.addLeds<LED_TYPE, DATA_PIN, COLOR_ORDER>(leds, NUM_LEDS);
  FastLED.setMaxPowerInVoltsAndMilliamps(5, 1500);
  FastLED.setBrightness(20);

  color = CRGB::DarkRed;

  fill_solid(leds, NUM_LEDS, color);
  FastLED.show();

  currentButtonState = digitalRead(BTN_PIN);
#endif
}



void loop() {
#ifdef PIN_FINDER
  pinFinderLoop();
  return;
#endif

  #ifdef OTA_ENABLED
    handleOTALoop();
  #endif

#ifdef ANIMATIONS
  animLoop();
  return;
#endif

  EVERY_N_SECONDS(1) {
    Serial.println(millis());
  }

  /*static int pos = 0;

  EVERY_N_MILLIS(10)
  {
    pos = (pos + 1) % NUM_LEDS;

    //fadeToBlackBy(leds, NUM_LEDS, 200);
    fill_solid(leds, NUM_LEDS, CRGB::Black);
    leds[pos] = color;
  }
  */
#ifndef PIN_FINDER
  fill_solid(leds, NUM_LEDS, CRGB::DarkRed);

  FastLED.show();
#endif

  /*************
  lastButtonState    = currentButtonState;                // save the last state
  currentButtonState = digitalRead(BTN_PIN); // read new state
    
  if(lastButtonState == HIGH && currentButtonState == LOW) {
    Serial.print("The button is pressed: ");
  
    // toggle state of LED
    if(ledState == LOW) {
      ledState = HIGH;
      fill_solid(leds, NUM_LEDS, color);
      Serial.println("Turning LED on");
    }
    else {
      ledState = LOW;
      fill_solid(leds, NUM_LEDS, CRGB::Black);
      Serial.println("Turning LED off");
    }

    FastLED.show();
  }
  ***************/

  #ifdef BOARD_ESP32_FEATHER
    delay(1); // Fix for Nano ESP32 timing issue
  #endif
}








