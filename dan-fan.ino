#include <pwm.h>
#include <stdlib.h>
#include <string.h>

constexpr int FAN_PWM_PIN = 9;
constexpr int DEFAULT_FAN_SPEED_PERCENT = 25;
constexpr int MINIMUM_FAN_SPEED_PERCENT = 0;
constexpr float FAN_PWM_FREQUENCY_HZ = 25000.0f;
constexpr unsigned long TEMPERATURE_TIMEOUT_MS = 15000;

struct FanCurvePoint {
  float temperatureC;
  int fanPercent;
};

// Kurve fuer einen 4-Pin-5-V-Luefter. Unter 30 Grad laeuft er leise
// weiter; ab 55 Grad wird die warme Gehaeuseluft schnell abgefuehrt.
// Zwischen den Punkten wird linear interpoliert.
constexpr FanCurvePoint FAN_CURVE[] = {
    {30.0f, 25},
    {35.0f, 35},
    {40.0f, 50},
    {45.0f, 70},
    {50.0f, 85},
    {55.0f, 100},
};
constexpr size_t FAN_CURVE_POINT_COUNT =
    sizeof(FAN_CURVE) / sizeof(FAN_CURVE[0]);

bool manualMode = false;
bool serialInputInvalid = false;
char serialInput[32];
int serialInputLength = 0;
int currentFanSpeedPercent = -1;
unsigned long lastTemperatureAt = 0;

PwmOut fanPwm(FAN_PWM_PIN);

void setFanSpeed(int percent) {
  percent = constrain(percent, MINIMUM_FAN_SPEED_PERCENT, 100);
  if (percent == currentFanSpeedPercent) {
    return;
  }

  currentFanSpeedPercent = percent;
  fanPwm.pulse_perc(static_cast<float>(percent));
}

int fanSpeedForTemperature(float temperatureC) {
  if (temperatureC <= FAN_CURVE[0].temperatureC) {
    return FAN_CURVE[0].fanPercent;
  }

  for (size_t i = 1; i < FAN_CURVE_POINT_COUNT; ++i) {
    if (temperatureC <= FAN_CURVE[i].temperatureC) {
      const FanCurvePoint &lower = FAN_CURVE[i - 1];
      const FanCurvePoint &upper = FAN_CURVE[i];
      const float position = (temperatureC - lower.temperatureC) /
                             (upper.temperatureC - lower.temperatureC);
      return static_cast<int>(lower.fanPercent +
                              position * (upper.fanPercent - lower.fanPercent) +
                              0.5f);
    }
  }

  return FAN_CURVE[FAN_CURVE_POINT_COUNT - 1].fanPercent;
}

void setAutomaticMode() {
  manualMode = false;
}

void processSerialInput() {
  if (serialInputLength == 0) {
    return;
  }

  serialInput[serialInputLength] = '\0';

  // "TEMP " macht das Protokoll eindeutig. Der Daemon sendet die aktuelle
  // Sensortemperatur in Grad Celsius, zum Beispiel "TEMP 38.5".
  if (strncmp(serialInput, "TEMP ", 5) == 0) {
    if (serialInputInvalid) {
      Serial.println("ERR expected: TEMP <degrees C>");
      return;
    }

    char *valueEnd = nullptr;
    const float temperatureC = strtof(serialInput + 5, &valueEnd);

    while (*valueEnd == ' ' || *valueEnd == '\t') {
      ++valueEnd;
    }

    if (valueEnd == serialInput + 5 || *valueEnd != '\0' ||
        temperatureC < -20.0f || temperatureC > 120.0f) {
      Serial.println("ERR expected: TEMP <degrees C>");
      return;
    }

    setAutomaticMode();
    setFanSpeed(fanSpeedForTemperature(temperatureC));
    lastTemperatureAt = millis();

    Serial.print("OK temp=");
    Serial.print(temperatureC, 1);
    Serial.print("C fan=");
    Serial.print(currentFanSpeedPercent);
    Serial.println('%');
    return;
  }

  // Manuelle Steuerung mit einer Prozentzahl von 0 bis 100.
  if (!serialInputInvalid) {
    char *valueEnd = nullptr;
    const long percent = strtol(serialInput, &valueEnd, 10);

    while (*valueEnd == ' ' || *valueEnd == '\t') {
      ++valueEnd;
    }

    if (*valueEnd == '\0' && percent >= 0 && percent <= 100) {
      manualMode = true;
      setFanSpeed(static_cast<int>(percent));

      Serial.print("Luefter: ");
      Serial.print(currentFanSpeedPercent);
      Serial.println(" %");
      return;
    }
  }

  Serial.println("Ungueltig. Bitte einen Wert von 0 bis 100 oder TEMP <Grad C> eingeben.");
}

void setup() {
  Serial.begin(115200);

  fanPwm.begin(FAN_PWM_FREQUENCY_HZ, 100.0f);

  setFanSpeed(100);
  delay(1000);

  setFanSpeed(DEFAULT_FAN_SPEED_PERCENT);

  Serial.println("Lueftersteuerung bereit. Wert von 0 bis 100 oder TEMP <Grad C>.");
}

void loop() {
  while (Serial.available() > 0) {
    char received = Serial.read();

    if (received == '\n') {
      processSerialInput();

      serialInputLength = 0;
      serialInputInvalid = false;
    } else if (received != '\r') {
      if (serialInputLength < sizeof(serialInput) - 1) {
        serialInput[serialInputLength++] = received;
      } else {
        serialInputInvalid = true;
      }
    }
  }

  // Wenn im automatischen Modus keine Temperaturdaten mehr ankommen,
  // faehrt der Luefter auf einen sicheren Grundwert zurueck.
  if (!manualMode &&
      (currentFanSpeedPercent == -1 ||
       millis() - lastTemperatureAt > TEMPERATURE_TIMEOUT_MS)) {
    setFanSpeed(DEFAULT_FAN_SPEED_PERCENT);
  }
}
