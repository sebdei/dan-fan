#include <pwm.h>

constexpr int FAN_PWM_PIN = 9;
constexpr int DEFAULT_FAN_SPEED_PERCENT = 35;
constexpr float FAN_PWM_FREQUENCY_HZ = 25000.0f;

bool serialInputInvalid = false;
char serialInput[4];
int serialInputLength = 0;

PwmOut fanPwm(FAN_PWM_PIN);

void setFanSpeed(int percent) {
  percent = constrain(percent, 0, 100);
  fanPwm.pulse_perc(static_cast<float>(percent));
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

  fanPwm.begin(FAN_PWM_FREQUENCY_HZ, 100.0f);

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
