# Pinbelegung: Olimex ESP32-EVB (E-Raum-Controller)

Die GPIO-Zuordnung stammt aus dem Schaltplan `HARDWARE/REV-L/ESP32-EVB_Rev_L.pdf`
(GitHub OLIMEX/ESP32-EVB), Seite „ESP32-WROOM-32“ und „Extension“ (EXT1) sowie „UEXT“.
Dort steht bei jedem GPIO der Netzname, den das Board nutzt.

Weitere Quellen:
- Beispiel `SOFTWARE/Arduino IDE examples/RELAY/RELAY.ino` (Relais 32/33, Taster 34)
- Handbuch `DOCS/ESP32-EVB-user-manual.pdf` (SD-Karte im 1-Bit-Modus)

## Belegt durch das Board

| Funktion | GPIO | Schaltplan-Netz | Hinweis |
|---|---|---|---|
| Relais 1 | 32 | `REL1` | HIGH = eingeschaltet (Annahme, am Relais prüfen) |
| Relais 2 | 33 | `REL2` | wie Relais 1 |
| Taster | 34 | `BUT1` | nur Eingang |
| Ethernet Takt | 0 | `XTAL1/CLKIN` | Takt vom PHY, Eingang |
| Ethernet MDIO / MDC | 18 / 23 | `MDIO(RMII)` / `MDC(RMII)` | nicht ändern |
| Ethernet Daten | 19, 21, 22, 25, 26, 27 | `EMAC_TXD0`, `EMAC_TX_EN`, `EMAC_TXD1`, `EMAC_RXD0`, `EMAC_RXD1`, `EMAC_RX_CRS_DV` | nicht ändern |
| microSD (1-Bit) | CLK 14, CMD 15, DAT0 2 | `HS2_CLK`, `HS2_CMD`, `HS2_DATA0` | `SD_MMC.begin(…, true)` |
| CAN | 5 (TX), 35 (RX) | `CAN-TX`, `CAN-RX` | nicht verwenden, siehe unten |
| IR | 12 (TX), 39 (RX) | `IR_Transmit`, `IR_RECEIVE` | nicht verwenden |

## Für eigene Nutzung (EXT1 und UEXT)

| Funktion | GPIO | Anschluss | Hinweis |
|---|---|---|---|
| I²C SDA (MCP23017) | 13 | UEXT Pin 6, EXT1 Pin 14 | Pull-ups 10 kΩ auf der Platine |
| I²C SCL (MCP23017) | 16 | UEXT Pin 5, EXT1 Pin 17 | Pull-ups 10 kΩ auf der Platine |
| I²S BCK (PCM5102A) | 4 | UEXT Pin 3, EXT1 Pin 5 (`U1TXD`) | nicht belegt |
| I²S LCK (PCM5102A) | 17 | UEXT Pin 10, EXT1 Pin 18 (`SPI_CS`) | nicht belegt |
| I²S DIN (PCM5102A) | 5 | EXT1 Pin 6 (`CAN-TX`) | CAN-Anschluss nicht belegen, sonst sendet der Transceiver |
| PWM-Test-Audio | 4 | EXT1 Pin 5 | Übergang: nur solange kein PCM5102A angeschlossen ist |

UEXT: Pin 1 = 3,3 V (gefiltert), Pin 2 = GND, Pin 3 = TX, Pin 4 = RX, Pin 5 = SCL, Pin 6 = SDA, Pin 7 = MOSI, Pin 8 = MISO, Pin 9 = SCK, Pin 10 = CS. Der MCP23017 hängt an 3,3 V, GND, SCL und SDA.

Hinweis: Der UEXT-Anschluss und die Pins von EXT1 sind nicht mit Bauteilen auf dem Board belegt, außer den genannten Netzen.

## Nicht verwenden

- **GPIO 0, 2, 5, 12, 15:** Strapping-Pins, beeinflussen den Start. GPIO 5 wird trotzdem als DIN genutzt, nach dem Start unkritisch. GPIO 2 und 15 sind SD-Karte.
- **GPIO 34 bis 39:** nur Eingang.
- **GPIO 1 und 3:** USB-Seriell (CH340). Nicht als Ausgang setzen, sonst wird der CH340 über GPIO 3 mitversorgt (Hinweis aus dem Herstellerhandbuch).
- **GPIO 25 und 26:** Ethernet-Datenleitungen. Der interne DAC ist deshalb nicht nutzbar.
- **GPIO 35:** CAN-RX, nur Eingang.

## Ungeklärt

- Polarität der Relais: „HIGH = eingeschaltet“ ist eine Annahme aus dem Beispiel.
- Die Pull-ups auf dem Board für I²C: Werte (10 kΩ) aus dem Schaltplan abgelesen, mit Multimeter prüfen.
