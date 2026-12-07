#include <Arduino.h>
#include <ETH.h>
#include <SD_MMC.h>
#include <HTTPClient.h>
#include <WebServer.h>
#include <WiFiClient.h>
#include <PubSubClient.h>
#include <ArduinoJson.h>
#include <driver/i2s.h>
#include <Wire.h>
#include <time.h>
#include <map>
#include <set>
#include <vector>
#include "config.h"

// ---------------------------------------------------------------
// E-Raum-Controller
//
//  - Ethernet (Olimex ESP32-EVB, Standard-Pins des Boards)
//  - MQTT: Befehle empfangen (cmd, stop), Quittungen senden (ack),
//          Heartbeat (status, retained, Last-Will offline)
//  - SD-Karte (1-Bit): AUDIO/NNNN.WAV, CONFIG/, LOG/ELA.LOG
//  - Ansagen per HTTP nachladen, wenn sie fehlen
//  - Audioausgabe: PWM-Test auf GPIO 4 (AUDIO_BACKEND_PWM) oder I²S (PCM5102A)
//  - Zwei Relais: Ausgang 1 = Relais 1, Ausgang 2 = Relais 2
//
// Protokoll: app/docs/mqtt.md. Struktur der SD-Karte: docs/sd-karte.md.
// Wiedergabe läuft in einer eigenen Task (Kern 0), damit MQTT (Kern 1)
// während der Ansage weiterläuft und ein "stop" sofort wirkt.
// SD_MMC-Pfade sind relativ zur Kartenwurzel (der Mountpoint wird von der Bibliothek gesetzt).
// ---------------------------------------------------------------

WiFiClient netClient;
PubSubClient mqtt(netClient);
WebServer httpServer(80);
static void setupHttp();

static String topicCmd;
static String topicStop;
static String topicAck;
static String topicStatus;

struct AckMsg {
    uint32_t id;
    char state[12];
    char detail[96];
};

struct PlayJob {
    uint32_t id;
    uint32_t audio;
    bool relayOn[RELAY_COUNT];
    bool ageOn[AGE_CHANNELS];
    uint32_t maxMs;
    char url[200];
};

static QueueHandle_t ackQueue;
static QueueHandle_t logQueue;
static volatile bool busy = false;
static volatile bool stopRequested = false;
static volatile uint32_t jobDeadline = 0;
static unsigned long lastStatusMs = 0;

// ---------- Logging: Tasks legen Zeilen in eine Warteschlange, die Hauptschleife schreibt ----------

static void logLine(const String &msg) {
    Serial.println(msg);
    String *copy = new String(msg);
    if (xQueueSend(logQueue, &copy, 0) != pdTRUE) {
        delete copy;  // Warteschlange voll: Zeile verwerfen
    }
}

// Zeitangabe für Log und Startseite: Datum und Uhrzeit, wenn NTP gesetzt ist,
// sonst die Laufzeit seit dem Start.
static String nowText() {
    time_t t = time(nullptr);
    if (t > 1700000000) {
        struct tm tmInfo;
        localtime_r(&t, &tmInfo);
        char buf[24];
        strftime(buf, sizeof(buf), "%Y-%m-%d %H:%M:%S", &tmInfo);
        return String(buf);
    }
    return String("ohne Uhrzeit, Laufzeit ") + String((unsigned long)millis()) + " ms";
}

static void writeLogLine(const String &msg) {
    File current = SD_MMC.open(LOG_FILE, FILE_READ);
    if (current) {
        size_t size = current.size();
        current.close();
        if (size > LOG_MAX_BYTES) {
            SD_MMC.remove(LOG_OLD_FILE);
            SD_MMC.rename(LOG_FILE, LOG_OLD_FILE);
        }
    }

    File log = SD_MMC.open(LOG_FILE, FILE_APPEND);
    if (log) {
        log.printf("%s %s\n", nowText().c_str(), msg.c_str());
        log.close();
    }
}

