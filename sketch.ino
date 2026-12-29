#define BLYNK_TEMPLATE_ID "TMPL3kD_pwV3W"
#define BLYNK_TEMPLATE_NAME "EV BATTERY"
#define BLYNK_AUTH_TOKEN "YOUR_BLYNK_AUTH_TOKEN"
#define BLYNK_PRINT Serial
#include <Arduino.h>
#include <WiFi.h>
#include <BlynkSimpleEsp32.h>
#include <LiquidCrystal_I2C.h>
#include <math.h>

// ==================================================
// MODULAR BATTERY MANAGEMENT ENGINE
// =====================================================

#define CELL_COUNT 4
#define PHYSICAL_SENSOR_COUNT 4

#define RELAY_PIN 26
#define LED_PIN 15
#define QSIZE 10
// Relay anti-chatter control
const unsigned long RELAY_DEBOUNCE_MS = 500;

bool relayState = true;
bool requestedRelayState = true;

unsigned long relayChangeStart = 0;

#if CELL_COUNT < 1 || CELL_COUNT > 16
#error "CELL_COUNT must be between 1 and 16"
#endif

// Four existing Wokwi potentiometers
const int cellPins[PHYSICAL_SENSOR_COUNT] = {
  34, 35, 32, 33
};

float voltage[CELL_COUNT] = {0};
float previousVoltage[CELL_COUNT] = {0};

float highestVoltage = 0;
float lowestVoltage = 0;
float imbalance = 0;
float adaptiveThreshold = 0;
float stateOfCharge = 20.0;
float dischargeRate = 1.5;
float imbalanceTrend = 0;

int strongestCell = 0;
int weakestCell = 0;
// Reusable Battery Analysis Structure

struct BatteryAnalysis {

  int cellCount;

  int strongestCell;
  int weakestCell;

  float highestVoltage;
  float lowestVoltage;

  float imbalance;
  float adaptiveThreshold;
  float imbalanceTrend;
};

BatteryAnalysis batteryData;

float previousImbalance = 0.0;
bool hasPreviousImbalance = false;

unsigned long lastSample = 0;
unsigned long startupTime = 0;
const unsigned long SAMPLE_INTERVAL = 1000;

// =====================================================
// PROTECTION AND STATE MACHINE
// =====================================================

enum SystemState {
  NORMAL,
  DEGRADED,
  FAILSAFE,
  SHUTDOWN
};
enum FaultType {
  NO_FAULT,
  HIGH_IMBALANCE,
  SENSOR_FROZEN,
  VOLTAGE_JUMP,
  OUT_OF_RANGE,
  RELAY_MISMATCH,
  ADC_FAILURE,
  COMMUNICATION_FAILURE
};

SystemState systemState = NORMAL;
SystemState candidateState = NORMAL;

FaultType currentFault = NO_FAULT;
FaultType pendingFault = NO_FAULT;

unsigned long debounceStart = 0;
unsigned long stateCandidateStart = 0;
unsigned long recoveryStart = 0;
unsigned long faultClearStart = 0;

const unsigned long DEBOUNCE_MS = 1000;
const unsigned long RECOVERY_MS = 5000;
const unsigned long CLEAR_VERIFY_MS = 3000;

const float WARNING_IMBALANCE = 0.05;
const float CRITICAL_IMBALANCE = 0.15;
const float HYSTERESIS_FACTOR = 0.80;

int faultCount = 0;
int faultID = 0;
bool faultActive = false;
bool simulateADCFault = false;
bool simulateRelayMismatch = false;
bool simulateFrozenADC = false;
bool simulateShutdown = false;
bool imbalanceFaultLatched = false;

const float MIN_CELL_VOLTAGE = 3.00;
const float MAX_CELL_VOLTAGE = 4.20;
const float MAX_VOLTAGE_JUMP = 0.30;
const float ADC_NOISE_TOLERANCE = 0.02;

// Sensor history for frozen and jump detection
int previousADC[PHYSICAL_SENSOR_COUNT] = {0};
int currentADC[PHYSICAL_SENSOR_COUNT] = {0};
unsigned long lastSensorChange[PHYSICAL_SENSOR_COUNT] = {0};
#define ADC_SAMPLE_COUNT 3

