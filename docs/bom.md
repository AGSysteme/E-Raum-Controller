# Stückliste (ELA-Controller)

Stand: Hardware-Planung. Die Angaben zu Widerständen gelten für 3,3 V Logik.

## Vorhanden

| Bauteil | Hinweis |
|---|---|
| joy-it SBC-NodeMCU-ESP32 | ESP32 Dev Module |
| RS485-Modul mit Auto-Direction (VCC, GND, RxD, TxD) | 3,3 V Betrieb |
| SD-Modul (SPI, Hailege) | Betrieb mit 5 V, MISO-Pegel gemessen 3,29 V |

## Neu zu bestellen

| Menge | Bauteil | Zweck |
|---|---|---|
| 1 | PCM5102A I²S-DAC-Modul (Line-Ausgang) | Audio, 32 Bit, ersetzt den internen 8-Bit-DAC |
| 1 | MCP23017 Breakout mit Stiftleiste | 16 Ausgänge über I²C (Adresse 0x20) |
| 4 | LTV-847 (Vierfach-Optokoppler, DIP-16, Transistor-Ausgang) | je 4 Kanäle, insgesamt 16 Ausgänge |
| 16 | Vorwiderstand für die LED, 330 bis 470 Ω | Strom je LED, endgültig nach Messung am AGE |
| 2 | 4,7 kΩ | I²C-Pull-ups (SDA, SCL) |
| 1 | 10 kΩ | Pull-up am RESET des MCP23017 |
| 2 | 100 nF Keramik | Entkopplung am MCP23017 und am PCM5102A |
| 1 | Schraubklemmleiste 16-polig (oder 2 × 8) | Anschluss an den AGE |

## Schaltung je Ausgang

```
MCP23017 Pin ──[ 330–470 Ω ]──▶ LED ──┐
                                      │  (Optokoppler LTV-847, ein Kanal)
AGE-Leitung ◀── Kollektor ◀───────────┘ Emitter ─▶ AGE-GND
```

- Ausgang des MCP23017 LOW: LED an, Transistor leitet, AGE-Leitung auf GND (aktiv).
- Ausgang HIGH oder Stromausfall: LED aus, AGE-Leitung bleibt inaktiv (24 V).
- Der Strom über den Transistor muss unter dem zulässigen Wert bleiben. Dafür braucht es den Pull-up-Wert am AGE-Eingang. Den bitte am AGE messen oder im Datenblatt nachsehen, bevor die Widerstände gewählt werden.

## Hinweise zur Bestellung

- LTV-847 bei Digi-Key kann eine lange Lieferzeit haben. Alternativ Lieferanten wie LCSC prüfen. Ein Vergleich der Bestände ist vor dem Bestellen sinnvoll.
- PC817 ist bei Digi-Key als „out of sale“ gelistet und entfällt damit.
- Die Eingänge des AGE müssen vor dem Verdrahten gemessen werden, damit die Werte passen.