static void flushLog() {
    String *msg;
    while (xQueueReceive(logQueue, &msg, 0) == pdTRUE) {
        writeLogLine(*msg);
        delete msg;
    }
}

// ---------- Aufräumen alter Ansagen ----------
// CONFIG/AUDIO.IDX: Zeile "NNNN <unix>" = Zeitpunkt der letzten Wiedergabe der Ansage NNNN.

static bool timeValid() {
    return time(nullptr) > 1700000000;  // NTP-Zeit gesetzt (nach 2023)
}

static void loadAudioIndex(std::map<uint32_t, uint32_t> &idx) {
    idx.clear();
    File f = SD_MMC.open(AUDIO_INDEX_FILE, FILE_READ);
    if (!f) {
        return;
    }
    while (f.available()) {
        String line = f.readStringUntil('\n');
        int sp = line.indexOf(' ');
        if (sp <= 0) {
            continue;
        }
        uint32_t id = line.substring(0, sp).toInt();
        uint32_t ts = line.substring(sp + 1).toInt();
        if (id > 0) {
            idx[id] = ts;
        }
    }
    f.close();
}

static void saveAudioIndex(const std::map<uint32_t, uint32_t> &idx) {
    SD_MMC.remove(AUDIO_INDEX_TMP);
    File f = SD_MMC.open(AUDIO_INDEX_TMP, FILE_WRITE);
    if (!f) {
        logLine("Index konnte nicht geschrieben werden");
        return;
    }
    for (const auto &e : idx) {
        f.printf("%04u %lu\n", (unsigned)e.first, (unsigned long)e.second);
    }
    f.close();
    SD_MMC.remove(AUDIO_INDEX_FILE);
    SD_MMC.rename(AUDIO_INDEX_TMP, AUDIO_INDEX_FILE);
}

// Merkt sich die Wiedergabe. Schreibt höchstens einmal pro Tag je Ansage.
static void touchAudioIndex(uint32_t id) {
    if (!timeValid()) {
        return;
    }
    std::map<uint32_t, uint32_t> idx;
    loadAudioIndex(idx);

    uint32_t now = (uint32_t)time(nullptr);
    auto it = idx.find(id);
    if (it != idx.end() && now - it->second < 86400UL) {
        return;
    }
    idx[id] = now;
    saveAudioIndex(idx);
}

static void cleanupOldAudio() {
    std::map<uint32_t, uint32_t> idx;
    loadAudioIndex(idx);
    uint32_t now = (uint32_t)time(nullptr);
    bool changed = false;

    // Dateien einsammeln (Löschen erst nach dem Durchlauf des Verzeichnisses)
    std::vector<String> names;
    std::set<uint32_t> present;
    File dir = SD_MMC.open(AUDIO_DIR);
    if (!dir || !dir.isDirectory()) {
        return;
    }
    for (File e = dir.openNextFile(); e; e = dir.openNextFile()) {
        String name = String(e.name());
        bool isDir = e.isDirectory();
        e.close();
        name = name.substring(name.lastIndexOf('/') + 1);
        if (isDir || name.length() != 8 || !name.endsWith(".WAV")) {
            continue;
        }
        uint32_t id = name.substring(0, 4).toInt();
        if (id == 0) {
            continue;
        }
        present.insert(id);
        names.push_back(name);
    }
    dir.close();

    for (const String &name : names) {
        uint32_t id = name.substring(0, 4).toInt();
        auto it = idx.find(id);
        if (it == idx.end()) {
            // Neu gesehen: Frist beginnt jetzt
            idx[id] = now;
            changed = true;
            continue;
        }
        if (now - it->second > AUDIO_RETENTION_DAYS * 86400UL) {
            String path = String(AUDIO_DIR) + "/" + name;
            if (SD_MMC.remove(path.c_str())) {
                logLine("Aufgeräumt: " + path + " (" + String(AUDIO_RETENTION_DAYS) + " Tage nicht genutzt)");
            } else {
                logLine("Löschen fehlgeschlagen: " + path);
                continue;
            }
            idx.erase(id);
            changed = true;
        }
    }

    // Einträge zu Dateien, die es nicht mehr gibt, entfernen
    for (auto it = idx.begin(); it != idx.end();) {
        if (present.count(it->first) == 0) {
            it = idx.erase(it);
            changed = true;
        } else {
            ++it;
        }
    }

    if (changed) {
        saveAudioIndex(idx);
    }
}

