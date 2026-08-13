#include <pwm.h>
#include <stdlib.h>
#include <string.h>

// 4-Pin-5-V-Luefter an D9 ueber einen NPN-Transistor ansteuern.
// Ausgelegt fuer den Arduino Nano R4.
//
// Der Rechner-Daemon muss die System-/Mainboard-Temperatur regelmaessig
// ueber USB-Serial senden, zum Beispiel: "TEMP 38.5\n". Der Arduino kann
// die Temperatursensoren des Rechners nicht direkt auslesen.

constexpr byte FAN_PWM_PIN = 9;
constexpr float FAN_PWM_FREQUENCY_HZ = 25000.0f;
constexpr unsigned long TEMPERATURE_TIMEOUT_MS = 15000;
constexpr byte FAILSAFE_FAN_SPEED_PERCENT = 100;
constexpr byte MINIMUM_FAN_SPEED_PERCENT = 25;

struct FanCurvePoint {
  float temperatureC;
  byte fanPercent;
};

// Kurve fuer einen externen Deckel-Abluftluefter am Dan A4. Unter 30 Grad
// laeuft er leise weiter; ab 45 Grad wird die warme Gehaeuseluft schnell
// abgefuehrt. Zwischen den Punkten wird linear interpoliert.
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

PwmOut fanPwm(FAN_PWM_PIN);
char serialInput[32];
byte serialInputLength = 0;
byte currentFanSpeedPercent = 255;
unsigned long lastTemperatureAt = 0;
bool hasTemperature = false;

void setFanSpeed(byte percent) {
  percent = constrain(percent, MINIMUM_FAN_SPEED_PERCENT, 100);
  if (percent == currentFanSpeedPercent) {
    return;
  }

  currentFanSpeedPercent = percent;

  // Der NPN-Transistor invertiert das Signal: 0 % am Arduino-Ausgang
  // ergibt 100 % am PWM-Eingang des Luefters und umgekehrt.
  fanPwm.pulse_perc(100.0f - percent);
}

byte fanSpeedForTemperature(float temperatureC) {
  if (temperatureC <= FAN_CURVE[0].temperatureC) {
    return FAN_CURVE[0].fanPercent;
  }

  for (size_t i = 1; i < FAN_CURVE_POINT_COUNT; ++i) {
    if (temperatureC <= FAN_CURVE[i].temperatureC) {
      const FanCurvePoint &lower = FAN_CURVE[i - 1];
      const FanCurvePoint &upper = FAN_CURVE[i];
      const float position = (temperatureC - lower.temperatureC) /
                             (upper.temperatureC - lower.temperatureC);
      return static_cast<byte>(lower.fanPercent +
                               position * (upper.fanPercent - lower.fanPercent) +
                               0.5f);
    }
  }

  return FAN_CURVE[FAN_CURVE_POINT_COUNT - 1].fanPercent;
}

void processSerialInput() {
  serialInput[serialInputLength] = '\0';

  // "TEMP " macht das Protokoll eindeutig. Zum einfachen Testen wird auch
  // nur eine Zahl akzeptiert, beispielsweise "42.0" im Serial Monitor.
  char *valueStart = serialInput;
  if (strncmp(valueStart, "TEMP ", 5) == 0) {
    valueStart += 5;
  }

  char *valueEnd = nullptr;
  const float temperatureC = strtof(valueStart, &valueEnd);
  while (*valueEnd == ' ' || *valueEnd == '\t') {
    ++valueEnd;
  }

  if (valueEnd == valueStart || *valueEnd != '\0' || temperatureC < -20.0f ||
      temperatureC > 120.0f) {
    Serial.println("ERR expected: TEMP <degrees C>");
    return;
  }

  lastTemperatureAt = millis();
  hasTemperature = true;
  setFanSpeed(fanSpeedForTemperature(temperatureC));

  Serial.print("OK temp=");
  Serial.print(temperatureC, 1);
  Serial.print("C fan=");
  Serial.print(currentFanSpeedPercent);
  Serial.println('%');
}

void setup() {
  Serial.begin(115200);

  // 25-kHz-PWM starten. Auch hier wird wegen des NPN invertiert.
  fanPwm.begin(FAN_PWM_FREQUENCY_HZ, 0.0f);

  // Sicheres Anlaufen und sicherer Zustand, bis der Daemon Daten liefert.
  setFanSpeed(100);
  delay(1000);

  Serial.println("READY send: TEMP <degrees C>");
}

void loop() {
  while (Serial.available() > 0) {
    const char received = Serial.read();

    if (received == '\n') {
      if (serialInputLength > 0) {
        processSerialInput();
      }
      serialInputLength = 0;
    } else if (received != '\r') {
      if (serialInputLength < sizeof(serialInput) - 1) {
        serialInput[serialInputLength++] = received;
      } else {
        serialInputLength = 0;
        Serial.println("ERR line too long");
      }
    }
  }

  // Kabelbruch, abgestuerzter Daemon oder Standby duerfen den Rechner nicht
  // ohne Abluft lassen. Der Ueberlauf von millis() ist hierbei unkritisch.
  if (hasTemperature && millis() - lastTemperatureAt > TEMPERATURE_TIMEOUT_MS) {
    hasTemperature = false;
    setFanSpeed(FAILSAFE_FAN_SPEED_PERCENT);
    Serial.println("WARN temperature timeout; fan=100%");
  }
}
