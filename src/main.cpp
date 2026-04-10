#include <Arduino.h>
#include <FastLED.h>
#include "OTA.h"

#define LED_RING
#define BOARD_ESP32_FEATHER

// #define OTA_ENABLED

#ifdef LED_RING
  #define LED_TYPE WS2812
  #define NUM_LEDS 24
  #define COLOR_ORDER GRB
#endif

#ifdef SMALL_LED_STRIP
  #define LED_TYPE WS2812
  #define NUM_LEDS 64
  #define COLOR_ORDER GRB
#endif

#define DATA_PIN 10
#define BTN_PIN 9

int ledState = LOW; // tracks the current state of LED
int lastButtonState; // the previous state of button
int currentButtonState; // the current state of button

CRGB leds[NUM_LEDS];
CRGB color;

void setup() {
  Serial.begin(115200);
  
  #ifdef OTA_ENABLED
    setupOTAUpdateAndSerialMonitor();
  #endif

  pinMode(BTN_PIN, INPUT);  // Set button pin to input mode

  FastLED.addLeds<LED_TYPE, DATA_PIN, COLOR_ORDER>(leds, NUM_LEDS);
  FastLED.setMaxPowerInVoltsAndMilliamps(5, 800);
  FastLED.setBrightness(20);

  color = CRGB::DarkRed;

  fill_solid(leds, NUM_LEDS, color);
  FastLED.show();

  currentButtonState = digitalRead(BTN_PIN);
}



void loop() {
  #ifdef OTA_ENABLED
    ElegantOTA.loop();
    webSerialLoop();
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
  fill_solid(leds, NUM_LEDS, CRGB::DarkRed);

  FastLED.show();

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







