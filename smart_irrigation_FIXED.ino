0/*
 * SMART IRRIGATION SYSTEM - ESP32 with 2.8" TFT Touch Display
 * Features: WiFiManager, Blynk IoT, FreeRTOS, Touch UI
 * Hardware: ESP32, ILI9341 TFT Display, Moisture Sensors, Motor
 * 
 * FIXED VERSION - Resolves watchdog timer resets
 */

// ============= BLYNK CONFIGURATION =============
#define BLYNK_TEMPLATE_ID "TMPL3TGbYUuB_"
#define BLYNK_TEMPLATE_NAME "Greenflow"
#define BLYNK_AUTH_TOKEN "MZMk9fctr6qqefwUWMHHvFgx7PWWlvET"
#define BLYNK_PRINT Serial

// ============= LIBRARY INCLUDES =============
#include <WiFi.h>
#include <WiFiManager.h>
#include <BlynkSimpleEsp32.h>
#include <TFT_eSPI.h>
#include <Preferences.h>
#include <time.h>
#include "esp_task_wdt.h"

// ============= HARDWARE PIN DEFINITIONS =============
// Moisture Sensors (ADC)
#define MOISTURE_1 32        // ADC1_CH4
#define MOISTURE_2 33        // ADC1_CH5
#define MOISTURE_3 34        // ADC1_CH6
#define MOISTURE_4 35        // ADC1_CH7

// Motor and Control
#define MOTOR_PIN 25         // Motor pump relay

// Physical Buttons
#define BTN_MODE 15          // Mode switch button
#define BTN_MOTOR 2          // Motor ON/OFF button (manual mode)
#define BTN_WIFI_RESET 4     // WiFi reset button (long press)

// ============= BLYNK VIRTUAL PINS =============
#define VP_MODE V0
#define VP_SENSOR_COUNT V1
#define VP_MOISTURE_1 V2
#define VP_MOISTURE_2 V3
#define VP_MOISTURE_3 V4
#define VP_MOISTURE_4 V5
#define VP_MOTOR V6
#define VP_THRESHOLD_ON V11
#define VP_THRESHOLD_OFF V12
#define VP_SCHEDULE_START V13
#define VP_SCHEDULE_STOP V14
#define VP_MOTOR_LED V18

// ============= SYSTEM CONSTANTS =============
#define SCREEN_WIDTH 320
#define SCREEN_HEIGHT 240
#define WIFI_RESET_HOLD_TIME 3000
#define WDT_TIMEOUT 10  // Watchdog timeout in seconds

// ============= COLOR DEFINITIONS =============
#define COLOR_BG 0x0014
#define COLOR_CARD 0x1895
#define COLOR_HEADER 0x5E3F
#define COLOR_TEXT 0xFFFF
#define COLOR_GREEN 0x07E0
#define COLOR_RED 0xF800
#define COLOR_YELLOW 0xFFE0
#define COLOR_BORDER 0x4A69

// ============= ENUMERATIONS =============
enum Mode { MANUAL, AUTOMATIC, SCHEDULE };

// ============= GLOBAL OBJECTS =============
TFT_eSPI tft = TFT_eSPI();
Preferences preferences;

// ============= GLOBAL VARIABLES =============
Mode currentMode = AUTOMATIC;
int sensorCount = 4;
bool motorState = false;
int moistureValues[4] = {0, 0, 0, 0};
int thresholdOn = 30;
int thresholdOff = 70;
unsigned long scheduleStart = 0;
unsigned long scheduleStop = 0;
bool wifiConnected = false;
bool systemReady = false;

// Button State
unsigned long btnModePress = 0;
unsigned long btnMotorPress = 0;
unsigned long btnWifiPress = 0;
bool lastBtnMode = HIGH;
bool lastBtnMotor = HIGH;
bool lastBtnWifi = HIGH;

// WiFi Signal
int8_t wifiSignal = 0;

// FreeRTOS Handles
SemaphoreHandle_t spiMutex;
SemaphoreHandle_t dataMutex;
TaskHandle_t displayTaskHandle = NULL;
TaskHandle_t sensorTaskHandle = NULL;
TaskHandle_t networkTaskHandle = NULL;
TaskHandle_t controlTaskHandle = NULL;

