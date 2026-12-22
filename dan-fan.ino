#include <pwm.h>
#include <stdlib.h>
#include <string.h>

// 4-Pin-5-V-Luefter an D9. Der Daemon auf dem Rechner liest die System-/
// Mainboard-Temperatur aus, interpoliert sie entlang der Luefterkennlinie
// und sendet die resultierende Prozentzahl (0-100) ueber USB-Serial.
//
// Der Arduino selbst kennt keine Temperatur mehr - er empfängt nur noch
// Prozentwerte. Der Modus (auto/manual) steuert, ob eine fehlende Daten-
// verbindung auf einen sicheren Grundwert zurueckfaehrt:
//
//   auto   (Standard)  - Prozentwerte kommen vom Daemon; bei Verbindungs-
//                        abbruch faellt der Luefter nach einer Zeitueber-
//                        wachung auf den sicheren Grundwert zurueck.
//   manual             - der Luefter behaelt den zuletzt gesetzten Wert bei.
//
// Modus und manuelle Werte lassen sich im Serial-Monitor setzen:
//
//   /mode auto     - automatischer Modus (Standard)
//   /mode manual   - manueller Modus
//   70             - Luefter direkt auf 70 % stellen (auch im Daemon-Betrieb)

constexpr int FAN_PWM_PIN = 9;
constexpr int DEFAULT_FAN_SPEED_PERCENT = 25;
constexpr int MINIMUM_FAN_SPEED_PERCENT = 0;
constexpr float FAN_PWM_FREQUENCY_HZ = 25000.0f;
constexpr unsigned long TEMPERATURE_TIMEOUT_MS = 15000;

bool manualMode = false;
bool serialInputInvalid = false;
char serialInput[32];
int serialInputLength = 0;
int currentFanSpeedPercent = -1;
unsigned long lastPercentageAt = 0;

PwmOut fanPwm(FAN_PWM_PIN);

void setFanSpeed(int percent) {
  percent = constrain(percent, MINIMUM_FAN_SPEED_PERCENT, 100);
  if (percent == currentFanSpeedPercent) {
    return;
  }

  currentFanSpeedPercent = percent;
  fanPwm.pulse_perc(static_cast<float>(percent));
}

void applyPercentage(int percent) {
  lastPercentageAt = millis();
  setFanSpeed(percent);

  Serial.print("OK fan=");
  Serial.print(currentFanSpeedPercent);
  Serial.println('%');
}

void processSerialInput() {
  if (serialInputLength == 0) {
    return;
  }

  serialInput[serialInputLength] = '\0';

  // Modus umschalten, z. B. "/mode auto" oder "/mode manual".
  if (strncmp(serialInput, "/mode ", 6) == 0) {
    const char *mode = serialInput + 6;

    if (strcmp(mode, "auto") == 0) {
      manualMode = false;
      Serial.println("OK mode=auto");
    } else if (strcmp(mode, "manual") == 0) {
      manualMode = true;
      Serial.println("OK mode=manual");
    } else {
      Serial.println("ERR expected: /mode auto|manual");
    }
    return;
  }

  if (serialInputInvalid) {
    Serial.println("ERR expected: <percent 0-100> or /mode auto|manual");
    return;
  }

  char *valueEnd = nullptr;
  const long percent = strtol(serialInput, &valueEnd, 10);

  while (*valueEnd == ' ' || *valueEnd == '\t') {
    ++valueEnd;
  }

  if (*valueEnd == '\0' && percent >= 0 && percent <= 100) {
    applyPercentage(static_cast<int>(percent));
    return;
  }

  Serial.println("ERR expected: <percent 0-100> or /mode auto|manual");
}

void setup() {
  Serial.begin(115200);

  fanPwm.begin(FAN_PWM_FREQUENCY_HZ, 100.0f);

  // Sicheres Anlaufen, dann auf den Standardwert im Auto-Modus.
  setFanSpeed(100);
  delay(1000);

  setFanSpeed(DEFAULT_FAN_SPEED_PERCENT);
  lastPercentageAt = millis();

  Serial.println("Dan-Fan bereit. Modus: auto. /mode manual|auto oder Prozentzahl 0-100.");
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

  // Nur im automatischen Modus faellt der Luefter bei ausbleibenden
  // Prozentwerten (Daemon getrennt) auf den sicheren Grundwert zurueck.
  if (!manualMode && millis() - lastPercentageAt > TEMPERATURE_TIMEOUT_MS) {
    setFanSpeed(DEFAULT_FAN_SPEED_PERCENT);
  }
}