// ---------- Relais ----------

static void setRelay(int n, bool on) {
    int pin = (n == 1) ? RELAY1_PIN : RELAY2_PIN;
    digitalWrite(pin, on ? RELAY_ON : RELAY_OFF);
}

// ---------- MCP23017: 16 Ausgänge für die AGE-Aufschaltung (über LTV-847) ----------
// Ausgang k (1..16) = GPA0..7 (k 1..8) bzw. GPB0..7 (k 9..16).
// Verdrahtung: MCP-Pin -> 470 Ω -> LED-Anode, LED-Kathode an GND.
// HIGH = LED an = AGE-Leitung auf GND = aktiv. LOW = inaktiv (auch ohne Versorgung).

static const uint8_t MCP_ADDR = 0x20;
static bool mcpOk = false;
static uint8_t mcpOlat[2] = {0x00, 0x00};  // alle inaktiv

static bool mcpWrite(uint8_t reg, uint8_t value) {
    Wire.beginTransmission(MCP_ADDR);
    Wire.write(reg);
    Wire.write(value);
    return Wire.endTransmission() == 0;
}

static void mcpInit() {
    Wire.begin(I2C_SDA_PIN, I2C_SCL_PIN, 100000);

    // Diagnose: alle Adressen am Bus ausgeben (MCP23017 erscheint als 0x20)
    int found = 0;
    for (uint8_t addr = 1; addr < 127; addr++) {
        Wire.beginTransmission(addr);
        if (Wire.endTransmission() == 0) {
            logLine(String("I²C-Gerät gefunden: 0x") + String(addr, HEX));
            found++;
        }
    }
    if (found == 0) {
        logLine("I²C-Bus: kein Gerät gefunden (SDA/SCL, Versorgung, RESET prüfen)");
    }

    Wire.beginTransmission(MCP_ADDR);
    mcpOk = (Wire.endTransmission() == 0);
    if (!mcpOk) {
        logLine("MCP23017 nicht gefunden (I²C-Adresse 0x20): AGE-Ausgänge aus");
        return;
    }
    // Erst den Ausgabewert auf inaktiv (LOW) setzen, dann die Richtung umschalten (kein Impuls)
    mcpWrite(0x14, 0x00);  // OLATA
    mcpWrite(0x15, 0x00);  // OLATB
    mcpWrite(0x00, 0x00);  // IODIRA: Ausgänge
    mcpWrite(0x01, 0x00);  // IODIRB: Ausgänge
    logLine("MCP23017 bereit: 16 AGE-Ausgänge");
}

static void setAgeOutput(int channel, bool active) {
    if (!mcpOk || channel < 1 || channel > AGE_CHANNELS) {
        return;
    }
    int idx = channel - 1;
    int bank = idx / 8;
    uint8_t bit = (uint8_t)(1 << (idx % 8));
    bool wasActive = (mcpOlat[bank] & bit) != 0;
    if (wasActive == active) {
        return;  // kein Wechsel, nichts zu tun und nichts zu loggen
    }
    if (active) {
        mcpOlat[bank] |= bit;
    } else {
        mcpOlat[bank] &= (uint8_t)~bit;
    }
    mcpWrite(bank == 0 ? 0x14 : 0x15, mcpOlat[bank]);
    logLine(String("AGE-Ausgang ") + String(channel) + " (" + (bank == 0 ? "GPA" : "GPB")
            + String(idx % 8) + ") " + (active ? "aktiv" : "inaktiv"));
}