// ============= TOUCH BUTTON CLASS =============
class TouchButton {
public:
    int x, y, w, h;
    String label;
    bool state;
    uint16_t colorOn, colorOff;
    
    TouchButton(int _x, int _y, int _w, int _h, String _label, 
                uint16_t _colorOn = COLOR_GREEN, uint16_t _colorOff = COLOR_RED) {
        x = _x; y = _y; w = _w; h = _h;
        label = _label;
        state = false;
        colorOn = _colorOn;
        colorOff = _colorOff;
    }
    
    bool contains(int tx, int ty) {
        return (tx >= x && tx <= x + w && ty >= y && ty <= y + h);
    }
    
    void draw(TFT_eSPI &display) {
        uint16_t color = state ? colorOn : colorOff;
        display.fillRoundRect(x, y, w, h, 8, color);
        display.drawRoundRect(x, y, w, h, 8, COLOR_BORDER);
        
        display.setTextColor(COLOR_TEXT);
        display.setTextSize(2);
        display.setTextDatum(MC_DATUM);
        display.drawString(label, x + w/2, y + h/2);
    }
};

TouchButton btnManualMotor(20, 180, 130, 50, "Motor", COLOR_GREEN, COLOR_RED);

// ============= FORWARD DECLARATIONS =============
void displayTask(void *parameter);
void sensorTask(void *parameter);
void networkTask(void *parameter);
void controlTask(void *parameter);
void drawUI();
void drawHeader();
void drawMoistureCards();
void drawModeInfo();
void drawWiFiIcon(int x, int y, int strength);
void drawBlynkIcon(int x, int y, bool connected);
void handleTouch();
void handleButtons();
void handleAutomaticMode();
void handleScheduleMode();
void readMoistureSensors();
void updateMotorOutput();
void sendToBlynk();
void loadSettings();
void saveSettings();
void setupWiFi();
void initDisplay();

// ============= SETUP =============
void setup() {
    Serial.begin(115200);
    delay(1000);  // Give serial time to initialize
    Serial.println("\n\n=== Smart Irrigation System Starting ===");
    
    // Disable watchdog during setup
    disableCore0WDT();
    disableCore1WDT();
    
    // Initialize pins
    pinMode(MOTOR_PIN, OUTPUT);
    digitalWrite(MOTOR_PIN, LOW);
    
    pinMode(BTN_MODE, INPUT_PULLUP);
    pinMode(BTN_MOTOR, INPUT_PULLUP);
    pinMode(BTN_WIFI_RESET, INPUT_PULLUP);
    
    // Create mutexes BEFORE using them
    spiMutex = xSemaphoreCreateMutex();
    dataMutex = xSemaphoreCreateMutex();
    
    if(spiMutex == NULL || dataMutex == NULL) {
        Serial.println("ERROR: Failed to create mutex!");
        while(1) delay(1000);
    }
    
    Serial.println("Mutexes created");
    
    // Initialize display
    initDisplay();
    
    // Load settings
    loadSettings();
    Serial.println("Settings loaded");
    
    // Setup WiFi (non-blocking)
    setupWiFi();
    
    // Configure time
    configTime(19800, 0, "pool.ntp.org");
    
    // Mark system as ready
    systemReady = true;
    Serial.println("System ready, creating tasks...");
    
    // Small delay before creating tasks
    delay(500);
    
    // Create FreeRTOS tasks
    BaseType_t result;
    
    result = xTaskCreatePinnedToCore(
        displayTask,
        "Display",
        8192,              // Increased stack
        NULL,
        1,                 // Lower priority
        &displayTaskHandle,
        1                  // Core 1
    );
    if(result != pdPASS) Serial.println("Failed to create Display task");
    
    result = xTaskCreatePinnedToCore(
        sensorTask,
        "Sensor",
        4096,
        NULL,
        1,
        &sensorTaskHandle,
        0
    );
    if(result != pdPASS) Serial.println("Failed to create Sensor task");
    
    result = xTaskCreatePinnedToCore(
        networkTask,
        "Network",
        8192,              // Increased stack
        NULL,
        1,
        &networkTaskHandle,
        0
    );
    if(result != pdPASS) Serial.println("Failed to create Network task");
    
    result = xTaskCreatePinnedToCore(
        controlTask,
        "Control",
        4096,
        NULL,
        2,                 // Medium priority
        &controlTaskHandle,
        0
    );
    if(result != pdPASS) Serial.println("Failed to create Control task");
    
    // Re-enable watchdog with longer timeout
    esp_task_wdt_init(WDT_TIMEOUT, true);
    
    Serial.println("=== All Tasks Created ===");
}

