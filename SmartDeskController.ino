/*
 * ============================================================
 *  Smart Desk Environment Controller
 *  Team: Menna Allah Rabei & Nadia Hossny
 *  Faculty: Computer Science and AI, PUA
 *  Date: April 2026
 *  Course: CS309 – Embedded Systems
 * ============================================================
 *
 *  PIN MAPPING (ATmega328P / Arduino UNO):
 *  ------------------------------------------------------------------
 *  COMPONENT               ARDUINO PIN     TYPE
 *  ------------------------------------------------------------------
 *  HC-SR04  TRIG           Pin 7           Digital Output
 *  HC-SR04  ECHO           Pin 8           Digital Input
 *  LM35     Output         Pin A0          Analog Input
 *  LDR      Middle (Divider) Pin A1        Analog Input
 *  Relay IN (Fan control)  Pin 4           Digital Output
 *  LED (Desk Lamp PWM)     Pin 9           PWM Output (OC1A)
 *  LCD SDA                 Pin A4          I2C Data
 *  LCD SCL                 Pin A5          I2C Clock
 *  ------------------------------------------------------------------
 *
 *  SYSTEM LOGIC:
 *  1. Poll HC-SR04 → if distance < 80cm → USER PRESENT
 *  2. If present:
 *       a. Read LM35 → if temp > TEMP_THRESHOLD → turn relay ON (fan)
 *       b. Read LDR  → map darkness to PWM → control LED brightness
 *  3. If NOT present → relay OFF, LED OFF (standby)
 *  4. LCD updates every 500 ms with live sensor values
 * ============================================================
 */

#include <Wire.h>
#include <LiquidCrystal_I2C.h>

// ─── I2C LCD (address 0x27, 16 cols, 2 rows) ────────────────
LiquidCrystal_I2C lcd(0x27, 16, 2);

// ─── Pin Definitions ────────────────────────────────────────
const uint8_t TRIG_PIN      = 7;   // HC-SR04 Trigger
const uint8_t ECHO_PIN      = 8;   // HC-SR04 Echo
const uint8_t RELAY_PIN     = 4;   // Relay IN (active-LOW relay: LOW = ON)
const uint8_t LED_PWM_PIN   = 9;   // Desk lamp LED (PWM)
const uint8_t LM35_PIN      = A0;  // LM35 analog output
const uint8_t LDR_PIN       = A1;  // LDR voltage-divider middle point

// ─── Thresholds ─────────────────────────────────────────────
const float    TEMP_THRESHOLD   = 30.0;  // °C – fan turns on above this
const uint16_t PRESENCE_CM      = 80;    // cm – user considered present below this
const uint16_t DARK_THRESHOLD   = 400;   // ADC raw – darker when BELOW this value
                                          // (LDR in voltage divider: less light → less voltage)

// ─── Timing ─────────────────────────────────────────────────
const uint32_t LCD_INTERVAL  = 500;   // ms between LCD refreshes
uint32_t       lastLcdUpdate = 0;

// ────────────────────────────────────────────────────────────
//  SETUP
// ────────────────────────────────────────────────────────────
void setup() {
  Serial.begin(9600);

  // Pin modes
  pinMode(TRIG_PIN,    OUTPUT);
  pinMode(ECHO_PIN,    INPUT);
  pinMode(RELAY_PIN,   OUTPUT);
  pinMode(LED_PWM_PIN, OUTPUT);

  // Safe initial state
  digitalWrite(RELAY_PIN, HIGH);  // Relay OFF (active-LOW module)
  analogWrite(LED_PWM_PIN, 0);    // LED OFF

  // Initialise LCD
  lcd.init();
  lcd.backlight();
  lcd.setCursor(0, 0);
  lcd.print("Smart Desk Ctrl");
  lcd.setCursor(0, 1);
  lcd.print("Initializing...");
  delay(1500);
  lcd.clear();
}