// Schaltet alle Relais und alle AGE-Ausgänge. on=false gibt alles frei.
static void setAllRelays(bool on) {
    setRelay(1, on);
    setRelay(2, on);
    if (!on) {
        for (int ch = 1; ch <= AGE_CHANNELS; ch++) {
            setAgeOutput(ch, false);
        }
    }
}

// ---------- Quittungen (werden im Hauptloop veröffentlicht) ----------

static void queueAck(uint32_t id, const char *state, const char *detail = "") {
    AckMsg msg;
    msg.id = id;
    strlcpy(msg.state, state, sizeof(msg.state));
    strlcpy(msg.detail, detail, sizeof(msg.detail));
    xQueueSend(ackQueue, &msg, 0);

    String line = String("ack ") + String((unsigned long)id) + " " + state;
    if (detail[0] != '\0') {
        line += String(" ") + detail;
    }
    logLine(line);
}

static void publishAck(const AckMsg &msg) {
    JsonDocument doc;
    doc["id"] = msg.id;
    doc["state"] = msg.state;
    if (msg.detail[0] != '\0') {
        doc["detail"] = msg.detail;
    }

    char out[200];
    size_t n = serializeJson(doc, out, sizeof(out));
    mqtt.publish(topicAck.c_str(), out, n);
}

// ---------- Audio: Download per HTTP ----------

static bool downloadFile(const char *url, const char *path) {
    HTTPClient http;
    http.begin(url);
    int code = http.GET();

    if (code != HTTP_CODE_OK) {
        logLine(String("download ") + url + ": HTTP " + String(code));
        http.end();
        return false;
    }

    // Temporärer Name im 8.3-Format (FAT ohne lange Namen)
    String tmp = String(AUDIO_DIR) + "/DL.TMP";
    if (!SD_MMC.exists(AUDIO_DIR)) {
        SD_MMC.mkdir(AUDIO_DIR);
    }
    SD_MMC.remove(tmp.c_str());
    File out = SD_MMC.open(tmp.c_str(), FILE_WRITE);
    if (!out) {
        logLine(String("download: konnte ") + tmp + " nicht schreiben");
        http.end();
        return false;
    }

    WiFiClient *stream = http.getStreamPtr();
    int expected = http.getSize();
    uint8_t buf[1024];
    int total = 0;
    unsigned long lastData = millis();

    while (http.connected() && (expected < 0 || total < expected)) {
        size_t avail = stream->available();
        if (avail) {
            int n = stream->readBytes(buf, min(avail, sizeof(buf)));
            out.write(buf, n);
            total += n;
            lastData = millis();
        } else if (millis() - lastData > 10000) {
            break;  // 10 s ohne Daten: abbrechen
        } else {
            delay(1);
        }
    }

    out.close();
    http.end();

    if (expected >= 0 && total != expected) {
        SD_MMC.remove(tmp.c_str());
        logLine(String("download unvollständig: ") + String(total) + " von " + String(expected) + " Bytes");
        return false;
    }

    SD_MMC.remove(path);
    bool ok = SD_MMC.rename(tmp.c_str(), path);
    logLine(String("download ok: ") + path + " (" + String(total) + " Bytes)");
    return ok;
}

// ---------- Audio: WAV-Header ----------