int adcSamples[PHYSICAL_SENSOR_COUNT][ADC_SAMPLE_COUNT] = {0};
int adcSampleIndex = 0;

const unsigned long FROZEN_TIME = 10000;
const int ADC_CHANGE_LIMIT = 5;

// =====================================================
// FLICKER-FREE LCD
// =====================================================

LiquidCrystal_I2C lcd(0x27, 16, 2);

char oldLine1[17] = "";
char oldLine2[17] = "";

int lcdPage = 0;
unsigned long lastLCDPage = 0;
const unsigned long LCD_PAGE_INTERVAL = 3000;
bool faultScreenLatched = false;

// =====================================================
// EVENT-DRIVEN TELEMETRY AND OFFLINE QUEUE
// =====================================================

char ssid[] = "Wokwi-GUEST";
char pass[] = "";
struct TelemetryEvent {
  unsigned long timestamp;
  float cellVoltage[CELL_COUNT];
  float imbalance;
  float riskScore;
  int state;
  int fault;
  int faultID;
  int faultCount;
  int strongestCell;
int weakestCell;
};

TelemetryEvent eventQueue[QSIZE];

int front = 0;
int rear = 0;
int queueCount = 0;

unsigned long lastWiFiAttempt = 0;
unsigned long lastBlynkAttempt = 0;
unsigned long lastQueueSend = 0;

const unsigned long RECONNECT_INTERVAL = 5000;
const unsigned long QUEUE_SEND_INTERVAL = 500;

bool wifiWasConnected = false;
bool blynkWasConnected = false;
bool simulateNetworkFailure = false;

// =====================================================
// ANALYTICS
// =====================================================

float riskScore = 0;
unsigned long systemStartTime = 0;

float lastSentVoltage[CELL_COUNT] = {0};
float lastSentImbalance = -1;
int lastSentState = -1;

// =====================================================
// HELPER FUNCTIONS
// =====================================================

const char* stateName(SystemState s) {
  switch (s) {
    case NORMAL:   return "NORMAL";
    case DEGRADED: return "DEGRADED";
    case FAILSAFE: return "FAILSAFE";
    case SHUTDOWN: return "SHUTDOWN";
    default:       return "UNKNOWN";
  }
}
// =====================================================
// LED STATUS INDICATION
// =====================================================

void updateLED() {
  unsigned long now = millis();

  switch (systemState) {

    case NORMAL:
      digitalWrite(LED_PIN, LOW);
      break;

    case DEGRADED:
      digitalWrite(LED_PIN,
        (now / 1000) % 2 ? HIGH : LOW);
      break;

    case FAILSAFE:
      digitalWrite(LED_PIN,
        (now / 250) % 2 ? HIGH : LOW);
      break;

    case SHUTDOWN:
      digitalWrite(LED_PIN, HIGH);
      break;
  }
}
const char* faultName(FaultType f) {
  switch (f) {
    case HIGH_IMBALANCE:
      return "HIGH_IMBALANCE";

    case SENSOR_FROZEN:
      return "SENSOR_FROZEN";

    case VOLTAGE_JUMP:
      return "VOLTAGE_JUMP";

    case OUT_OF_RANGE:
      return "OUT_OF_RANGE";

    case RELAY_MISMATCH:
      return "RELAY_MISMATCH";

    case ADC_FAILURE:
      return "ADC_FAILURE";

    case COMMUNICATION_FAILURE:
      return "COMMUNICATION_FAILURE";

    default:
      return "NONE";
  }
}
float calculateAdaptiveThreshold() {

  float threshold =
      0.04 +
      (100.0 - stateOfCharge) * 0.0005 +
      dischargeRate * 0.005;

  return constrain(threshold, 0.04, 0.12);
}
// =====================================================
// BATTERY ANALYSIS
// =====================================================

