#include <Wire.h>
#include <Adafruit_GFX.h>
#include <Adafruit_SSD1306.h>

#define SCREEN_WIDTH   128
#define SCREEN_HEIGHT  32
#define OLED_RESET     -1
#define SCREEN_ADDRESS 0x3C

Adafruit_SSD1306 oled(SCREEN_WIDTH, SCREEN_HEIGHT, &Wire, OLED_RESET);

const int PIN_TRIG  = 23;
const int PIN_ECHO  = 18;
const int PIN_RELAY = 26;
const int PIN_BUZZ  = 27;

// ── TANK CONFIGURATION ────────────────────────────────────────────────
const float TANK_DEPTH_CM = 12.0;

// ── THRESHOLDS WITH SAFETY MARGIN + HYSTERESIS ─────────────────────────
// Your measured "full" readings bounced between 2.76-3.24 cm.
// FULL_TRIGGER_CM: pump turns OFF once distance drops to/below this.
//   Set slightly ABOVE your noisiest full reading (3.24) so it shuts off
//   reliably before actual overflow, not right in the middle of the noise.
const float FULL_TRIGGER_CM  = 3.5;

// RESUME_ABOVE_CM: pump only turns back ON once distance rises above
// this - well clear of the full-reading noise band, so it won't chatter.
const float RESUME_ABOVE_CM  = 5.5;

// LOW_TRIGGER_CM: alarm + ensure pump ON once distance reaches this
// (based on your empty-tank readings of ~11.2-11.7 cm)
const float LOW_TRIGGER_CM   = 10.5;

unsigned long lastSensorRead    = 0;
unsigned long lastDisplayUpdate = 0;
unsigned long lastBuzzToggle    = 0;

const unsigned long SENSOR_INTERVAL  = 500;
const unsigned long DISPLAY_INTERVAL = 500;
const unsigned long BUZZ_INTERVAL    = 400;

bool  buzzState         = false;
float rawDistance       = -1;
float waterLevelPercent = 0.0;
bool  pumpIsOn          = true;   // start assuming pump ON until proven full
bool  oledWorking       = false;

// Tracks whether we're currently in the "FULL" state, for hysteresis
bool  tankIsFull        = false;

void setup() {
  Serial.begin(115200);
  delay(500);

  Serial.println("=== Smart Water Tank Monitor Booting ===");

  pinMode(PIN_TRIG,  OUTPUT);
  pinMode(PIN_ECHO,  INPUT);
  pinMode(PIN_RELAY, OUTPUT);
  pinMode(PIN_BUZZ,  OUTPUT);

  digitalWrite(PIN_TRIG,  LOW);
  digitalWrite(PIN_BUZZ,  LOW);
  digitalWrite(PIN_RELAY, HIGH);   // pump ON by default at boot
  pumpIsOn = true;

  delay(300);
  Wire.begin(21, 22, 100000);
  delay(200);

  Serial.println("Initialising OLED...");
  int oledAttempts = 0;
  while (oledAttempts < 5) {
    if (oled.begin(SSD1306_SWITCHCAPVCC, SCREEN_ADDRESS)) {
      oledWorking = true;
      Serial.println("OLED found on attempt " + String(oledAttempts + 1));
      break;
    }
    oledAttempts++;
    Serial.println("OLED attempt " + String(oledAttempts) + " failed. Retrying...");
    delay(500);
  }

  if (!oledWorking) {
    Serial.println("WARNING: OLED not found. Continuing without display.");
    for (int i = 0; i < 3; i++) {
      digitalWrite(PIN_BUZZ, HIGH);
      delay(200);
      digitalWrite(PIN_BUZZ, LOW);
      delay(200);
    }
  } else {
    oled.clearDisplay();
    oled.display();
    oled.setTextSize(1);
    oled.setTextColor(SSD1306_WHITE);
    oled.setCursor(10, 5);
    oled.println("WATER MONITOR");
    oled.setCursor(20, 18);
    oled.println("Initialising...");
    oled.display();
    delay(1500);
  }

  Serial.println("System ready!");
}