// Liest den Header bis zum data-Chunk. Gibt die Datenlänge zurück, 0 bei Fehler.
static uint32_t wavDataStart(File &f) {
    uint8_t hdr[12];
    if (f.read(hdr, 12) != 12 || memcmp(hdr, "RIFF", 4) != 0 || memcmp(hdr + 8, "WAVE", 4) != 0) {
        return 0;
    }

    while (f.available() >= 8) {
        uint8_t ck[8];
        f.read(ck, 8);
        uint32_t size = ck[4] | (ck[5] << 8) | (ck[6] << 16) | ((uint32_t)ck[7] << 24);

        if (memcmp(ck, "fmt ", 4) == 0) {
            uint8_t fmt[16];
            f.read(fmt, min<uint32_t>(size, 16));
            uint16_t format = fmt[0] | (fmt[1] << 8);
            uint16_t channels = fmt[2] | (fmt[3] << 8);
            uint32_t rate = fmt[4] | (fmt[5] << 8) | (fmt[6] << 16) | ((uint32_t)fmt[7] << 24);
            uint16_t bits = fmt[14] | (fmt[15] << 8);
            if (format != 1 || channels != 1 || bits != 16 || rate != AUDIO_SAMPLE_RATE) {
                logLine(String("WAV-Format nicht unterstützt: fmt=") + String(format) + " ch=" + String(channels)
                        + " bits=" + String(bits) + " rate=" + String((unsigned long)rate));
                return 0;
            }
            if (size > 16) {
                f.seek(f.position() + (size - 16));
            }
            if (size & 1) {
                f.seek(f.position() + 1);
            }
        } else if (memcmp(ck, "data", 4) == 0) {
            return size;
        } else {
            f.seek(f.position() + size + (size & 1));
        }
    }
    return 0;
}

// ---------- Audioausgabe ----------

#if AUDIO_BACKEND_PWM
// Ein 16-Bit-Sample als 8-Bit-PWM ausgeben, mit fester Taktung (16 kHz)
static void outputSamplesPwm(const uint8_t *buf, size_t bytes, uint32_t &nextUs) {
    for (size_t i = 0; i + 1 < bytes; i += 2) {
        int16_t s = (int16_t)(buf[i] | (buf[i + 1] << 8));
        uint8_t v = (uint8_t)((s + 32768) >> 8);
        ledcWrite(AUDIO_PWM_PIN, v);
        while ((int32_t)(micros() - nextUs) < 0) {
        }
        nextUs += 62;  // 1e6 / 16000 Hz, ergibt ca. 0,8 % Tempoabweichung
    }
}
#endif

// Spielt die Datei ab. Bricht bei stopRequested oder nach maxMs ab.
static bool playWav(File &f, uint32_t maxMs) {
    uint32_t dataSize = wavDataStart(f);
    if (dataSize == 0) {
        return false;
    }

    static uint8_t buf[512];
    uint32_t remaining = dataSize;
    uint32_t start = millis();
#if AUDIO_BACKEND_PWM
    uint32_t nextUs = micros();
#endif

    while (remaining > 0 && !stopRequested && (millis() - start) < maxMs) {
        size_t want = min<size_t>(remaining, sizeof(buf));
        int n = f.read(buf, want);
        if (n <= 0) {
            break;
        }
#if AUDIO_BACKEND_PWM
        outputSamplesPwm(buf, n, nextUs);
#else
        size_t written = 0;
        i2s_write(I2S_NUM_0, buf, n, &written, portMAX_DELAY);
#endif
        remaining -= n;
    }

#if AUDIO_BACKEND_PWM
    ledcWrite(AUDIO_PWM_PIN, 128);  // Mittelstellung, kein Knacken am Ende
#endif
    if (!stopRequested) {
        delay(50);
    }
    return true;
}

// ---------- Wiedergabe-Task ----------