// ============= MAIN LOOP =============
void loop() {
    // Feed the watchdog
    vTaskDelay(pdMS_TO_TICKS(1000));
}

// ============= DISPLAY INITIALIZATION =============
void initDisplay() {
    Serial.println("Initializing display...");
    
    tft.init();
    tft.setRotation(3);  // Landscape
    tft.fillScreen(COLOR_BG);
    
    // Show splash screen
    tft.setTextColor(COLOR_TEXT);
    tft.setTextSize(3);
    tft.setTextDatum(MC_DATUM);
    tft.drawString("SMART", SCREEN_WIDTH/2, SCREEN_HEIGHT/2 - 30);
    tft.drawString("IRRIGATION", SCREEN_WIDTH/2, SCREEN_HEIGHT/2 + 10);
    tft.setTextSize(2);
    tft.drawString("Initializing...", SCREEN_WIDTH/2, SCREEN_HEIGHT/2 + 50);
    
    delay(1000);
    Serial.println("Display initialized");
}

// ============= FREERTOS TASKS =============

void displayTask(void *parameter) {
    Serial.println("Display task started");
    
    // Add this task to watchdog
    esp_task_wdt_add(NULL);
    
    TickType_t xLastWakeTime = xTaskGetTickCount();
    const TickType_t xFrequency = pdMS_TO_TICKS(200);  // 5 FPS to reduce load
    
    // Wait for system to be ready
    while(!systemReady) {
        vTaskDelay(pdMS_TO_TICKS(100));
    }
    
    while(1) {
        // Reset watchdog
        esp_task_wdt_reset();
        
        if(xSemaphoreTake(spiMutex, pdMS_TO_TICKS(100)) == pdTRUE) {
            drawUI();
            handleTouch();
            xSemaphoreGive(spiMutex);
        }
        
        vTaskDelayUntil(&xLastWakeTime, xFrequency);
    }
}

void sensorTask(void *parameter) {
    Serial.println("Sensor task started");
    
    // Add this task to watchdog
    esp_task_wdt_add(NULL);
    
    TickType_t xLastWakeTime = xTaskGetTickCount();
    const TickType_t xFrequency = pdMS_TO_TICKS(2000);
    
    while(!systemReady) {
        vTaskDelay(pdMS_TO_TICKS(100));
    }
    
    while(1) {
        esp_task_wdt_reset();
        readMoistureSensors();
        vTaskDelayUntil(&xLastWakeTime, xFrequency);
    }
}

void networkTask(void *parameter) {
    Serial.println("Network task started");
    
    // Add this task to watchdog
    esp_task_wdt_add(NULL);
    
    TickType_t xLastWakeTime = xTaskGetTickCount();
    const TickType_t xFrequency = pdMS_TO_TICKS(100);
    unsigned long lastSend = 0;
    
    while(!systemReady) {
        vTaskDelay(pdMS_TO_TICKS(100));
    }
    
    while(1) {
        esp_task_wdt_reset();
        
        // Handle Blynk
        if(wifiConnected && Blynk.connected()) {
            Blynk.run();
        } else {
            if(WiFi.status() == WL_CONNECTED && !wifiConnected) {
                wifiConnected = true;
                Blynk.config(BLYNK_AUTH_TOKEN);
                Blynk.connect();
            } else if(WiFi.status() != WL_CONNECTED) {
                wifiConnected = false;
            }
        }
        
        // Update WiFi signal
        if(WiFi.status() == WL_CONNECTED) {
            wifiSignal = WiFi.RSSI();
        }
        
        // Send data periodically
        if(millis() - lastSend > 2000) {
            sendToBlynk();
            lastSend = millis();
        }
        
        vTaskDelayUntil(&xLastWakeTime, xFrequency);
    }
}

