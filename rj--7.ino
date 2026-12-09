#define ENABLE_USER_AUTH
#define ENABLE_DATABASE

#include <Arduino.h>
#include <WiFi.h>
#include <WiFiClientSecure.h>
#include <FirebaseClient.h>
#include <DHT.h>
#include <LittleFS.h>
#include <WebServer.h>
#include <Preferences.h>
#include <time.h>

// ============================================================
// RJ ACTIVITY 7
// ESP32 + DHT11 + PIR + FIREBASE + DUAL LED
// NO SD CARD - LITTLEFS
// ============================================================

// FIREBASE CONFIGURATION
#define API_KEY "AIzaSyBeAHm65ky0p5mDpSMp6obm3FFcHIF-NCs"
#define USER_EMAIL "rjbeboso2@gmail.com"
#define USER_PASSWORD "rjbeboso123"

#define DATABASE_URL \
"https://rjbeboso-5c489-default-rtdb.europe-west1.firebasedatabase.app"

// WIFI PORTAL
const char* AP_SSID = "RJ_Beboso_Setup";

// ============================================================
// HARDWARE PINS
// ============================================================

#define DHT_PIN 4
#define DHT_TYPE DHT11

#define PIR_PIN 27

#define LED1_PIN 25
#define LED2_PIN 26

// DIRECT LED: ACTIVE HIGH
#define LED_ON HIGH
#define LED_OFF LOW

// ============================================================
// TIMING
// ============================================================

const unsigned long SAMPLE_INTERVAL_MS = 10000;
const unsigned long COMMAND_CHECK_INTERVAL_MS = 1000;

const long GMT_OFFSET_SEC = 8L * 60L * 60L;
const int DAYLIGHT_OFFSET_SEC = 0;

// ============================================================
// OBJECTS
// ============================================================

DHT dht(DHT_PIN, DHT_TYPE);

WebServer server(80);
Preferences preferences;

WiFiClientSecure ssl_client;

using AsyncClient = AsyncClientClass;
AsyncClient aClient(ssl_client);

UserAuth user_auth(
    API_KEY,
    USER_EMAIL,
    USER_PASSWORD
);

FirebaseApp app;
RealtimeDatabase Database;

// ============================================================
// GLOBAL VARIABLES
// ============================================================

// Manual settings from Firebase
bool manualLED1 = false;
bool manualLED2 = false;

// PIR state
bool motionDetected = false;

// Actual physical LED states
bool actualLED1 = false;
bool actualLED2 = false;

// Firebase synchronization
bool commandsInitialized = false;
bool statusNeedsPublish = true;

bool lastPublishedMotion = false;
bool lastPublishedLED1 = false;
bool lastPublishedLED2 = false;

unsigned long lastSampleMs = 0;
unsigned long lastCommandCheckMs = 0;

// ============================================================
// TIME FUNCTIONS
// ============================================================

bool isValidEpoch(time_t epoch) {
    return epoch >= 1704067200;
}

String dateFromEpoch(time_t epoch) {
    struct tm timeinfo;
    localtime_r(&epoch, &timeinfo);

    char buffer[16];

    strftime(
        buffer,
        sizeof(buffer),
        "%Y-%m-%d",
        &timeinfo
    );

    return String(buffer);
}

String timeFromEpoch(time_t epoch) {
    struct tm timeinfo;
    localtime_r(&epoch, &timeinfo);

    char buffer[16];

    strftime(
        buffer,
        sizeof(buffer),
        "%H:%M:%S",
        &timeinfo
    );

    return String(buffer);
}

// ============================================================
// NTP TIME INITIALIZATION
// ============================================================

