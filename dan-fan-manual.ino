#include <pwm.h>

// 4-Pin-5-V-Luefter an D9 ueber einen NPN-Transistor ansteuern.
// Ausgelegt fuer den Arduino Nano R4.

constexpr byte FAN_PWM_PIN = 9;
constexpr byte DEFAULT_FAN_SPEED_PERCENT = 100;
constexpr float FAN_PWM_FREQUENCY_HZ = 25000.0f;

PwmOut fanPwm(FAN_PWM_PIN);
char serialInput[4];
byte serialInputLength = 0;
bool serialInputInvalid = false;

void setFanSpeed(byte percent) {
  percent = constrain(percent, 0, 100);

  // Der NPN-Transistor invertiert das Signal: 0 % am Arduino-Ausgang
  // ergibt 100 % am PWM-Eingang des Luefters und umgekehrt.
  fanPwm.pulse_perc(100.0f - percent);
}

void processSerialInput() {
  if (serialInputLength == 0) {
    return;
  }

  serialInput[serialInputLength] = '\0';
  int percent = atoi(serialInput);

  if (!serialInputInvalid && percent >= 0 && percent <= 100) {
    setFanSpeed(percent);
    Serial.print("Luefter: ");
    Serial.print(percent);
    Serial.println(" %");
  } else {
    Serial.println("Ungueltig. Bitte einen Wert von 0 bis 100 eingeben.");
  }
}

void setup() {
  Serial.begin(115200);

  // 25-kHz-PWM starten. Auch hier wird wegen des NPN invertiert.
  fanPwm.begin(FAN_PWM_FREQUENCY_HZ, 0.0f);

  // Sicheres Anlaufen auch bei niedriger Zielgeschwindigkeit.
  setFanSpeed(100);
  delay(1000);
  setFanSpeed(DEFAULT_FAN_SPEED_PERCENT);

  Serial.println("Lueftersteuerung bereit. Wert von 0 bis 100 eingeben.");
}

void loop() {
  while (Serial.available() > 0) {
    char received = Serial.read();

    if (received == '\n') {
      processSerialInput();
      serialInputLength = 0;
      serialInputInvalid = false;
    } else if (received != '\r') {
      if (received >= '0' && received <= '9' &&
          serialInputLength < sizeof(serialInput) - 1) {
        serialInput[serialInputLength++] = received;
      } else {
        serialInputInvalid = true;
      }
    }
  }
}
