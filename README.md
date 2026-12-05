# E-Raum-Controller (Olimex ESP32-EVB)

Firmware für den Olimex ESP32-EVB mit Ethernet. Der Controller

- empfängt Befehle über MQTT (`ela/<device_id>/cmd`, `stop`) und quittiert sie (`ack`),
- meldet seinen Status (`ela/<device_id>/status`, retained, Last-Will `offline`),
- spielt Ansagen von der microSD-Karte ab (Audioausgabe aktuell PWM-Test, später PCM5102A),
- lädt fehlende Ansagen per HTTP nach,
- löscht Ansagen, die 30 Tage nicht gespielt wurden,
- stellt sein Logfile per HTTP bereit (`/log`),
- schaltet zwei Relais am Board (Ausgang 1 und 2).

## Dokumente

| Datei | Inhalt |
|---|---|
| `docs/pinbelegung.md` | Pins je Funktion, mit Quelle aus Schaltplan und Olimex-Beispielen |
| `docs/verdrahtung.md` | Anschluss von MCP23017, LTV-847 (Optokoppler) und PCM5102A |
| `docs/schaltplan-uebersicht.svg` | Blockschaltbild der Verdrahtung |
| `docs/bom.md` | Stückliste |
| `docs/sd-karte.md` | Ordnerstruktur der SD-Karte, Log, Aufräumen |
| `app/docs/mqtt.md` (Repo `Fahrgastinfoserver`) | Protokoll: Befehle, Quittungen, Status |

## Status

**Nicht am Board getestet, nur teilweise geprüft.**

- [x] Projektgerüst, Konfiguration, Pinbelegung und Verdrahtung dokumentiert
- [x] MQTT: `cmd`, `stop`, `ack`, `status` mit Last-Will
- [x] Befehl mit Relais 1 und Ansage (Test mit ID 904, Quittungen `started` und `done`)
- [x] SD-Karte: Ordner `AUDIO`, `CONFIG`, `LOG` werden beim Start angelegt
- [x] HTTP-Download fehlender Ansagen (getestet, Datei 0023.WAV)
- [x] Logdatei mit Datum und Uhrzeit, Abruf über `/log` und `/log/old`
- [x] Aufräumen: Ansagen, die 30 Tage nicht gespielt wurden, werden gelöscht
- [ ] NTP-Zeit prüfen (Monitor: „Uhrzeit per NTP gesetzt“)
- [ ] Relais-Polarität am Relais bestätigen
- [ ] Audio hörbar machen (PWM-Test mit RC-Filter, dann PCM5102A)
- [ ] MCP23017 und Optokoppler für die 16 Ausgänge ansteuern (Firmware fehlt noch)

## Einrichtung

1. **Repo holen** (`git clone`), in VS Code öffnen, PlatformIO-Erweiterung installieren.
2. **Zugangsdaten:** `include/secrets.h.example` nach `include/secrets.h` kopieren und das Passwort eintragen. Die Datei bleibt lokal (`.gitignore`).
3. **Server-IP** in `include/config.h` bei `MQTT_HOST` eintragen (aktuell `192.168.3.104`).
4. **Datenbank:** Im Controller-Bereich der ELA-Oberfläche einen Controller mit der Geräte-ID `eraum-1` anlegen (Anbindung: LAN, IP des Boards, MQTT-Topic `ela/eraum-1/#`).
5. **Mosquitto:** Benutzer `eraum-1` anlegen und in der ACL auf `ela/eraum-1/#` beschränken:
   ```bash
   mosquitto_passwd /etc/mosquitto/ela_passwd eraum-1
   ```
   In `/etc/mosquitto/ela_acl`:
   ```
   user eraum-1
   topic readwrite ela/eraum-1/#
   ```
   Danach `systemctl restart mosquitto`.
6. **Upload** in VS Code, Monitor öffnen (115200 Baud). Erwartet sind „IP: …“, „MQTT verbunden“ und die Ordnerprüfung.
7. **Ansagen** liegen auf dem Server und werden per HTTP geladen. Auf der SD-Karte müssen sie nicht vorab liegen.

## Befehle

Ansage mit Relais 1 abspielen:
```json
{ "id": 7, "audio": 23, "pins": [1], "duration_ms": 1242, "max_ms": 6242,
  "url": "http://192.168.3.104:8080/audio/announcements/announcement-….wav" }
```

- `audio`: Ansagen-ID, bestimmt den Dateinamen auf der SD-Karte (`AUDIO/0023.WAV`).
- `pins`: Ausgang 1 oder 2 (Relais 1 oder 2).
- `url`: optional. Wird nur geladen, wenn die Datei fehlt.

Quittungen erscheinen unter `ela/eraum-1/ack` mit `started`, `done` oder `error`. Die Oberfläche des Servers schickt Befehle automatisch, sobald eine Maßnahme fällig ist.

## Offene Punkte

- **Relais-Polarität:** Die Beispiele nehmen HIGH = eingeschaltet an. Am Relais prüfen.
- **NTP:** braucht Internetzugang (`pool.ntp.org`). Sonst in `config.h` einen Zeitserver im LAN eintragen.
- **Audio:** Der interne DAC ist mit Ethernet nicht nutzbar (GPIO 25 und 26 sind Ethernet-Datenleitungen). Bis der PCM5102A da ist, läuft der PWM-Test auf GPIO 4.
- **I²C-Pins:** Die Verdrahtung sieht SDA auf GPIO 4 und SCL auf GPIO 13 vor. Die Konfiguration im Programm muss noch angepasst werden, sobald der PWM-Test abgeschaltet ist.
- **Netzspannung:** Die Relais am Board sind für Netzspannung ausgelegt. Die Verdrahtung nur mit Fachkenntnis.