void initializeTime() {
    Serial.println();
    Serial.println("[TIME] Starting NTP synchronization...");

    configTime(
        GMT_OFFSET_SEC,
        DAYLIGHT_OFFSET_SEC,
        "pool.ntp.org",
        "time.nist.gov",
        "time.google.com"
    );

    Serial.print("[TIME] Waiting for time");

    struct tm timeinfo;
    int retry = 0;

    while (
        !getLocalTime(&timeinfo) &&
        retry < 20
    ) {
        Serial.print(".");
        delay(500);
        retry++;
    }

    Serial.println();

    if (getLocalTime(&timeinfo)) {
        Serial.println("[TIME] Synchronized!");

        Serial.print("[TIME] Date: ");
        Serial.println(dateFromEpoch(time(nullptr)));

        Serial.print("[TIME] Time: ");
        Serial.println(timeFromEpoch(time(nullptr)));
    } else {
        Serial.println("[TIME ERROR] Synchronization failed.");
    }
}

// ============================================================
// LITTLEFS INITIALIZATION
// ============================================================

void initializeLittleFS() {
    Serial.println("[LittleFS] Mounting filesystem...");

    if (!LittleFS.begin(true)) {
        Serial.println("[LittleFS ERROR] Mount failed.");

        while (true) {
            delay(1000);
        }
    }

    Serial.println("[LittleFS] Mounted successfully.");

    Serial.println(
        LittleFS.exists("/index.html")
        ? "[FILE] index.html FOUND"
        : "[FILE ERROR] index.html MISSING"
    );

    Serial.println(
        LittleFS.exists("/style.css")
        ? "[FILE] style.css FOUND"
        : "[FILE ERROR] style.css MISSING"
    );

    Serial.println(
        LittleFS.exists("/script.js")
        ? "[FILE] script.js FOUND"
        : "[FILE ERROR] script.js MISSING"
    );

    Serial.println(
        LittleFS.exists("/wifi.html")
        ? "[FILE] wifi.html FOUND"
        : "[FILE ERROR] wifi.html MISSING"
    );
}

// ============================================================
// WEBSITE FILE HANDLER
// ============================================================

void handleFile(String path, String contentType) {
    if (!LittleFS.exists(path)) {
        server.send(
            404,
            "text/plain",
            "File not found: " + path
        );

        Serial.println("[FILE ERROR] Missing: " + path);
        return;
    }

    File file = LittleFS.open(path, "r");
    server.streamFile(file, contentType);
    file.close();
}

// ============================================================
// WIFI PORTAL PAGE ROUTES
// ============================================================

void setupWiFiPortalRoutes() {

    server.on("/", HTTP_GET, []() {
        handleFile("/wifi.html", "text/html");
    });

    server.on("/wifi.html", HTTP_GET, []() {
        handleFile("/wifi.html", "text/html");
    });

    server.on("/save", HTTP_POST, []() {
        String ssid = server.arg("ssid");
        String password = server.arg("pass");

        ssid.trim();

        if (ssid.length() == 0) {
            server.send(
                400,
                "text/plain",
                "WiFi SSID is required."
            );
            return;
        }

        if (
            password.length() > 0 &&
            password.length() < 8
        ) {
            server.send(
                400,
                "text/plain",
                "WiFi password must be at least 8 characters."
            );
            return;
        }

        if (password.length() > 63) {
            server.send(
                400,
                "text/plain",
                "WiFi password is too long."
            );
            return;
        }

        Serial.println();
        Serial.println("[WiFi] Saving credentials...");

        preferences.begin("rj-wifi", false);
        preferences.putString("ssid", ssid);
        preferences.putString("password", password);
        preferences.end();

        Serial.println("[WiFi] Credentials saved.");

        server.send(
            200,
            "text/html",
            "<!DOCTYPE html>"
            "<html><head>"
            "<meta name='viewport' content='width=device-width,initial-scale=1'>"
            "<title>RJ WiFi Saved</title>"
            "</head>"
            "<body style='font-family:Arial;text-align:center;"
            "padding:35px;background:#0f172a;color:#38bdf8;'>"
            "<h2>WiFi Settings Saved!</h2>"
            "<p>RJ ESP32 is restarting.</p>"
            "<p>Please wait while it connects to your home WiFi.</p>"
            "<p>Check Serial Monitor for the new IP address.</p>"
            "</body></html>"
        );

        Serial.println("[WiFi] Restarting ESP32...");
        delay(2000);
        ESP.restart();
    });

    server.onNotFound([]() {
        server.sendHeader(
            "Location",
            "http://192.168.4.1/",
            true
        );

        server.send(302, "text/plain", "");
    });

    server.begin();

    Serial.println("[WEB SERVER] WiFi portal started.");
}