static void playTask(void *param) {
    PlayJob *job = (PlayJob *)param;

    char path[64];
    snprintf(path, sizeof(path), "%s/%04u.WAV", AUDIO_DIR, (unsigned)job->audio);

    if (!SD_MMC.exists(path)) {
        if (job->url[0] == '\0') {
            queueAck(job->id, "error", "Ansagedatei fehlt auf der SD und keine URL im Befehl");
            goto finish;
        }
        if (!downloadFile(job->url, path)) {
            queueAck(job->id, "error", "Download der Ansage fehlgeschlagen (Grund im Log)");
            goto finish;
        }
    }

    {
        File f = SD_MMC.open(path, FILE_READ);
        if (!f) {
            queueAck(job->id, "error", "Ansagedatei nicht lesbar");
            goto finish;
        }

        touchAudioIndex(job->audio);

        for (int i = 0; i < RELAY_COUNT; i++) {
            setRelay(i + 1, job->relayOn[i]);
        }
        for (int ch = 1; ch <= AGE_CHANNELS; ch++) {
            setAgeOutput(ch, job->ageOn[ch - 1]);
        }
        queueAck(job->id, "started");

        bool ok = playWav(f, job->maxMs);
        f.close();

        setAllRelays(false);
        if (!ok) {
            queueAck(job->id, "error", "WAV-Datei ungültig");
        } else if (stopRequested) {
            queueAck(job->id, "done", "abgebrochen");
        } else {
            queueAck(job->id, "done");
        }
    }

finish:
    setAllRelays(false);
    stopRequested = false;
    busy = false;
    delete job;
    vTaskDelete(NULL);
}

// ---------- MQTT ----------

static void onMessage(char *topic, byte *payload, unsigned int length) {
    JsonDocument doc;
    if (deserializeJson(doc, payload, length)) {
        logLine(String("JSON ungültig auf ") + topic);
        return;
    }

    uint32_t id = doc["id"] | 0;
    String t(topic);

    if (t == topicStop) {
        stopRequested = true;
        if (!busy) {
            setAllRelays(false);
        }
        queueAck(id, "done", "stop");
        return;
    }

    if (t != topicCmd) {
        return;
    }

    if (busy) {
        queueAck(id, "error", "Controller ist beschäftigt");
        return;
    }

    PlayJob job = {};
    job.id = id;
    job.audio = doc["audio"] | 0;
    job.maxMs = doc["max_ms"] | 0;
    uint32_t durationMs = doc["duration_ms"] | 0;
    const char *url = doc["url"] | "";
    strlcpy(job.url, url, sizeof(job.url));

    if (durationMs == 0 || job.maxMs < durationMs) {
        queueAck(id, "error", "duration_ms/max_ms ungültig");
        return;
    }
    if (job.audio > 9999) {
        queueAck(id, "error", "Ansagen-ID ungültig");
        return;
    }

    // pins: 1..16 = AGE-Ausgänge (MCP23017), 101/102 = Relais 1/2 am Board
    JsonArrayConst pins = doc["pins"];
    for (JsonVariantConst p : pins) {
        int pin = p | 0;
        if (pin >= 1 && pin <= AGE_CHANNELS) {
            if (!mcpOk) {
                queueAck(id, "error", "MCP23017 nicht verfügbar");
                return;
            }
            job.ageOn[pin - 1] = true;
        } else if (pin == PIN_RELAY1) {
            job.relayOn[0] = true;
        } else if (pin == PIN_RELAY2) {
            job.relayOn[1] = true;
        } else {
            char detail[64];
            snprintf(detail, sizeof(detail), "Ausgang %d nicht vorhanden", pin);
            queueAck(id, "error", detail);
            return;
        }
    }

    PlayJob *copy = new PlayJob(job);
    busy = true;
    stopRequested = false;
    jobDeadline = millis() + job.maxMs;
    // Kern 0: die Hauptschleife auf Kern 1 bleibt für MQTT frei
    xTaskCreatePinnedToCore(playTask, "play", 8192, copy, 1, NULL, 0);
}

static void mqttConnect() {
    while (!mqtt.connected()) {
        logLine(String("MQTT verbinden mit ") + MQTT_HOST + ":" + String(MQTT_PORT));
        bool ok = mqtt.connect(
            ELA_DEVICE_ID, MQTT_USER, MQTT_PASS,
            topicStatus.c_str(), 1, true, "{\"state\":\"offline\"}");

        if (ok) {
            mqtt.subscribe(topicCmd.c_str(), 1);
            mqtt.subscribe(topicStop.c_str(), 1);
            mqtt.publish(topicStatus.c_str(), "{\"state\":\"online\"}", true);
            logLine("MQTT verbunden");
        } else {
            logLine(String("MQTT-Fehler rc=") + String(mqtt.state()) + ", neuer Versuch in 3 s");
            delay(3000);
        }
    }
}

