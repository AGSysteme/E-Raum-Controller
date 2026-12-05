# Verdrahtung: E-Raum-Controller (Olimex ESP32-EVB)

Stand: Planung, noch nicht gelötet und nicht geprüft. Vor dem Anschluss an die AGE-Anlage
Stromkreise messen und die Werte gegen die Angaben des AGE prüfen.

Bauteile: siehe `docs/bom.md` im Repo `Haltestellencontroller` (MCP23017, LTV-847, PCM5102A).

## 1. Übersicht

```
 ESP32-EVB (3,3 V Logik)                         AGE-Anlage (24 V)
 ┌──────────────────────┐
 │ GPIO 4  ── SDA ──────┼─┐                       
 │ GPIO 13 ── SCL ──────┼─┼─┐                     
 │ 3V3 ─────────────────┼─┼─┼─ 4,7 kΩ ── 3V3      
 │ GND ─────────────────┼─┼─┼── GND                
 │                      │ │ │                     
 │ GPIO 17 ── BCK ──────┼──┼─┼──► PCM5102A ──► 3,5-mm-Buchse ──► AGE-Verstärker
 │ GPIO 16 ── LCK ──────┼──┼─┼──►  (Audio)      
 │ GPIO 5  ── DIN ──────┼──┼─┼──►               
 └──────────────────────┘ │ │                     
                          ▼ ▼                     
                   MCP23017 (I²C, 0x20)           
                   GPA0..7 / GPB0..7  (16 Ausgänge)
                          │                      
                  je Kanal: 470 Ω → LED ──┐      
                                          │ LTV-847 (Optokoppler, 4 Kanäle je IC)
                  Kollektor ──────────────┼──► AGE-Leitung k (aktiv = GND)
                  Emitter ────────────────┴──► AGE-GND
```

## 2. ESP32-Anschlüsse

| ESP32 (E-Raum) | Funktion | Verbindung |
|---|---|---|
| GPIO 4 | I²C SDA | MCP23017 Pin 13 (SDA), 4,7 kΩ nach 3V3 |
| GPIO 13 | I²C SCL | MCP23017 Pin 12 (SCL), 4,7 kΩ nach 3V3 |
| GPIO 17 | I²S BCK | PCM5102A BCK |
| GPIO 16 | I²S LCK (WS) | PCM5102A LCK |
| GPIO 5 | I²S DIN | PCM5102A DIN |
| 3V3 | Versorgung | MCP23017 Pin 9 (VDD), PCM5102A VIN |
| GND | Masse | MCP23017 Pin 10 (VSS), PCM5102A GND, alle LED-Kathoden |

**Hinweis zur Belegung:** Die Ethernet-Schnittstelle des Boards nutzt GPIO 18, 19, 21, 22, 23,
25, 26 und 27. Der I²C-Bus liegt deshalb auf 4 und 13. GPIO 4 ist im Programm bisher der
PWM-Testausgang. Dieser Test ist überflüssig, sobald der PCM5102A angeschlossen ist.

Die Datei `include/config.h` muss vor dem Einbau angepasst werden: I²C-Pins 4/13 eintragen,
PWM-Test ausschalten. Die I²S-Pins (17, 16, 5) stimmen bereits.

## 3. MCP23017 (16 Ausgänge)

| MCP23017 Pin | Signal | Verbindung |
|---|---|---|
| 1–8 | GPB0–GPB7 | Kanal 9–16 über 470 Ω zur LED |
| 9 | VDD | 3V3, 100 nF nach GND |
| 10 | VSS | GND |
| 12 | SCL | GPIO 13, 4,7 kΩ nach 3V3 |
| 13 | SDA | GPIO 4, 4,7 kΩ nach 3V3 |
| 15, 16, 17 | A0, A1, A2 | alle nach GND (Adresse 0x20) |
| 18 | RESET | 10 kΩ nach 3V3 |
| 21–28 | GPA0–GPA7 | Kanal 1–8 über 470 Ω zur LED |

Nicht benutzte Eingänge (INTA, INTB, ...) offen lassen.

## 4. Optokoppler LTV-847 (4 Kanäle je IC, 4 ICs für 16 Kanäle)