// ============================================================
// START OPEN WIFI PORTAL
// ============================================================

void startWiFiPortal() {
    Serial.println();
    Serial.println("====================================");
    Serial.println("[WiFi] STARTING RJ WIFI MANAGER");
    Serial.println("====================================");

    WiFi.disconnect(true);
    WiFi.mode(WIFI_AP);

    delay(500);

    bool apStarted = WiFi.softAP(AP_SSID);

    if (!apStarted) {
        Serial.println("[WiFi ERROR] Cannot start access point.");
        delay(3000);
        ESP.restart();
        return;
    }

    Serial.println("[WiFi] Access Point Started.");

    Serial.print("[WiFi] Network Name: ");
    Serial.println(AP_SSID);

    Serial.println("[WiFi] Security: OPEN - NO PASSWORD");

    Serial.print("[WiFi] Setup IP: ");
    Serial.println(WiFi.softAPIP());

    setupWiFiPortalRoutes();

    Serial.println();
    Serial.println("====================================");
    Serial.println(" CONNECT TO RJ_Beboso_Setup");
    Serial.println(" OPEN http://192.168.4.1");
    Serial.println("====================================");

    while (true) {
        server.handleClient();
        delay(2);
    }
}

// ============================================================
// WIFI INITIALIZATION
// ============================================================

void initializeWiFi() {
    Serial.println();
    Serial.println("[WiFi] Checking saved credentials...");

    preferences.begin("rj-wifi", true);

    String savedSSID =
        preferences.getString("ssid", "");

    String savedPassword =
        preferences.getString("password", "");

    preferences.end();

    if (savedSSID.length() == 0) {
        Serial.println("[WiFi] No saved credentials.");
        startWiFiPortal();
        return;
    }

    WiFi.mode(WIFI_STA);
    WiFi.setAutoReconnect(true);

    Serial.print("[WiFi] Connecting to: ");
    Serial.println(savedSSID);

    WiFi.begin(
        savedSSID.c_str(),
        savedPassword.c_str()
    );

    unsigned long startTime = millis();

    while (
        WiFi.status() != WL_CONNECTED &&
        millis() - startTime < 20000
    ) {
        delay(500);
        Serial.print(".");
    }

    Serial.println();

    if (WiFi.status() != WL_CONNECTED) {
        Serial.println("[WiFi ERROR] Connection failed.");
        Serial.println("[WiFi] Starting RJ WiFi Manager.");

        startWiFiPortal();
        return;
    }

    Serial.println("[WiFi] Connected successfully!");

    Serial.print("[WiFi] Home WiFi IP: ");
    Serial.println(WiFi.localIP());
}

// ============================================================
// FIREBASE INITIALIZATION
// ============================================================

void initializeFirebase() {
    Serial.println("[Firebase] Initializing...");

    ssl_client.setInsecure();

    initializeApp(
        aClient,
        app,
        getAuth(user_auth)
    );

    app.getApp<RealtimeDatabase>(Database);
    Database.url(DATABASE_URL);

    Serial.println("[Firebase] Initialization started.");
}

// ============================================================
// FIREBASE SENSOR UPLOAD
// ============================================================

bool uploadReading(
    float temperature,
    float humidity
) {
    if (WiFi.status() != WL_CONNECTED) {
        Serial.println("[Firebase] No WiFi connection.");
        return false;
    }

    if (!app.ready()) {
        Serial.println("[Firebase] Authentication not ready.");
        return false;
    }

    time_t now = time(nullptr);

    if (!isValidEpoch(now)) {
        Serial.println("[TIME ERROR] Invalid timestamp.");
        return false;
    }

    String path =
        "/ESP32_Data/" +
        dateFromEpoch(now) +
        "/" +
        timeFromEpoch(now);

    String json =
        "{\"temperature\":" +
        String(temperature, 2) +
        ",\"humidity\":" +
        String(humidity, 2) +
        "}";

    bool success = Database.set<object_t>(
        aClient,
        path,
        object_t(json)
    );

    if (success) {
        Serial.println("[Firebase] Sensor upload successful.");
        Serial.println("[Firebase] Path: " + path);
        return true;
    }

    Serial.printf(
        "[Firebase ERROR] Code: %d | %s\n",
        aClient.lastError().code(),
        aClient.lastError().message().c_str()
    );

    return false;
}