void analyzeBattery() {
  unsigned long startTime = micros();
  highestVoltage = voltage[0];
  lowestVoltage = voltage[0];

  strongestCell = 0;
  weakestCell = 0;

  for (int i = 1; i < CELL_COUNT; i++) {
    if (voltage[i] > highestVoltage) {
      highestVoltage = voltage[i];
      strongestCell = i;
    }

    if (voltage[i] < lowestVoltage) {
      lowestVoltage = voltage[i];
      weakestCell = i;
    }
  }

  imbalance = highestVoltage - lowestVoltage;

  adaptiveThreshold = calculateAdaptiveThreshold();

  if (!hasPreviousImbalance) {

  imbalanceTrend = 0.0;
  hasPreviousImbalance = true;

}
else {

  imbalanceTrend = imbalance - previousImbalance;

}
previousImbalance = imbalance;

// Store results in reusable BatteryAnalysis structure
batteryData.cellCount = CELL_COUNT;
batteryData.strongestCell = strongestCell;
batteryData.weakestCell = weakestCell;
batteryData.highestVoltage = highestVoltage;
batteryData.lowestVoltage = lowestVoltage;
batteryData.imbalance = imbalance;
batteryData.adaptiveThreshold = adaptiveThreshold;
batteryData.imbalanceTrend = imbalanceTrend;
Serial.println("=== BATTERY ANALYSIS STRUCTURE ===");
Serial.print("Cell Count: ");
Serial.println(batteryData.cellCount);

Serial.print("Strongest Cell: ");
Serial.println(batteryData.strongestCell + 1);

Serial.print("Weakest Cell: ");
Serial.println(batteryData.weakestCell + 1);

Serial.print("Voltage Imbalance: ");
Serial.println(batteryData.imbalance, 3);
unsigned long endTime = micros();

Serial.print("Analysis Execution Time: ");
Serial.print(endTime - startTime);
Serial.println(" microseconds");
}
void readBatterySensors() {

  // Read the four actual Wokwi potentiometers
  for (int i = 0; i < PHYSICAL_SENSOR_COUNT; i++) {

    int adc = analogRead(cellPins[i]);
    static int frozenADCValue = -1;

if (simulateFrozenADC && i == 0) {
  if (frozenADCValue == -1) {
    frozenADCValue = adc;
  }
  adc = frozenADCValue;
}

if (!simulateFrozenADC) {
  frozenADCValue = -1;
}

    currentADC[i] = adc;
    // Update moving average buffer
adcSamples[i][adcSampleIndex] = adc;

// Calculate average ADC value
long adcSum = 0;

for (int j = 0; j < ADC_SAMPLE_COUNT; j++) {
  adcSum += adcSamples[i][j];
}

int filteredADC = adcSum / ADC_SAMPLE_COUNT;

// Convert filtered ADC value into voltage
voltage[i] = 3.0 + (filteredADC * 1.2 / 4095.0);

    if (abs(adc - previousADC[i]) > ADC_CHANGE_LIMIT) {
      lastSensorChange[i] = millis();
    }
  }
  // Move to next ADC sample position
adcSampleIndex =
    (adcSampleIndex + 1) % ADC_SAMPLE_COUNT;

// Generate software test values for additional cells
for (int i = PHYSICAL_SENSOR_COUNT; i < CELL_COUNT; i++) {

  voltage[i] = 3.0 + (i * 0.01);
}
// Analyse all configured battery cells
  analyzeBattery();
}
// =====================================================
// SENSOR FAULT DETECTION
// =====================================================

FaultType detectSensorFault() {
  unsigned long now = millis();

  // Startup grace period
 // Relay mismatch detection
bool relayChangePending =
    (requestedRelayState != relayState);

int expectedRelay =
    relayState ? HIGH : LOW;

if (!relayChangePending &&
    (simulateRelayMismatch ||
     digitalRead(RELAY_PIN) != expectedRelay)) {
  return RELAY_MISMATCH;
} 
// ADC failure detection
  if (simulateADCFault) {
    return ADC_FAILURE;
  }
  if (simulateFrozenADC) {
  return SENSOR_FROZEN;
}
for (int i = 0; i < PHYSICAL_SENSOR_COUNT; i++) {
    if (currentADC[i] < 0 || currentADC[i] > 4095) {
      return ADC_FAILURE;
    }
  }
 
  // Out-of-range voltage
  for (int i = 0; i < CELL_COUNT; i++) {
    if (voltage[i] < MIN_CELL_VOLTAGE ||
        voltage[i] > MAX_CELL_VOLTAGE) {
      return OUT_OF_RANGE;
    }
  }

  // Unrealistic voltage jump detection
  for (int i = 0; i < CELL_COUNT; i++) {
    float voltageChange =
        fabs(voltage[i] - previousVoltage[i]);

    if (voltageChange > MAX_VOLTAGE_JUMP &&
        voltageChange > ADC_NOISE_TOLERANCE) {
      return VOLTAGE_JUMP;
    }
  }
// Adaptive threshold with hysteresis
  if (!imbalanceFaultLatched &&
      imbalance >= adaptiveThreshold) {
    imbalanceFaultLatched = true;
  }

  if (imbalanceFaultLatched &&
      imbalance <= adaptiveThreshold * HYSTERESIS_FACTOR) {
    imbalanceFaultLatched = false;
  }

  if (imbalanceFaultLatched) {
    return HIGH_IMBALANCE;
  }
if (now - startupTime >= 15000) {

    // Communication failure detection
    if (WiFi.status() != WL_CONNECTED ||
        !Blynk.connected()) {
      return COMMUNICATION_FAILURE;
    }
  }
  return NO_FAULT;
}