// ────────────────────────────────────────────────────────────
//  MAIN LOOP
// ────────────────────────────────────────────────────────────
void loop() {
  // 1. Measure distance (presence detection)
  uint16_t distanceCm = measureDistance();

  // 2. Read temperature (LM35)
  float tempC = readTemperature();

  // 3. Read ambient light (LDR)
  uint16_t lightRaw = analogRead(LDR_PIN);  // 0–1023

  // 4. Determine presence
  bool userPresent = (distanceCm > 0 && distanceCm < PRESENCE_CM);

  if (userPresent) {
    // ── Fan control ─────────────────────────────────────────
    if (tempC >= TEMP_THRESHOLD) {
      digitalWrite(RELAY_PIN, LOW);   // Relay ON → fan spins
    } else {
      digitalWrite(RELAY_PIN, HIGH);  // Relay OFF → fan stops
    }

    // ── LED brightness control (PWM) ─────────────────────────
    // lightRaw: lower value = darker room
    // When room is dark (lightRaw < DARK_THRESHOLD) → increase LED brightness
    uint8_t ledBrightness = 0;
    if (lightRaw < DARK_THRESHOLD) {
      // Map darkness to LED brightness (inverse relationship)
      // lightRaw = 0 (pitch black)  → brightness = 255 (full)
      // lightRaw = DARK_THRESHOLD   → brightness = 0
      ledBrightness = map(lightRaw, 0, DARK_THRESHOLD, 255, 0);
      ledBrightness = constrain(ledBrightness, 0, 255);
    }
    analogWrite(LED_PWM_PIN, ledBrightness);

  } else {
    // STANDBY: no user detected
    digitalWrite(RELAY_PIN, HIGH);  // Fan OFF
    analogWrite(LED_PWM_PIN, 0);    // LED OFF
  }

  // 5. Update LCD every LCD_INTERVAL ms
  uint32_t now = millis();
  if (now - lastLcdUpdate >= LCD_INTERVAL) {
    lastLcdUpdate = now;
    updateLCD(userPresent, tempC, lightRaw, distanceCm);
  }

  // 6. Debug output to Serial Monitor
  Serial.print("Dist: "); Serial.print(distanceCm); Serial.print("cm | ");
  Serial.print("Temp: "); Serial.print(tempC, 1);   Serial.print("C | ");
  Serial.print("Light: "); Serial.print(lightRaw);  Serial.print(" | ");
  Serial.print("Present: "); Serial.println(userPresent ? "YES" : "NO");

  delay(100);  // Short delay to reduce noise on ADC readings
}

// ────────────────────────────────────────────────────────────
//  FUNCTION: measureDistance()
//  Returns distance in cm measured by HC-SR04
//  Returns 9999 on timeout (no echo)
// ────────────────────────────────────────────────────────────
uint16_t measureDistance() {
  // Send 10 µs trigger pulse
  digitalWrite(TRIG_PIN, LOW);
  delayMicroseconds(2);
  digitalWrite(TRIG_PIN, HIGH);
  delayMicroseconds(10);
  digitalWrite(TRIG_PIN, LOW);

  // Measure echo pulse duration (timeout = 30 ms → ~510 cm max)
  uint32_t duration = pulseIn(ECHO_PIN, HIGH, 30000UL);

  if (duration == 0) return 9999;  // timeout / no object

  // Distance = (duration × speed_of_sound) / 2
  // speed of sound ≈ 0.0343 cm/µs
  uint16_t cm = (uint16_t)(duration * 0.0343 / 2.0);
  return cm;
}

// ────────────────────────────────────────────────────────────
//  FUNCTION: readTemperature()
//  LM35: 10 mV / °C, referenced to 5 V supply
//  ADC formula: tempC = (adcValue / 1023.0) × 5000 mV / 10 mV
// ────────────────────────────────────────────────────────────
float readTemperature() {
  uint16_t adcVal = analogRead(LM35_PIN);
  float millivolts = (adcVal / 1023.0) * 5000.0;
  float tempC = millivolts / 10.0;
  return tempC;
}

// ────────────────────────────────────────────────────────────
//  FUNCTION: updateLCD()
//  Line 1: Temp value + fan status
//  Line 2: Light level + presence status
// ────────────────────────────────────────────────────────────
void updateLCD(bool present, float temp, uint16_t light, uint16_t dist) {
  lcd.clear();

  // ── Row 0 ────────────────────────────────────────────────
  lcd.setCursor(0, 0);
  lcd.print("T:");
  lcd.print(temp, 1);
  lcd.print((char)223);  // degree symbol °
  lcd.print("C");

  // Fan status (show from column 9)
  lcd.setCursor(9, 0);
  bool fanOn = (present && temp >= TEMP_THRESHOLD);
  lcd.print("Fan:");
  lcd.print(fanOn ? "ON " : "OFF");

  // ── Row 1 ────────────────────────────────────────────────
  lcd.setCursor(0, 1);
  // Light percentage (0 = dark, 100 = bright)
  uint8_t lightPct = map(light, 0, 1023, 0, 100);
  lcd.print("L:");
  lcd.print(lightPct);
  lcd.print("% ");

  // Presence / state
  lcd.setCursor(7, 1);
  if (!present) {
    lcd.print("STANDBY  ");
  } else {
    lcd.print("ACTIVE   ");
  }
}