// ============================================================
// DHT11 SENSOR SAMPLING
// ============================================================

void sampleSensor() {
    float temperature = dht.readTemperature();
    float humidity = dht.readHumidity();

    if (
        isnan(temperature) ||
        isnan(humidity)
    ) {
        Serial.println("[DHT11 ERROR] Check sensor wiring.");
        return;
    }

    Serial.println();
    Serial.println("========== SENSOR READING ==========");

    Serial.printf(
        "Temperature: %.1f C\n",
        temperature
    );

    Serial.printf(
        "Humidity: %.1f %%\n",
        humidity
    );

    if (!isValidEpoch(time(nullptr))) {
        Serial.println("[TIME ERROR] Waiting for valid time.");
        return;
    }

    uploadReading(temperature, humidity);

    Serial.println("====================================");
}

// ============================================================
// APPLY MANUAL + PIR LED LOGIC
// ============================================================

void applyLEDStates() {

    // PIR motion forces BOTH LEDs ON.
    // Without motion, each LED follows its own manual setting.

    actualLED1 = motionDetected || manualLED1;
    actualLED2 = motionDetected || manualLED2;

    // Direct LED outputs: HIGH = ON, LOW = OFF

    digitalWrite(
        LED1_PIN,
        actualLED1 ? LED_ON : LED_OFF
    );

    digitalWrite(
        LED2_PIN,
        actualLED2 ? LED_ON : LED_OFF
    );
}

// ============================================================
// UPDATE PIR SENSOR
// ============================================================

void updateMotionSensor() {
    bool newMotionState = (digitalRead(PIR_PIN) == HIGH);

    if (newMotionState != motionDetected) {
        motionDetected = newMotionState;

        Serial.println();

        if (motionDetected) {
            Serial.println("[PIR] MOTION DETECTED!");
            Serial.println("[PIR] Both LEDs forced ON.");
        } else {
            Serial.println("[PIR] NO MOTION.");
            Serial.println("[PIR] Restoring manual LED settings.");
        }

        applyLEDStates();

        statusNeedsPublish = true;
    }
}

// ============================================================
// SET MANUAL LED STATE
// ============================================================

void setManualLED(int ledNumber, bool state) {

    if (ledNumber == 1) {
        manualLED1 = state;

        Serial.printf(
            "[MANUAL] LED 1 setting: %s\n",
            manualLED1 ? "ON" : "OFF"
        );
    }
    else if (ledNumber == 2) {
        manualLED2 = state;

        Serial.printf(
            "[MANUAL] LED 2 setting: %s\n",
            manualLED2 ? "ON" : "OFF"
        );
    }

    applyLEDStates();

    statusNeedsPublish = true;
}

// ============================================================
// FIREBASE STATUS PUBLISH
// ============================================================

bool publishSystemStatus() {
    if (
        !app.ready() ||
        WiFi.status() != WL_CONNECTED
    ) {
        return false;
    }

    bool motionSaved = Database.set<bool>(
        aClient,
        "/Motion_Status/detected",
        motionDetected
    );

    if (!motionSaved) {
        Serial.println("[Firebase] Motion status publish failed.");
        return false;
    }

    bool led1Saved = Database.set<bool>(
        aClient,
        "/LED_Status/LED1",
        actualLED1
    );

    if (!led1Saved) {
        Serial.println("[Firebase] LED1 status publish failed.");
        return false;
    }

    bool led2Saved = Database.set<bool>(
        aClient,
        "/LED_Status/LED2",
        actualLED2
    );

    if (!led2Saved) {
        Serial.println("[Firebase] LED2 status publish failed.");
        return false;
    }

    lastPublishedMotion = motionDetected;
    lastPublishedLED1 = actualLED1;
    lastPublishedLED2 = actualLED2;

    Serial.println("[Firebase] System status updated.");

    Serial.printf(
        "[STATUS] Motion: %s | LED1: %s | LED2: %s\n",
        motionDetected ? "DETECTED" : "CLEAR",
        actualLED1 ? "ON" : "OFF",
        actualLED2 ? "ON" : "OFF"
    );

    return true;
}