FaultType debounceFault(FaultType detected) {
  if (detected == NO_FAULT) {
    pendingFault = NO_FAULT;
    debounceStart = 0;
    return NO_FAULT;
  }

  if (pendingFault != detected) {
    pendingFault = detected;
    debounceStart = millis();
    return NO_FAULT;
  }

  if (millis() - debounceStart >= DEBOUNCE_MS) {
    return detected;
  }

  return NO_FAULT;
}

// =====================================================
// STRUCTURED STATE TRANSITIONS
// =====================================================
void changeSystemState(SystemState newState) {
  if (systemState == newState) return;

  SystemState oldState = systemState;
  systemState = newState;

  Serial.println();
  Serial.println("========== STATE TRANSITION ==========");
  Serial.print("TIMESTAMP: ");
  Serial.println(millis());

  Serial.print("PREVIOUS STATE: ");
  Serial.println(stateName(oldState));

  Serial.print("NEW STATE: ");
  Serial.println(stateName(newState));

  Serial.print("FAULT ID: ");
  Serial.println(faultID);

  Serial.print("FAULT SOURCE: ");
  Serial.println(faultName(currentFault));

  Serial.println("======================================");

  // Request relay state change (non-blocking)
  bool newRelayRequest =
      (newState == NORMAL || newState == DEGRADED);

  if (newRelayRequest != requestedRelayState) {
    requestedRelayState = newRelayRequest;
    relayChangeStart = millis();
  }

  enqueueTelemetryEvent();
}
void updateRelayControl() {

  // Safety priority: turn relay OFF immediately
  if (!requestedRelayState && relayState) {

    relayState = false;
    digitalWrite(RELAY_PIN, LOW);

    Serial.println("RELAY STATE CHANGED: OFF");
    return;
  }

  // Debounce only when turning relay ON
  if (requestedRelayState && !relayState &&
      millis() - relayChangeStart >= RELAY_DEBOUNCE_MS) {

    relayState = true;
    digitalWrite(RELAY_PIN, HIGH);

    Serial.println("RELAY STATE CHANGED: ON");
  }
}