void controlTask(void *parameter) {
    Serial.println("Control task started");
    
    // Add this task to watchdog
    esp_task_wdt_add(NULL);
    
    TickType_t xLastWakeTime = xTaskGetTickCount();
    const TickType_t xFrequency = pdMS_TO_TICKS(100);
    
    while(!systemReady) {
        vTaskDelay(pdMS_TO_TICKS(100));
    }
    
    while(1) {
        esp_task_wdt_reset();
        
        handleButtons();
        
        switch(currentMode) {
            case AUTOMATIC:
                handleAutomaticMode();
                break;
            case SCHEDULE:
                handleScheduleMode();
                break;
            case MANUAL:
                break;
        }
        
        updateMotorOutput();
        vTaskDelayUntil(&xLastWakeTime, xFrequency);
    }
}

// ============= UI DRAWING FUNCTIONS =============

void drawUI() {
    static unsigned long lastFullDraw = 0;
    static bool needsRedraw = true;
    
    // Full redraw every 5 seconds or when needed
    if(millis() - lastFullDraw > 5000 || needsRedraw) {
        tft.fillScreen(COLOR_BG);
        needsRedraw = false;
        lastFullDraw = millis();
    }
    
    drawHeader();
    drawMoistureCards();
    drawModeInfo();
    
    if(currentMode == MANUAL) {
        btnManualMotor.state = motorState;
        btnManualMotor.draw(tft);
    }
}

void drawHeader() {
    tft.fillRect(0, 0, SCREEN_WIDTH, 30, COLOR_HEADER);
    
    tft.setTextColor(COLOR_TEXT);
    tft.setTextSize(2);
    tft.setTextDatum(TL_DATUM);
    tft.drawString("SMART IRRIGATION", 10, 7);
    
    int strength = 0;
    if(wifiSignal > -50) strength = 3;
    else if(wifiSignal > -60) strength = 2;
    else if(wifiSignal > -70) strength = 1;
    drawWiFiIcon(250, 5, strength);
    
    drawBlynkIcon(280, 5, wifiConnected && Blynk.connected());
}

void drawMoistureCards() {
    int cardWidth = 70;
    int cardHeight = 60;
    int startX = 10;
    int startY = 40;
    int spacing = 5;
    
    tft.setTextDatum(MC_DATUM);
    
    for(int i = 0; i < sensorCount; i++) {
        int x = startX + (i % 4) * (cardWidth + spacing);
        int y = startY;
        
        tft.fillRoundRect(x, y, cardWidth, cardHeight, 5, COLOR_CARD);
        tft.drawRoundRect(x, y, cardWidth, cardHeight, 5, COLOR_BORDER);
        
        tft.setTextColor(COLOR_TEXT);
        tft.setTextSize(1);
        tft.drawString("Soil " + String(i+1), x + cardWidth/2, y + 12);
        
        tft.setTextSize(2);
        uint16_t valueColor = COLOR_GREEN;
        if(moistureValues[i] < 30) valueColor = COLOR_RED;
        else if(moistureValues[i] < 50) valueColor = COLOR_YELLOW;
        
        tft.setTextColor(valueColor);
        tft.drawString(String(moistureValues[i]) + "%", x + cardWidth/2, y + 35);
        
        tft.setTextSize(1);
        tft.setTextColor(0x8410);
        tft.drawString("Moisture", x + cardWidth/2, y + 52);
    }
}

void drawModeInfo() {
    int y = 110;
    
    tft.fillRoundRect(10, y, 140, 60, 5, COLOR_CARD);
    tft.drawRoundRect(10, y, 140, 60, 5, COLOR_BORDER);
    
    tft.setTextColor(COLOR_TEXT);
    tft.setTextSize(1);
    tft.setTextDatum(TL_DATUM);
    tft.drawString("Mode", 20, y + 10);
    
    tft.setTextSize(2);
    String modeText = "";
    if(currentMode == MANUAL) modeText = "MANUAL";
    else if(currentMode == AUTOMATIC) modeText = "AUTO";
    else modeText = "SCHEDULE";
    
    tft.setTextDatum(MC_DATUM);
    tft.drawString(modeText, 80, y + 40);
    
    tft.fillRoundRect(160, y, 150, 60, 5, COLOR_CARD);
    tft.drawRoundRect(160, y, 150, 60, 5, COLOR_BORDER);
    
    tft.setTextSize(1);
    tft.setTextDatum(TL_DATUM);
    tft.drawString("Motor Status", 170, y + 10);
    
    tft.setTextSize(2);
    tft.setTextDatum(MC_DATUM);
    if(motorState) {
        tft.setTextColor(COLOR_GREEN);
        tft.drawString("ON", 235, y + 40);
    } else {
        tft.setTextColor(COLOR_RED);
        tft.drawString("OFF", 235, y + 40);
    }
}