Pinbelegung laut Datenblatt (Lite-On, Seite 3): Anode 1, 3, 5, 7 · Kathode 2, 4, 6, 8 ·
Emitter 9, 11, 13, 15 · Kollektor 10, 12, 14, 16. Pin 1 liegt auf der Seite mit der Markierung.

Je Kanal k verbinden:

| Kanal | MCP-Pin | LED Anode | LED Kathode | Emitter (AGE-GND) | Kollektor (AGE-Leitung) |
|---|---|---|---|---|---|
| 1 | GPA0 (21) | 1 | 2 | 15 | 16 |
| 2 | GPA1 (22) | 3 | 4 | 13 | 14 |
| 3 | GPA2 (23) | 5 | 6 | 11 | 12 |
| 4 | GPA3 (24) | 7 | 8 | 9 | 10 |
| 5 | GPA4 (25) | IC 2, Pin 1 | 2 | 15 | 16 |
| 6 | GPA5 (26) | IC 2, Pin 3 | 4 | 13 | 14 |
| 7 | GPA6 (27) | IC 2, Pin 5 | 6 | 11 | 12 |
| 8 | GPA7 (28) | IC 2, Pin 7 | 8 | 9 | 10 |
| 9–16 | GPB0–GPB7 (1–8) | IC 3 und IC 4, gleiches Schema | | | |

Der LED-Vorwiderstand (470 Ω) liegt zwischen MCP-Pin und LED-Anode. Die Kathode geht an GND.

**Schaltverhalten:**
- MCP-Ausgang LOW: LED leuchtet, Transistor leitet, AGE-Leitung wird auf AGE-GND gezogen → **aktiv**.
- MCP-Ausgang HIGH oder keine Versorgung: LED aus, Transistor sperrt → **inaktiv** (24 V).

## 5. Werte und Prüfungen

| Größe | Wert | Begründung |
|---|---|---|
| LED-Vorwiderstand | 470 Ω | (3,3 V − 1,2 V) / 470 Ω ≈ 4,5 mA, sicher für den MCP23017 |
| I²C-Pull-ups | 4,7 kΩ je Leitung | Standard für 3,3 V und kurze Leitungen |
| RESET-Pull-up | 10 kΩ | MCP23017 aktiv halten |
| Entkopplung | 100 nF am MCP23017 | Störungen unterdrücken |
| Kollektorstrom | Ziel ≤ 5 mA | Der AGE-Eingang zieht die Leitung mit seinem Pull-up auf 24 V. Strom ist Pull-up-abhängig. |
| Kollektor-Emitter-Spannung | max. 35 V | LTV-847 Grenzwert, AGE liegt bei 24 V |

**Vor dem Anschluss am AGE messen:**
1. Spannung an jeder AGE-Eingangsleitung im Ruhezustand: erwartet ca. 24 V.
2. Pull-up-Widerstand des AGE (über Datenblatt oder Messung). Daraus folgt, ob die 470 Ω passen.
3. Dass GND des AGE und GND des Controllers **nicht** verbunden sind. Die Optokoppler trennen die Massen.

## 6. Audio (PCM5102A)

| PCM5102A | Verbindung |
|---|---|
| VIN | 3V3 |
| GND | GND |
| LCK | GPIO 16 |
| BCK | GPIO 17 |
| DIN | GPIO 5 |
| SCK | GND (interner PLL-Takt) |
| Ausgang (3,5-mm-Buchse) | Line-Eingang des AGE-Verstärkers, geschirmtes Kabel, Schirm an GND |

Der Anschluss an den AGE-Verstärker braucht eine Masseverbindung zwischen Audioquelle und
Verstärker. Den AGE-GND und den Controller-GND **nicht** über die Audioleitung verbinden, falls
das AGE eine galvanische Trennung hat. Das prüfen wir vor dem Anschluss.

## 7. Noch offen

- Pinbelegung des PCM5102A-Moduls: Der Amazon-Link war nicht abrufbar. Die Beschriftung am
  Modul (VIN, GND, 3V3, LCK, BCK, DIN, SCK) vor dem Anschluss prüfen.
- Pull-up und Eingangsspannung des AGE.
- Ob das AGE mehrere Haltestellen gleichzeitig annimmt (laut Angabe ja, bis zu 16).