SystemState calculateRequestedState(FaultType fault) {
  if (simulateShutdown) {
  return SHUTDOWN;
}
// Shutdown if any cell voltage is unsafe
  for (int i = 0; i < CELL_COUNT; i++) {
    if (voltage[i] < MIN_CELL_VOLTAGE ||
        voltage[i] > MAX_CELL_VOLTAGE) {
      return SHUTDOWN;
    }
  }

  if (fault == OUT_OF_RANGE) {
    return SHUTDOWN;
  }
  // Critical battery imbalance protection
if (imbalance >= CRITICAL_IMBALANCE) {
  return SHUTDOWN;
}
  if (fault == SENSOR_FROZEN ||
    fault == VOLTAGE_JUMP ||
    fault == RELAY_MISMATCH ||
    fault == ADC_FAILURE) {
  return FAILSAFE;
}

if (fault == COMMUNICATION_FAILURE) {
  return DEGRADED;
}

  if (fault == HIGH_IMBALANCE) {
  return FAILSAFE;
}
 // Hysteresis for DEGRADED state
if (systemState == DEGRADED) {

  if (imbalance >=
      WARNING_IMBALANCE * HYSTERESIS_FACTOR) {
    return DEGRADED;
  }

} else {

  if (imbalance >= WARNING_IMBALANCE) {
    return DEGRADED;
  }
}

return NORMAL; 
}
void updateStateMachine(){
  FaultType detected = detectSensorFault();
  if (detected != NO_FAULT) {
  Serial.print("FAULT DETECTED: ");
  Serial.println(faultName(detected));
}

  // Debounce sensor faults before acting
  FaultType confirmed = debounceFault(detected);

  if (confirmed != NO_FAULT) {
    if (!faultActive || currentFault != confirmed) {
      faultCount++;
      faultID++;
    }

    currentFault = confirmed;
    faultActive = true;
    faultClearStart = 0;
  }

  if (detected == NO_FAULT && faultActive) {
    if (faultClearStart == 0) {
      faultClearStart = millis();
    }

    if (millis() - faultClearStart >= CLEAR_VERIFY_MS) {
      faultActive = false;
      currentFault = NO_FAULT;
      recoveryStart = millis();
      faultClearStart = 0;

      Serial.println("FAULT CLEARED - VERIFYING RECOVERY");
    }
  }

  SystemState requested = calculateRequestedState(
    faultActive ? currentFault : NO_FAULT
  );

  // State change debounce
  if (requested != candidateState) {
    candidateState = requested;
    stateCandidateStart = millis();
  }

  if (requested != systemState &&
      millis() - stateCandidateStart >= DEBOUNCE_MS) {

    // Recovery verification before leaving FAILSAFE
if (systemState == FAILSAFE &&
    requested != FAILSAFE) {
  if (millis() - recoveryStart < RECOVERY_MS) {
    return;
  }
}
 if (systemState == SHUTDOWN &&
        requested != SHUTDOWN) {
      if (millis() - recoveryStart < RECOVERY_MS) {
        return;
      }
    }

    changeSystemState(requested);
  }
}

// =====================================================
// LCD ONLY UPDATES CHANGED CHARACTERS
// =====================================================

void updateLCDLine(int row, const char* message) {
  char newLine[17];

  snprintf(newLine, sizeof(newLine), "%-16.16s", message);

  char* oldLine = (row == 0) ? oldLine1 : oldLine2;

  for (int i = 0; i < 16; i++) {
    if (newLine[i] != oldLine[i]) {
      lcd.setCursor(i, row);
      lcd.print(newLine[i]);
      oldLine[i] = newLine[i];
    }
  }
}                                                                                                           

void updateLCD() {
  unsigned long now = millis();

  // Critical fault screen overrides normal pages
  if (systemState == FAILSAFE ||
    systemState == SHUTDOWN) {
  faultScreenLatched = true;
}

if (faultScreenLatched) {
  updateLCDLine(0, "!! BATTERY FAULT");
  updateLCDLine(1, stateName(systemState));
  return;
}

  if (now - lastLCDPage >= LCD_PAGE_INTERVAL) {
    lastLCDPage = now;
    lcdPage = (lcdPage + 1) % 3;
  }

  char line1[17];
  char line2[17];

  if (lcdPage == 0) {
    snprintf(line1, sizeof(line1), "C1:%.2f C2:%.2f",
             voltage[0], voltage[1]);
    snprintf(line2, sizeof(line2), "C3:%.2f C4:%.2f",
             voltage[2], voltage[3]);
  }
  else if (lcdPage == 1) {
    snprintf(line1, sizeof(line1), "SYSTEM: %s",
             stateName(systemState));
    snprintf(line2, sizeof(line2), "RELAY: %s",
             digitalRead(RELAY_PIN) ? "ON" : "OFF");
  }
  else {
    snprintf(line1, sizeof(line1), "SOC: %.0f%%",
             stateOfCharge);
    snprintf(line2, sizeof(line2), "IMBAL: %.3fV",
             imbalance);
  }

  updateLCDLine(0, line1);
  updateLCDLine(1, line2);
}
void checkFaultAcknowledgement() {
  if (Serial.available() > 0) {
    char command = Serial.read();
    if (command == 'R' || command == 'r') {
  simulateRelayMismatch = !simulateRelayMismatch;

  if (simulateRelayMismatch) {
    Serial.println("SIMULATED RELAY MISMATCH: ON");
  } else {
    Serial.println("SIMULATED RELAY MISMATCH: OFF");
  }
}

    if ((command == 'C' || command == 'c') &&
        !faultActive &&
        systemState != FAILSAFE &&
        systemState != SHUTDOWN) {

      faultScreenLatched = false;

      oldLine1[0] = '\0';
      oldLine2[0] = '\0';

      Serial.println("FAULT SCREEN ACKNOWLEDGED");
    }
  }
}