// ============================================================
// READ FIREBASE MANUAL LED COMMANDS
// ============================================================

void checkFirebaseLEDCommands() {
    if (
        !app.ready() ||
        WiFi.status() != WL_CONNECTED
    ) {
        return;
    }

    bool led1ReadOK = false;
    bool led2ReadOK = false;

    // READ LED 1 MANUAL COMMAND

    bool led1Command = Database.get<bool>(
        aClient,
        "/LED_Control/LED1"
    );

    if (aClient.lastError().code() == 0) {
        led1ReadOK = true;
    } else {
        Serial.printf(
            "[Firebase] LED1 command read error: %s\n",
            aClient.lastError().message().c_str()
        );
    }

    // READ LED 2 MANUAL COMMAND

    bool led2Command = Database.get<bool>(
        aClient,
        "/LED_Control/LED2"
    );

    if (aClient.lastError().code() == 0) {
        led2ReadOK = true;
    } else {
        Serial.printf(
            "[Firebase] LED2 command read error: %s\n",
            aClient.lastError().message().c_str()
        );
    }

    // APPLY COMMANDS ONLY WHEN BOTH READS SUCCEED

    if (led1ReadOK && led2ReadOK) {

        bool changed =
            !commandsInitialized ||
            manualLED1 != led1Command ||
            manualLED2 != led2Command;

        manualLED1 = led1Command;
        manualLED2 = led2Command;

        commandsInitialized = true;

        if (changed) {
            Serial.println("[Firebase] Manual LED commands received.");

            applyLEDStates();

            statusNeedsPublish = true;
        }
    }

    // PUBLISH ACTUAL LED STATES AND PIR STATUS

    if (statusNeedsPublish) {
        if (publishSystemStatus()) {
            statusNeedsPublish = false;
        }
    }
}

// ============================================================
// MAIN WEBSITE ROUTES
// ============================================================

void setupWebRoutes() {

    server.on("/", HTTP_GET, []() {
        handleFile("/index.html", "text/html");
    });

    server.on("/style.css", HTTP_GET, []() {
        handleFile("/style.css", "text/css");
    });

    server.on("/script.js", HTTP_GET, []() {
        handleFile("/script.js", "application/javascript");
    });

    server.on("/wifi.html", HTTP_GET, []() {
        handleFile("/wifi.html", "text/html");
    });

    // LOCAL LED STATUS ROUTE

    server.on("/relay-status", HTTP_GET, []() {
        String json = "{";

        json += "\"LED1\":";
        json += actualLED1 ? "true" : "false";

        json += ",\"LED2\":";
        json += actualLED2 ? "true" : "false";

        json += ",\"motionDetected\":";
        json += motionDetected ? "true" : "false";

        json += "}";

        server.send(
            200,
            "application/json",
            json
        );
    });

    // LOCAL MANUAL LED CONTROL ROUTE

    server.on("/relay", HTTP_GET, []() {

        if (
            !server.hasArg("relay") ||
            !server.hasArg("state")
        ) {
            server.send(
                400,
                "application/json",
                "{\"success\":false,\"message\":\"Missing parameters\"}"
            );
            return;
        }

        int ledNumber = server.arg("relay").toInt();

        String state = server.arg("state");
        state.toLowerCase();

        if (
            ledNumber != 1 &&
            ledNumber != 2
        ) {
            server.send(
                400,
                "application/json",
                "{\"success\":false,\"message\":\"Invalid LED\"}"
            );
            return;
        }

        if (
            state != "on" &&
            state != "off"
        ) {
            server.send(
                400,
                "application/json",
                "{\"success\":false,\"message\":\"Invalid state\"}"
            );
            return;
        }

        bool turnOn = (state == "on");

        setManualLED(ledNumber, turnOn);

        String json = "{\"success\":true,";
        json += "\"led\":";
        json += String(ledNumber);
        json += ",\"manualState\":\"";
        json += state;
        json += "\"}";

        server.send(
            200,
            "application/json",
            json
        );
    });

    server.onNotFound([]() {
        server.send(
            404,
            "text/plain",
            "404 - Page not found"
        );
    });

    server.begin();

    Serial.println("[WEB SERVER] RJ Dashboard Started.");
}