void drawWiFiIcon(int x, int y, int strength) {
    uint16_t color = (strength > 0) ? COLOR_GREEN : COLOR_RED;
    if(strength >= 1) tft.fillRect(x, y + 15, 3, 3, color);
    if(strength >= 2) tft.fillRect(x + 5, y + 12, 3, 6, color);
    if(strength >= 3) tft.fillRect(x + 10, y + 8, 3, 10, color);
}

void drawBlynk Icon(int x, int y, bool connected) {
    uint16_t color = connected ? COLOR_GREEN : COLOR_RED;
    tft.fillCircle(x + 5, y + 8, 5, color);
    tft.fillCircle(x + 12, y + 8, 5, color);
    tft.fillRect(x + 3, y + 8, 12, 8, color);
}

// ============= TOUCH HANDLING =============

void handleTouch() {
    uint16_t x, y;
    static unsigned long lastTouch = 0;
    
    if(tft.getTouch(&x, &y) && millis() - lastTouch > 200) {
        lastTouch = millis();
        
        if(currentMode == MANUAL && btnManualMotor.contains(x, y)) {
            if(xSemaphoreTake(dataMutex, pdMS_TO_TICKS(50)) == pdTRUE) {
                motorState = !motorState;
                xSemaphoreGive(dataMutex);
                
                if(wifiConnected) {
                    Blynk.virtualWrite(VP_MOTOR, motorState);
                }
                Serial.printf("Touch: Motor %s\n", motorState ? "ON" : "OFF");
            }
        }
    }
}

// ============= BUTTON HANDLING =============

void handleButtons() {
    bool btnMode = digitalRead(BTN_MODE);
    if(btnMode == LOW && lastBtnMode == HIGH) {
        btnModePress = millis();
    }
    if(btnMode == HIGH && lastBtnMode == LOW) {
        if(millis() - btnModePress < 1000) {
            if(xSemaphoreTake(dataMutex, pdMS_TO_TICKS(50)) == pdTRUE) {
                currentMode = (Mode)((currentMode + 1) % 3);
                xSemaphoreGive(dataMutex);
                
                saveSettings();
                if(wifiConnected) {
                    Blynk.virtualWrite(VP_MODE, currentMode);
                }
                Serial.printf("Mode: %d\n", currentMode);
            }
        }
    }
    lastBtnMode = btnMode;
    
    bool btnMotor = digitalRead(BTN_MOTOR);
    if(btnMotor == LOW && lastBtnMotor == HIGH) {
        btnMotorPress = millis();
    }
    if(btnMotor == HIGH && lastBtnMotor == LOW) {
        if(currentMode == MANUAL && millis() - btnMotorPress < 1000) {
            if(xSemaphoreTake(dataMutex, pdMS_TO_TICKS(50)) == pdTRUE) {
                motorState = !motorState;
                xSemaphoreGive(dataMutex);
                
                if(wifiConnected) {
                    Blynk.virtualWrite(VP_MOTOR, motorState);
                }
                Serial.printf("Button: Motor %s\n", motorState ? "ON" : "OFF");
            }
        }
    }
    lastBtnMotor = btnMotor;
    
    bool btnWifi = digitalRead(BTN_WIFI_RESET);
    if(btnWifi == LOW && lastBtnWifi == HIGH) {
        btnWifiPress = millis();
    }
    if(btnWifi == LOW && millis() - btnWifiPress > WIFI_RESET_HOLD_TIME) {
        Serial.println("WiFi Reset!");
        WiFi.disconnect(true, true);
        delay(1000);
        ESP.restart();
    }
    lastBtnWifi = btnWifi;
}