// =====================================================
// OFFLINE EVENT QUEUE
// =====================================================

void enqueueTelemetryEvent() {
  if (queueCount >= QSIZE) {
    Serial.println("WARNING: TELEMETRY QUEUE FULL");
    return;
  }

  TelemetryEvent e;
e.timestamp = millis();
e.imbalance = imbalance;
e.riskScore = riskScore;
e.state = systemState;
e.fault = currentFault;
e.faultID = faultID;
e.faultCount = faultCount;
e.strongestCell = strongestCell + 1;
e.weakestCell = weakestCell + 1;
  for (int i = 0; i < CELL_COUNT; i++) {
    e.cellVoltage[i] = voltage[i];
  }

  eventQueue[rear] = e;
  rear = (rear + 1) % QSIZE;
  queueCount++;

  Serial.print("TELEMETRY EVENT QUEUED. DEPTH: ");
  Serial.println(queueCount);
}

void sendTelemetryEvent(const TelemetryEvent &e) {
  Serial.print("SENDING EVENT TIMESTAMP: ");
Serial.println(e.timestamp);
  for (int i = 0; i < CELL_COUNT; i++) {
    Blynk.virtualWrite(i, e.cellVoltage[i]);
  }

  Blynk.virtualWrite(V4, e.imbalance);
  Blynk.virtualWrite(V5, e.state);
  Blynk.virtualWrite(V6,
    (e.state == NORMAL || e.state == DEGRADED) ? 1 : 0);
  Blynk.virtualWrite(V7, e.riskScore);
Blynk.virtualWrite(V8, e.faultCount);
  Blynk.virtualWrite(V9, WiFi.RSSI());
  Blynk.virtualWrite(V10, queueCount);
  Blynk.virtualWrite(V11, stateName((SystemState)e.state));
  Blynk.virtualWrite(V12, faultName((FaultType)e.fault));
  Blynk.virtualWrite(V13, e.strongestCell);
Blynk.virtualWrite(V14, e.weakestCell);
}

void processTelemetry() {
  if (!Blynk.connected() || simulateNetworkFailure) return;
if (queueCount > 0 &&
      millis() - lastQueueSend >= QUEUE_SEND_INTERVAL) {
    lastQueueSend = millis();

    sendTelemetryEvent(eventQueue[front]);

    front = (front + 1) % QSIZE;
    queueCount--;

    Serial.print("QUEUED EVENT SENT. REMAINING: ");
    Serial.println(queueCount);
  }
}
void updateNetworkSimulation() {
  static unsigned long startTime = 0;
  static bool initialized = false;
  static bool previousState = false;

  unsigned long now = millis();

  if (!initialized) {
    startTime = now;
    initialized = true;
  }

  unsigned long elapsed = now - startTime;

  simulateNetworkFailure =
    (elapsed >= 10000 && elapsed < 20000);

  if (simulateNetworkFailure != previousState) {
    Serial.println(
      simulateNetworkFailure
      ? "SIMULATED NETWORK OUTAGE"
      : "SIMULATED NETWORK RESTORED"
    );

    previousState = simulateNetworkFailure;
  }
}