// ---------- Setup / Loop ----------

void setup() {
    Serial.begin(115200);
    delay(300);
    Serial.println("\n=== E-Raum-Controller ===");

    logQueue = xQueueCreate(32, sizeof(String *));
    ackQueue = xQueueCreate(16, sizeof(AckMsg));

    // Relais sofort aus, bevor sie als Ausgang geschaltet werden
    digitalWrite(RELAY1_PIN, RELAY_OFF);
    digitalWrite(RELAY2_PIN, RELAY_OFF);
    pinMode(RELAY1_PIN, OUTPUT);
    pinMode(RELAY2_PIN, OUTPUT);
    pinMode(BUTTON_PIN, INPUT);

    if (!SD_MMC.begin(SD_MOUNT_POINT, SD_1BIT_MODE)) {
        Serial.println("FEHLER: SD-Karte nicht erkannt");
    } else {
        Serial.printf("SD eingebunden, %llu MB\n", SD_MMC.totalBytes() / (1024ULL * 1024ULL));
        // Ordnerstruktur nach docs/sd-karte.md
        const char *dirs[] = {AUDIO_DIR, CONFIG_DIR, LOG_DIR};
        for (const char *d : dirs) {
            if (!SD_MMC.exists(d)) {
                bool made = SD_MMC.mkdir(d);
                Serial.printf("Ordner %s angelegt: %s\n", d, made ? "ja" : "NEIN");
            } else {
                Serial.printf("Ordner %s vorhanden\n", d);
            }
        }
        // Prüfung: Ordner-Inhalt und Logdatei-Größe ausgeben
        File audio = SD_MMC.open(AUDIO_DIR);
        for (File e = audio.openNextFile(); e; e = audio.openNextFile()) {
            Serial.printf("  %s/%s (%u Bytes)\n", AUDIO_DIR, e.name(), (unsigned)e.size());
        }
        audio.close();
        File logf = SD_MMC.open(LOG_FILE, FILE_READ);
        Serial.printf("Logdatei %s: %s\n", LOG_FILE, logf ? "vorhanden" : "fehlt (wird beim ersten Eintrag angelegt)");
        if (logf) {
            Serial.printf("  Größe: %u Bytes\n", (unsigned)logf.size());
            logf.close();
        }
    }

#if AUDIO_BACKEND_PWM
    // Test-Ausgabe: 8-Bit-PWM auf GPIO 4, Tiefpass (2,2 kΩ + 10 nF) davor
    // Arduino-ESP32 3.x: ledcAttach(Pin, Frequenz, Auflösung), ledcWrite über den Pin
    ledcAttach(AUDIO_PWM_PIN, AUDIO_PWM_FREQ, 8);
    ledcWrite(AUDIO_PWM_PIN, 128);
#else
    i2s_config_t i2sConfig = {
        .mode = (i2s_mode_t)(I2S_MODE_MASTER | I2S_MODE_TX),
        .sample_rate = AUDIO_SAMPLE_RATE,
        .bits_per_sample = I2S_BITS_PER_SAMPLE_16BIT,
        .channel_format = I2S_CHANNEL_FMT_ONLY_LEFT,
        .communication_format = I2S_COMM_FORMAT_STAND_I2S,
        .intr_alloc_flags = ESP_INTR_FLAG_LEVEL1,
        .dma_buf_count = 8,
        .dma_buf_len = 256,
        .use_apll = false,
        .tx_desc_auto_clear = true,
        .fixed_mclk = 0,
    };
    i2s_pin_config_t i2sPins = {
        .mck_io_num = I2S_PIN_NO_CHANGE,
        .bck_io_num = I2S_BCK_PIN,
        .ws_io_num = I2S_WS_PIN,
        .data_out_num = I2S_DOUT_PIN,
        .data_in_num = I2S_PIN_NO_CHANGE,
    };
    i2s_driver_install(I2S_NUM_0, &i2sConfig, 0, NULL);
    i2s_set_pin(I2S_NUM_0, &i2sPins);
#endif

    mcpInit();

    // Ethernet mit den Standard-Pins des Olimex-Boards
    ETH.begin();
    Serial.print("Ethernet: warte auf IP ");
    unsigned long t0 = millis();
    while (ETH.localIP() == IPAddress(0, 0, 0, 0) && millis() - t0 < 20000) {
        delay(250);
        Serial.print('.');
    }
    Serial.println();
    logLine(String("IP: ") + ETH.localIP().toString());
    setupHttp();

    // Uhrzeit per NTP, Zeitzone Berlin. Ohne Uhrzeit wird nicht aufgeräumt.
    configTzTime(TZ_BERLIN, NTP_SERVER);
    for (int i = 0; i < 20 && !timeValid(); i++) {
        delay(500);
    }
    logLine(timeValid() ? "Uhrzeit per NTP gesetzt" : "Uhrzeit nicht gesetzt: Aufräumen aus");

    String base = String("ela/") + ELA_DEVICE_ID;
    topicCmd = base + "/cmd";
    topicStop = base + "/stop";
    topicAck = base + "/ack";
    topicStatus = base + "/status";

    mqtt.setServer(MQTT_HOST, MQTT_PORT);
    mqtt.setBufferSize(512);
    mqtt.setCallback(onMessage);

    logLine("Start, Audio-Ausgang: " AUDIO_BACKEND_NAME);
}

