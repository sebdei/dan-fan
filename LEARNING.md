# Erkenntnisse zum Betrieb unter Linux

## Manuelles Starten

Das Python-Programm kann im Projektordner direkt gestartet werden:

```bash
python3 dan-fan-daemon.py
```

Es benötigt keine zusätzlichen Python-Pakete. Ohne angeschlossenen Arduino sucht
das Programm alle fünf Sekunden erneut nach einer passenden seriellen
Schnittstelle. Durch die Pause zwischen den Versuchen ist die CPU-Last nahezu
null. Allerdings erzeugt das Programm dabei regelmäßig die Logmeldung
`Waiting for Arduino...`.

## Automatischer Betrieb

Für den automatischen Betrieb unter Linux bietet sich eine Kombination aus
`udev` und `systemd` an:

- Eine `udev`-Regel erkennt, wenn der Arduino angeschlossen wird.
- Die Regel startet daraufhin einen zugehörigen `systemd`-Dienst.
- Beim Entfernen des Geräts kann der Dienst wieder beendet werden.
- Ist der Arduino beim Booten bereits angeschlossen, startet der Dienst während
  der Geräteerkennung automatisch.
- Ist kein Arduino vorhanden, wird das Python-Programm gar nicht erst geladen.

Damit ist eine zehnsekündige Suche beim Systemstart nicht erforderlich. Das
ereignisgesteuerte Starten ist genauer und vermeidet dauerhaftes Polling sowie
unnötige Logeinträge.

## Identifikation des Arduino

`idVendor` und `idProduct` identifizieren in der Regel den Hersteller und das
USB-Modell beziehungsweise die USB-Schnittstelle. Diese Werte sind **nicht** für
jedes einzelne Arduino-Board eindeutig. Mehrere Boards desselben Modells können
dieselben Werte besitzen.

Die verfügbaren Eigenschaften lassen sich beispielsweise so anzeigen:

```bash
udevadm info --query=property --name=/dev/ttyACM0 \
  | grep -E 'ID_VENDOR_ID|ID_MODEL_ID|ID_SERIAL_SHORT'
```

Falls `ID_SERIAL_SHORT` vorhanden ist, kann damit ein bestimmtes Board erkannt
werden. Stellt das Board keine individuelle Seriennummer bereit, gibt es zwei
gängige Alternativen:

1. Nur Hersteller- und Produkt-ID verwenden. Dann löst jedes passende Board den
   Dienst aus.
2. Den physischen USB-Anschluss in der `udev`-Regel berücksichtigen. Dann muss
   das Board stets an diesem Anschluss angeschlossen werden.

Für eine konkrete `udev`-Regel werden mindestens die ausgegebenen Gerätewerte
und die gewünschte Art der Zuordnung benötigt.

## Beispiel für udev und systemd

Eine udev-Regel kann beim Erscheinen einer passenden seriellen Schnittstelle
eine systemd-Template-Unit starten:

```udev
# /etc/udev/rules.d/99-dan-fan.rules
ACTION=="add", SUBSYSTEM=="tty", KERNEL=="ttyACM[0-9]*", \
ATTRS{idVendor}=="2341", ATTRS{idProduct}=="0043", \
TAG+="systemd", ENV{SYSTEMD_WANTS}+="dan-fan@%k.service"
```

Die Werte `2341` und `0043` sind nur Beispiele und müssen durch die Werte des
verwendeten Boards ersetzt werden. Diese lassen sich so ermitteln:

```bash
udevadm info --attribute-walk --name=/dev/ttyACM0 \
  | grep -m2 -E 'idVendor|idProduct'
```

Soll ausschließlich ein bestimmtes Board erkannt werden und besitzt dieses
eine individuelle Seriennummer, kann die Regel zusätzlich enthalten:

```udev
ATTRS{serial}=="DEINE_SERIENNUMMER"
```

Die von der udev-Regel referenzierte systemd-Template-Unit kann beispielsweise
so aussehen:

```ini
# /etc/systemd/system/dan-fan@.service
[Unit]
Description=Dan Fan für %I
BindsTo=sys-subsystem-tty-devices-%i.device
After=sys-subsystem-tty-devices-%i.device

[Service]
Type=simple
User=seb
SupplementaryGroups=dialout
ExecStart=/usr/bin/python3 /usr/local/lib/dan-fan/dan-fan-daemon.py --port /dev/%I
```

Dabei wird `%k` von udev beispielsweise durch `ttyACM0` ersetzt. systemd startet
somit `dan-fan@ttyACM0.service`, und `%I` ergibt innerhalb der Unit ebenfalls
`ttyACM0`. Durch `BindsTo` wird der Dienst beendet, sobald das Gerät entfernt
wird. Ein dauerhaft laufender Suchprozess ist daher nicht notwendig.

Der Benutzername `seb` und der Installationspfad des Python-Programms müssen an
das Zielsystem angepasst werden. Der Dienstbenutzer benötigt Zugriff auf die
serielle Schnittstelle; bei vielen Distributionen geschieht das über die Gruppe
`dialout`.

Nach dem Anlegen oder Ändern der Dateien werden die Konfigurationen neu geladen:

```bash
sudo systemctl daemon-reload
sudo udevadm control --reload-rules
```

Anschließend kann der Arduino abgezogen und wieder angeschlossen werden. Status
und Protokoll des gestarteten Dienstes lassen sich prüfen mit:

```bash
systemctl status dan-fan@ttyACM0.service
journalctl -u dan-fan@ttyACM0.service
```