void manageConnections() {
  unsigned long now = millis();

  // WIFI CONNECTION
  if (WiFi.status() != WL_CONNECTED) {

    if (wifiWasConnected) {
      wifiWasConnected = false;
      blynkWasConnected = false;
      Serial.println("WIFI: DISCONNECTED");
    }

    if (now - lastWiFiAttempt >= RECONNECT_INTERVAL) {
      lastWiFiAttempt = now;

      Serial.println("WIFI: RECONNECTING...");
      WiFi.begin(ssid, pass, 6);
    }

    return;
  }

  // WIFI CONNECTED
  if (!wifiWasConnected) {
    wifiWasConnected = true;

    Serial.println("WIFI: CONNECTED");
    Serial.print("RSSI: ");
    Serial.println(WiFi.RSSI());
  }

  // BLYNK CONNECTION
  if (!Blynk.connected()) {

    blynkWasConnected = false;

    if (now - lastBlynkAttempt >= RECONNECT_INTERVAL) {
      lastBlynkAttempt = now;

      Serial.println("BLYNK: CONNECTING...");

      bool connected = Blynk.connect(0);

      Serial.print("BLYNK CONNECTION RESULT: ");
      Serial.println(connected ? "SUCCESS" : "FAILED");
    }
  }
  else {

    if (!blynkWasConnected) {
      blynkWasConnected = true;
      Serial.println("BLYNK: CONNECTED");
    }
  }
}
// =====================================================
// RISK SCORE AND ANALYTICS
// =====================================================

void calculateRisk() {
  float imbalanceRisk = (imbalance / 0.15) * 40.0;
  float faultRisk = faultCount * 5.0;
  float socRisk = (100.0 - stateOfCharge) * 0.2;

  float trendRisk = 0;

  if (imbalanceTrend > 0) {
    trendRisk = (imbalanceTrend / 0.05) * 10.0;
  }

  riskScore = constrain(
    imbalanceRisk + faultRisk + socRisk + trendRisk,
    0, 100
  );
}
void displayAnalytics() {
  static unsigned long lastAnalytics = 0;

  if (millis() - lastAnalytics < 10000) return;
  lastAnalytics = millis();

  Serial.println();
  Serial.println("========== BMS ANALYTICS ==========");

  Serial.print("BATTERY HEALTH: ");
  Serial.println(riskScore < 30 ? "GOOD" :
                 riskScore < 60 ? "MODERATE" : "POOR");

  Serial.print("RISK SCORE: ");
  Serial.print(riskScore, 1);
  Serial.println("/100");

  Serial.print("TOTAL FAULTS: ");
  Serial.println(faultCount);

  Serial.print("UPTIME: ");
  Serial.print((millis() - systemStartTime) / 1000);
  Serial.println(" SEC");

  Serial.print("CURRENT STATE: ");
  Serial.println(stateName(systemState));

   Serial.print("RECOMMENDATION: ");

  if (systemState == SHUTDOWN) {
    Serial.println("SYSTEM SHUTDOWN - INSPECTION REQUIRED");
  }
  else if (systemState == FAILSAFE) {
    Serial.println("FAILSAFE ACTIVE - CHECK FAULT");
  }
  else if (systemState == DEGRADED) {
    Serial.println("DEGRADED - MONITOR SYSTEM");
  }
  else if (riskScore >= 60) {
    Serial.println("Inspect battery immediately");
  }
  else if (riskScore >= 30) {
    Serial.println("Monitor cell imbalance");
  }
  else {
    Serial.println("Continue regular monitoring");
  }
  Serial.println("===================================");
}

// =====================================================
// EVENT-DRIVEN CHANGE DETECTION
// =====================================================

void checkMeaningfulChanges() {
  bool changed = false;

  for (int i = 0; i < CELL_COUNT; i++) {
    if (fabs(voltage[i] - lastSentVoltage[i]) >= 0.02) {
      changed = true;
    }
  }

  if (lastSentImbalance < 0 ||
      fabs(imbalance - lastSentImbalance) >= 0.01) {
    changed = true;
  }

  if (lastSentState != systemState) {
    changed = true;
  }

  if (changed) {
    if (queueCount >= QSIZE) {
      Serial.println("QUEUE FULL: CHANGE NOT YET STORED");
      return;
    }

    enqueueTelemetryEvent();

    for (int i = 0; i < CELL_COUNT; i++) {
      lastSentVoltage[i] = voltage[i];
    }

    lastSentImbalance = imbalance;
    lastSentState = systemState;
  }
}

// =====================================================
// SETUP
// =====================================================