// ============= CONTROL LOGIC =============

void readMoistureSensors() {
    int pins[] = {MOISTURE_1, MOISTURE_2, MOISTURE_3, MOISTURE_4};
    
    if(xSemaphoreTake(dataMutex, pdMS_TO_TICKS(100)) == pdTRUE) {
        for(int i = 0; i < sensorCount; i++) {
            long sum = 0;
            for(int j = 0; j < 10; j++) {
                sum += analogRead(pins[i]);
                vTaskDelay(pdMS_TO_TICKS(5));
            }
            int rawValue = sum / 10;
            
            int dryValue = 4095;
            int wetValue = 1500;
            
            moistureValues[i] = map(rawValue, dryValue, wetValue, 0, 100);
            moistureValues[i] = constrain(moistureValues[i], 0, 100);
        }
        xSemaphoreGive(dataMutex);
    }
}

void handleAutomaticMode() {
    static unsigned long lastCheck = 0;
    if(millis() - lastCheck < 3000) return;
    lastCheck = millis();
    
    if(xSemaphoreTake(dataMutex, pdMS_TO_TICKS(50)) == pdTRUE) {
        bool anyNeedsWater = false;
        bool allSaturated = true;
        
        for(int i = 0; i < sensorCount; i++) {
            if(moistureValues[i] < thresholdOn) anyNeedsWater = true;
            if(moistureValues[i] < thresholdOff) allSaturated = false;
        }
        
        if(anyNeedsWater) motorState = true;
        else if(allSaturated) motorState = false;
        
        xSemaphoreGive(dataMutex);
    }
}

void handleScheduleMode() {
    static unsigned long lastCheck = 0;
    if(millis() - lastCheck < 1000) return;
    lastCheck = millis();
    
    if(scheduleStart == 0 && scheduleStop == 0) return;
    
    time_t now = time(nullptr);
    struct tm* timeinfo = localtime(&now);
    unsigned long currentSeconds = timeinfo->tm_hour * 3600 + 
                                   timeinfo->tm_min * 60 + 
                                   timeinfo->tm_sec;
    
    bool shouldRun = false;
    if(scheduleStart < scheduleStop) {
        shouldRun = (currentSeconds >= scheduleStart && currentSeconds < scheduleStop);
    } else {
        shouldRun = (currentSeconds >= scheduleStart || currentSeconds < scheduleStop);
    }
    
    if(xSemaphoreTake(dataMutex, pdMS_TO_TICKS(50)) == pdTRUE) {
        motorState = shouldRun;
        xSemaphoreGive(dataMutex);
    }
}

void updateMotorOutput() {
    digitalWrite(MOTOR_PIN, motorState ? HIGH : LOW);
}

// ============= BLYNK FUNCTIONS =============

void sendToBlynk() {
    if(!wifiConnected || !Blynk.connected()) return;
    
    if(xSemaphoreTake(dataMutex, pdMS_TO_TICKS(50)) == pdTRUE) {
        for(int i = 0; i < sensorCount; i++) {
            Blynk.virtualWrite(VP_MOISTURE_1 + i, moistureValues[i]);
        }
        Blynk.virtualWrite(VP_MOTOR_LED, motorState ? 255 : 0);
        xSemaphoreGive(dataMutex);
    }
}

BLYNK_WRITE(VP_MODE) {
    if(xSemaphoreTake(dataMutex, pdMS_TO_TICKS(50)) == pdTRUE) {
        currentMode = (Mode)param.asInt();
        xSemaphoreGive(dataMutex);
        saveSettings();
    }
}

BLYNK_WRITE(VP_SENSOR_COUNT) {
    if(xSemaphoreTake(dataMutex, pdMS_TO_TICKS(50)) == pdTRUE) {
        sensorCount = constrain(param.asInt(), 1, 4);
        xSemaphoreGive(dataMutex);
        saveSettings();
    }
}

BLYNK_WRITE(VP_MOTOR) {
    if(currentMode == MANUAL) {
        if(xSemaphoreTake(dataMutex, pdMS_TO_TICKS(50)) == pdTRUE) {
            motorState = param.asInt();
            xSemaphoreGive(dataMutex);
        }
    }
}

