# dan-fan

Run python daemon
python3 dan-fan-daemon.py --sensor gigabyte_wmi:2 --port /dev/ttyACM0

## How it works

The daemon reads the motherboard/system temperature, interpolates it along the
fan curve and sends the resulting percentage (0-100) over USB-Serial. The
Arduino only receives a percentage; the fan curve lives in the daemon so it can
be tuned without reflashing the firmware.

## Manual control

Attach the Arduino Serial Monitor (or `arduino-cli monitor -p /dev/ttyACM0`)
and send:

- `/mode auto` - automatic mode (default); daemon drives the fan, falls back to
  a safe value if the connection drops.
- `/mode manual` - manual mode; the fan keeps the last set value.
- `70` - set the fan directly to 70 % (works with the daemon connected or not).

Note: manual mode is meant for taking over with the daemon stopped, since the
daemon and the Serial Monitor cannot both hold the port open at once. Use
`/mode auto` and restart the daemon to hand control back.

## Turning the fan off on shutdown

On a real power-off the fan loses USB power anyway, but for a reboot (or to
stop the fan promptly when the daemon is stopped) the daemon can send `0 %`
before it exits.

- The daemon sends `0 %` on `SIGTERM`/`SIGINT`, so `systemctl stop` already
  turns the fan off.
- For shutdown/reboot, run the daemon once in shutdown mode, e.g. from a
  `systemd` stop hook:

```bash
python3 dan-fan-daemon.py --shutdown --port /dev/ttyACM0
```

`--shutdown` opens the port, sends `0 %` (fan off) and exits. It retries until
it finds the board.