void setup() {
  Serial.begin(115200);
  pinMode(RELAY_PIN, OUTPUT);
  digitalWrite(RELAY_PIN, HIGH);
  pinMode(LED_PIN, OUTPUT);
digitalWrite(LED_PIN, LOW);
 for (int i = 0; i < PHYSICAL_SENSOR_COUNT; i++) {
    pinMode(cellPins[i], INPUT);
    previousADC[i] = analogRead(cellPins[i]);

// Initialize all filter samples with the first ADC reading
for (int j = 0; j < ADC_SAMPLE_COUNT; j++) {
  adcSamples[i][j] = previousADC[i];
}

previousVoltage[i] =
  3.0 + previousADC[i] * 1.2 / 4095.0;

lastSensorChange[i] = millis();
  }
  // Initialize additional software-simulated cells
for (int i = PHYSICAL_SENSOR_COUNT; i < CELL_COUNT; i++) {
  voltage[i] = 3.0 + (i * 0.01);
  previousVoltage[i] = voltage[i];
}

  lcd.init();
  lcd.backlight();
  strcpy(oldLine1, "EV BATTERY BMS");
strcpy(oldLine2, "SYSTEM READY");
  lcd.setCursor(0, 0);
  lcd.print("EV BATTERY BMS");
  lcd.setCursor(0, 1);
  lcd.print("SYSTEM READY");

  systemStartTime = millis();
  startupTime = millis();

  WiFi.mode(WIFI_STA);
  WiFi.begin(ssid, pass,6);

Blynk.config(BLYNK_AUTH_TOKEN);
  Serial.print("BLYNK SERVER: ");
Serial.println(Blynk.connected() ? "CONNECTED" : "NOT CONNECTED");

Serial.println("BLYNK CONFIGURED");
  Serial.println();
  Serial.println("EV BATTERY MANAGEMENT SYSTEM");
  Serial.println("BMS ENGINE STARTED");
  Serial.println("PROTECTION SYSTEM STARTED");
  Serial.println("LCD ENGINE STARTED");
  Serial.println("TELEMETRY ENGINE STARTED");
}

// =====================================================
// MAIN LOOP - NO delay()
// =====================================================

void loop() {
  unsigned long now = millis();
  updateNetworkSimulation();
  manageConnections();
  

  if (now - lastSample >= SAMPLE_INTERVAL) {
    lastSample = now;
// Update operating parameters
stateOfCharge = 70.0;
dischargeRate = 1.5;

// Read physical and simulated cell values
readBatterySensors();
    // Protection and state machine
updateStateMachine();
    // Save voltage history for all configured cells
for (int i = 0; i < CELL_COUNT; i++) {
  previousVoltage[i] = voltage[i];
}

// Save ADC history only for physical sensors
for (int i = 0; i < PHYSICAL_SENSOR_COUNT; i++) {
  previousADC[i] = currentADC[i];
}
Serial.print("TREND VALUE BEFORE RISK: ");
Serial.println(imbalanceTrend, 4);
    calculateRisk();
    checkMeaningfulChanges();

    Serial.println();
    Serial.println("========== BATTERY STATUS ==========");

    for (int i = 0; i < CELL_COUNT; i++) {
      Serial.print("CELL ");
      Serial.print(i + 1);
      Serial.print(": ");
      Serial.print(voltage[i], 2);
      Serial.println(" V");
    }

    Serial.print("STRONGEST CELL: ");
    Serial.println(strongestCell + 1);

    Serial.print("WEAKEST CELL: ");
    Serial.println(weakestCell + 1);

    Serial.print("IMBALANCE: ");
    Serial.print(imbalance, 3);
    Serial.println(" V");

    Serial.print("ADAPTIVE THRESHOLD: ");
    Serial.println(adaptiveThreshold, 3);

    Serial.print("IMBALANCE TREND: ");
    Serial.println(imbalanceTrend > 0.0001 ? "INCREASING" :
                   imbalanceTrend < -0.0001 ? "DECREASING" :
                   "STABLE");

    Serial.print("SOC: ");
    Serial.print(stateOfCharge, 1);
    Serial.println("%");
    Serial.print("SYSTEM STATE: ");
    Serial.println(stateName(systemState));

    Serial.print("RELAY: ");
    Serial.println(digitalRead(RELAY_PIN) ? "ON" : "OFF");

    Serial.println("====================================");
  }
  updateRelayControl();
  updateLED();
  checkFaultAcknowledgement();
  updateLCD();
  processTelemetry();
  displayAnalytics();
  
  Blynk.run();
}