BLYNK_WRITE(VP_THRESHOLD_ON) {
    if(xSemaphoreTake(dataMutex, pdMS_TO_TICKS(50)) == pdTRUE) {
        thresholdOn = param.asInt();
        xSemaphoreGive(dataMutex);
        saveSettings();
    }
}

BLYNK_WRITE(VP_THRESHOLD_OFF) {
    if(xSemaphoreTake(dataMutex, pdMS_TO_TICKS(50)) == pdTRUE) {
        thresholdOff = param.asInt();
        xSemaphoreGive(dataMutex);
        saveSettings();
    }
}

BLYNK_WRITE(VP_SCHEDULE_START) {
    TimeInputParam t(param);
    if(t.hasStartTime()) {
        if(xSemaphoreTake(dataMutex, pdMS_TO_TICKS(50)) == pdTRUE) {
            scheduleStart = t.getStartHour() * 3600 + t.getStartMinute() * 60;
            xSemaphoreGive(dataMutex);
            saveSettings();
        }
    }
}

BLYNK_WRITE(VP_SCHEDULE_STOP) {
    TimeInputParam t(param);
    if(t.hasStartTime()) {
        if(xSemaphoreTake(dataMutex, pdMS_TO_TICKS(50)) == pdTRUE) {
            scheduleStop = t.getStartHour() * 3600 + t.getStartMinute() * 60;
            xSemaphoreGive(dataMutex);
            saveSettings();
        }
    }
}

BLYNK_CONNECTED() {
    Blynk.syncAll();
    Serial.println("Blynk connected!");
}

// ============= SETTINGS FUNCTIONS =============

void loadSettings() {
    preferences.begin("irrigation", false);
    currentMode = (Mode)preferences.getInt("mode", AUTOMATIC);
    sensorCount = preferences.getInt("sensors", 4);
    thresholdOn = preferences.getInt("thrOn", 30);
    thresholdOff = preferences.getInt("thrOff", 70);
    scheduleStart = preferences.getULong("schedStart", 0);
    scheduleStop = preferences.getULong("schedStop", 0);
    preferences.end();
}

void saveSettings() {
    preferences.begin("irrigation", false);
    preferences.putInt("mode", currentMode);
    preferences.putInt("sensors", sensorCount);
    preferences.putInt("thrOn", thresholdOn);
    preferences.putInt("thrOff", thresholdOff);
    preferences.putULong("schedStart", scheduleStart);
    preferences.putULong("schedStop", scheduleStop);
    preferences.end();
}

void setupWiFi() {
    Serial.println("Setting up WiFi...");
    
    tft.fillScreen(COLOR_BG);
    tft.setTextColor(COLOR_TEXT);
    tft.setTextSize(2);
    tft.setTextDatum(MC_DATUM);
    tft.drawString("WiFi Setup", SCREEN_WIDTH/2, SCREEN_HEIGHT/2 - 20);
    tft.setTextSize(1);
    tft.drawString("Connect to:", SCREEN_WIDTH/2, SCREEN_HEIGHT/2 + 10);
    tft.drawString("SmartIrrigation_AP", SCREEN_WIDTH/2, SCREEN_HEIGHT/2 + 30);
    
    WiFi.mode(WIFI_STA);
    
    // Try to connect with saved credentials
    WiFi.begin();
    
    int attempts = 0;
    while(WiFi.status() != WL_CONNECTED && attempts < 20) {
        delay(500);
        Serial.print(".");
        attempts++;
    }
    
    if(WiFi.status() == WL_CONNECTED) {
        wifiConnected = true;
        Serial.println("\nWiFi Connected!");
        Serial.print("IP: ");
        Serial.println(WiFi.localIP());
        
        tft.fillScreen(COLOR_BG);
        tft.setTextSize(2);
        tft.drawString("WiFi Connected!", SCREEN_WIDTH/2, SCREEN_HEIGHT/2);
        delay(1500);
        
        // Initialize Blynk
        Blynk.config(BLYNK_AUTH_TOKEN);
        Blynk.connect();
    } else {
        Serial.println("\nNo saved WiFi, starting AP...");
        wifiConnected = false;
        // WiFiManager will be handled later or manually
    }
}