float measureDistanceCm() {
  digitalWrite(PIN_TRIG, LOW);
  delayMicroseconds(4);
  digitalWrite(PIN_TRIG, HIGH);
  delayMicroseconds(10);
  digitalWrite(PIN_TRIG, LOW);

  long duration = pulseIn(PIN_ECHO, HIGH, 30000);
  if (duration == 0) return -1;

  return (float)duration / 58.0;
}

// Averages 3 quick readings to smooth out sensor noise/jitter
float measureDistanceSmoothed() {
  float sum = 0;
  int validCount = 0;

  for (int i = 0; i < 3; i++) {
    float d = measureDistanceCm();
    if (d >= 0) {
      sum += d;
      validCount++;
    }
    delay(20);
  }

  if (validCount == 0) return -1;
  return sum / validCount;
}

float calculateWaterLevel(float distanceCm) {
  if (distanceCm < 0) return 0.0;
  float levelPercent = ((TANK_DEPTH_CM - distanceCm) / TANK_DEPTH_CM) * 100.0;
  return constrain(levelPercent, 0.0, 100.0);
}

void updateDisplay(float distanceCm, bool pumpOn, String alertState) {
  if (!oledWorking) return;

  oled.clearDisplay();
  oled.setTextSize(1);
  oled.setTextColor(SSD1306_WHITE);

  oled.setCursor(0, 0);
  oled.print("DIST: ");
  oled.print(distanceCm, 1);
  oled.println(" cm");

  oled.setCursor(0, 11);
  oled.print("PUMP: ");
  oled.println(pumpOn ? "ON" : "OFF");

  oled.setCursor(0, 22);
  oled.print("ALERT: ");
  oled.println(alertState);

  oled.display();
}

void loop() {
  unsigned long now = millis();

  if (now - lastSensorRead >= SENSOR_INTERVAL) {
    lastSensorRead = now;

    rawDistance = measureDistanceSmoothed();

    Serial.print("Distance: ");
    Serial.print(rawDistance);
    Serial.print(" cm  |  Level: ");

    waterLevelPercent = calculateWaterLevel(rawDistance);

    Serial.print(waterLevelPercent, 1);
    Serial.println("%");
  }

  String alertState = "OK";

  if (rawDistance >= 0) {

    // ── HYSTERESIS LOGIC ────────────────────────────────────────────
    // Once full, STAY off until distance rises clearly above RESUME_ABOVE_CM.
    // This prevents flicker from noise right at the trigger point.
    if (!tankIsFull && rawDistance <= FULL_TRIGGER_CM) {
      tankIsFull = true;
    } else if (tankIsFull && rawDistance >= RESUME_ABOVE_CM) {
      tankIsFull = false;
    }

    if (tankIsFull) {
      digitalWrite(PIN_RELAY, HIGH);
      pumpIsOn   = false;
      alertState = "TANK FULL";
      digitalWrite(PIN_BUZZ, LOW);
      buzzState  = false;

    } else if (rawDistance >= LOW_TRIGGER_CM) {
      digitalWrite(PIN_RELAY, LOW);
      pumpIsOn   = true;
      alertState = "LOW WATER!";

      if (now - lastBuzzToggle >= BUZZ_INTERVAL) {
        lastBuzzToggle = now;
        buzzState = !buzzState;
        digitalWrite(PIN_BUZZ, buzzState ? HIGH : LOW);
      }

    } else {
      digitalWrite(PIN_RELAY, LOW);
      pumpIsOn   = true;
      alertState = "OK";
      digitalWrite(PIN_BUZZ, LOW);
      buzzState  = false;
    }
  }

  if (now - lastDisplayUpdate >= DISPLAY_INTERVAL) {
    lastDisplayUpdate = now;
    updateDisplay(rawDistance, pumpIsOn, alertState);
  }
}