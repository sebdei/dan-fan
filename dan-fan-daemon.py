#!/usr/bin/env python3
"""Read the Linux motherboard temperature and drive the dan-fan fan over USB.

The daemon reads the system temperature, interpolates it along the fan curve
and sends the resulting percentage (0-100) to the Arduino via USB-Serial. The
Arduino only receives percentages; the temperature curve lives here so it can
be adjusted without reflashing the firmware.
"""

import argparse
import glob
import os
import signal
import sys
import termios
import time
import tty


CPU_WORDS = ("cpu", "core", "package", "tctl", "tdie")
SYSTEM_WORDS = ("system", "motherboard", "mainboard", "systin", "chassis")
CPU_DRIVERS = ("coretemp", "k10temp", "zenpower", "cpu_thermal")

FAN_CURVE = [
    (35.0, 25),
    (40.0, 35),
    (45.0, 50),
    (50.0, 65),
    (57.0, 100),
]


def read_text(path):
    try:
        with open(path, encoding="ascii") as file:
            return file.read().strip()
    except OSError:
        return ""


def fan_speed_for_temperature(temperature_c):
    for i, (temp, percent) in enumerate(FAN_CURVE):
        if temperature_c <= temp:
            if i == 0:
                return percent

            lower_temp, lower_percent = FAN_CURVE[i - 1]
            position = (temperature_c - lower_temp) / (temp - lower_temp)
            return round(lower_percent + position * (percent - lower_percent))

    return FAN_CURVE[-1][1]


def find_system_sensor(requested_path=None):
    if requested_path:
        if os.path.isfile(requested_path):
            return requested_path
        if ":" in requested_path:
            driver_name, channel = requested_path.rsplit(":", 1)

            for hwmon_dir in glob.glob("/sys/class/hwmon/hwmon*"):
                if read_text(os.path.join(hwmon_dir, "name")) == driver_name:
                    input_path = os.path.join(hwmon_dir, f"temp{int(channel)}_input")

                    if os.path.isfile(input_path):
                        return input_path

        raise RuntimeError(f"temperature sensor does not exist: {requested_path}")

    matches = []

    for input_path in glob.glob("/sys/class/hwmon/hwmon*/temp*_input"):
        hwmon_dir = os.path.dirname(input_path)
        number = os.path.basename(input_path)[4:-6]

        driver = read_text(os.path.join(hwmon_dir, "name")).lower()
        label = read_text(os.path.join(hwmon_dir, f"temp{number}_label")).lower()

        if driver in CPU_DRIVERS or any(word in label for word in CPU_WORDS):
            continue

        description = f"{driver} {label}".strip()
        score = sum(word in description for word in SYSTEM_WORDS)
        if score:
            matches.append((score, input_path, description))

    if not matches:
        raise RuntimeError(
            "no motherboard/system sensor found; pass its temp*_input path with --sensor"
        )

    matches.sort(reverse=True)

    return matches[0][1]


def find_serial_port(requested_port=None):
    if requested_port:
        return requested_port if os.path.exists(requested_port) else None

    candidates = sorted(glob.glob("/dev/serial/by-id/*"))
    candidates += sorted(glob.glob("/dev/ttyACM*"))
    candidates += sorted(glob.glob("/dev/ttyUSB*"))

    return candidates[0] if candidates else None


def read_temperature(sensor_path):
    return int(read_text(sensor_path)) / 1000.0


def open_serial(port):
    descriptor = os.open(port, os.O_RDWR | os.O_NOCTTY)

    try:
        tty.setraw(descriptor)

        settings = termios.tcgetattr(descriptor)
        settings[4] = termios.B115200
        settings[5] = termios.B115200

        termios.tcsetattr(descriptor, termios.TCSANOW, settings)

        return descriptor
    except Exception:
        os.close(descriptor)
        raise


def send_percent(connection, percent):
    message = f"{percent}\n"
    os.write(connection, message.encode("ascii"))
    termios.tcdrain(connection)


def send_fan_off(port=None):
    """Send 0 % (fan off) to the Arduino and exit. Used on system shutdown/reboot."""
    while True:
        port = find_serial_port(port)

        if not port:
            print("Shutdown: waiting for Arduino...", flush=True)
            time.sleep(1)
            continue

        try:
            connection = open_serial(port)
            try:
                time.sleep(2)  # Opening USB serial resets many Arduino boards.
                send_percent(connection, 0)
                print("Shutdown: fan set to 0 %", flush=True)
            finally:
                os.close(connection)
            return
        except (OSError, ValueError, termios.error) as error:
            print(f"Shutdown: {error}; retrying...", flush=True)
            time.sleep(1)


def main():
    parser = argparse.ArgumentParser(description=__doc__)

    parser.add_argument(
        "--shutdown",
        metavar="PORT",
        nargs="?",
        const="",
        help="send 0 %% (fan off) to the Arduino and exit; use on system shutdown/reboot",
    )
    parser.add_argument("--port", help="serial port; auto-detected when omitted")
    parser.add_argument("--sensor", help="tempN_input path or DRIVER:CHANNEL")
    parser.add_argument("--interval", type=float, default=5.0, help="seconds between updates")

    args = parser.parse_args()

    if args.shutdown is not None:
        send_fan_off(args.shutdown or None)
        return

    sensor_path = find_system_sensor(args.sensor)
    print(f"Using temperature sensor: {sensor_path}", flush=True)

    # Auf SIGTERM/SIGINT hin den Luefter abschalten und sauber beenden,
    # z. B. wenn systemd den Dienst beim Herunterfahren stoppt.
    def handle_termination(_signum, _frame):
        print("Shutdown signal received; setting fan to 0 %", flush=True)
        port = find_serial_port(args.port)
        if port:
            try:
                connection = open_serial(port)
                try:
                    send_percent(connection, 0)
                finally:
                    os.close(connection)
            except (OSError, ValueError, termios.error) as error:
                print(f"Could not turn fan off: {error}", flush=True)
        sys.exit(0)

    signal.signal(signal.SIGTERM, handle_termination)
    signal.signal(signal.SIGINT, handle_termination)

    while True:
        port = find_serial_port(args.port)

        if not port:
            print("Waiting for Arduino...", flush=True)
            time.sleep(5)
            continue

        try:
            print(f"Connecting to Arduino: {port}", flush=True)
            connection = open_serial(port)

            try:
                # Opening USB serial resets many Arduino boards.
                time.sleep(2)

                while True:
                    temperature = read_temperature(sensor_path)
                    percent = fan_speed_for_temperature(temperature)
                    send_percent(connection, percent)
                    print(f"temp={temperature:.1f}C fan={percent}%", flush=True)

                    time.sleep(args.interval)
            finally:
                os.close(connection)
        except (OSError, ValueError, termios.error) as error:
            print(f"Disconnected: {error}; retrying...", flush=True)
            time.sleep(2)


if __name__ == "__main__":
    main()