// ---------- HTTP: Logdatei abrufbar machen (nur im LAN, keine Authentifizierung) ----------

static void sendFile(const char *path) {
    File f = SD_MMC.open(path, FILE_READ);
    if (!f) {
        httpServer.send(404, "text/plain", String("nicht vorhanden: ") + path);
        return;
    }
    httpServer.streamFile(f, "text/plain; charset=utf-8");
    f.close();
}

static void setupHttp() {
    httpServer.on("/log", []() { sendFile(LOG_FILE); });
    httpServer.on("/log/old", []() { sendFile(LOG_OLD_FILE); });
    httpServer.on("/", []() {
        httpServer.send(200, "text/plain", String("E-Raum-Controller ") + ELA_DEVICE_ID
                        + "\nZeit: " + nowText() + "\n/log\n/log/old\n");
    });
    httpServer.begin();
    logLine("HTTP: /log und /log/old auf Port 80");
}

void loop() {
    if (!mqtt.connected()) {
        mqttConnect();
    }
    mqtt.loop();
    httpServer.handleClient();

    AckMsg ack;
    while (xQueueReceive(ackQueue, &ack, 0) == pdTRUE) {
        publishAck(ack);
    }

    // Einmal täglich alte Ansagen löschen, nur wenn keine Ansage läuft
    static uint32_t lastCleanup = 0;
    if (!busy && timeValid()) {
        uint32_t nowS = (uint32_t)time(nullptr);
        if (lastCleanup == 0 || nowS - lastCleanup >= 86400UL) {
            cleanupOldAudio();
            lastCleanup = nowS;
        }
    }

    // Log nur schreiben, wenn keine Wiedergabe auf die SD-Karte zugreift
    if (!busy) {
        flushLog();
    }

    // Sicherheitsnetz: nach max_ms müssen die Relais aus sein, auch wenn die Task hängt
    if (busy && millis() > jobDeadline + WATCHDOG_MARGIN_MS) {
        logLine("WATCHDOG: Relais werden freigegeben");
        setAllRelays(false);
        stopRequested = true;
    }

    if (millis() - lastStatusMs >= STATUS_INTERVAL_MS) {
        lastStatusMs = millis();
        mqtt.publish(topicStatus.c_str(), "{\"state\":\"online\"}", true);
    }
}