// ============================================================
// SETUP
// ============================================================

void setup() {
    Serial.begin(115200);
    delay(1000);

    Serial.println();
    Serial.println("====================================");
    Serial.println("          RJ ACTIVITY 7");
    Serial.println(" ESP32 + DHT11 + PIR + FIREBASE");
    Serial.println("       DUAL LED CONTROL");
    Serial.println("       NO SD CARD - LITTLEFS");
    Serial.println("====================================");

    // LED INITIALIZATION

    pinMode(LED1_PIN, OUTPUT);
    pinMode(LED2_PIN, OUTPUT);

    manualLED1 = false;
    manualLED2 = false;

    actualLED1 = false;
    actualLED2 = false;

    digitalWrite(LED1_PIN, LED_OFF);
    digitalWrite(LED2_PIN, LED_OFF);

    Serial.println("[LED] GPIO 25 and GPIO 26 initialized OFF.");

    // PIR INITIALIZATION

    pinMode(PIR_PIN, INPUT);

    motionDetected = (digitalRead(PIR_PIN) == HIGH);

    Serial.println("[PIR] GPIO 27 initialized.");

    // APPLY INITIAL PIR STATE

    applyLEDStates();

    // DHT11 INITIALIZATION

    dht.begin();

    Serial.println("[DHT11] GPIO 4 initialized.");

    // LITTLEFS

    initializeLittleFS();

    // WIFI

    initializeWiFi();

    // PHILIPPINES TIME

    initializeTime();

    // FIREBASE

    initializeFirebase();

    // WEB SERVER

    setupWebRoutes();

    Serial.println();
    Serial.println("====================================");
    Serial.println("[SYSTEM] RJ ACTIVITY 7 READY");

    Serial.print("[WEBSITE] http://");
    Serial.println(WiFi.localIP());

    Serial.println("[DHT11] GPIO 4");
    Serial.println("[PIR] GPIO 27");
    Serial.println("[LED 1] GPIO 25");
    Serial.println("[LED 2] GPIO 26");

    Serial.println("[FIREBASE] Monitoring enabled.");
    Serial.println("[PIR] Automatic LED override enabled.");

    Serial.println("====================================");
}

// ============================================================
// MAIN LOOP
// ============================================================

void loop() {

    // FIREBASE BACKGROUND PROCESSING

    app.loop();

    // HANDLE WEBSITE REQUESTS

    server.handleClient();

    // READ PIR SENSOR CONTINUOUSLY

    updateMotionSensor();

    // WIFI RECONNECTION

    if (WiFi.status() != WL_CONNECTED) {
        static unsigned long lastReconnectMs = 0;

        if (millis() - lastReconnectMs >= 10000) {
            lastReconnectMs = millis();

            Serial.println("[WiFi] Reconnecting...");
            WiFi.reconnect();
        }
    }

    // FIREBASE MANUAL LED COMMAND CHECK

    if (
        WiFi.status() == WL_CONNECTED &&
        app.ready() &&
        millis() - lastCommandCheckMs >= COMMAND_CHECK_INTERVAL_MS
    ) {
        lastCommandCheckMs = millis();

        checkFirebaseLEDCommands();
    }

    // DHT11 SENSOR SAMPLE

    if (
        millis() - lastSampleMs >= SAMPLE_INTERVAL_MS
    ) {
        lastSampleMs = millis();

        if (WiFi.status() == WL_CONNECTED) {
            sampleSensor();
        } else {
            Serial.println("[WiFi] Offline. Sensor upload skipped.");
        }
    }

    delay(2);
}