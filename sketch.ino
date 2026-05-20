#include <WiFi.h>
#include <WebServer.h>
#include <HTTPClient.h>
#include <PubSubClient.h>

const char* ssid = "Wokwi-GUEST";
const char* password = "";

const char* mqtt_server = "broker.hivemq.com";
const char* topic_vibration = "moo/esp32/vibration";
const char* topic_status    = "moo/esp32/status";

WiFiClient espClient;
PubSubClient mqttClient(espClient);

#define POT_PIN    34
#define LED_GREEN  26
#define LED_YELLOW 27
#define LED_RED    14
#define RELAY_PIN  32

#define WARN_THRESHOLD   2457
#define ALERT_THRESHOLD  3276

int  vibValue        = 0;
float vibPercent     = 0.0;
bool motorOn         = true;
bool alertTriggered  = false;

const int SAMPLE_SIZE = 10;
int  samples[SAMPLE_SIZE];
int  sampleIndex = 0;
long sampleSum   = 0;

unsigned long lastPrint  = 0;
unsigned long lastBlink  = 0;
bool blinkState          = false;
const int PRINT_INTERVAL = 500;
const int BLINK_INTERVAL = 300;

WebServer server(80);

void setLEDs(bool green, bool yellow, bool red) {
  digitalWrite(LED_GREEN,  green  ? HIGH : LOW);
  digitalWrite(LED_YELLOW, yellow ? HIGH : LOW);
  digitalWrite(LED_RED,    red    ? HIGH : LOW);
}

void setRelay(bool motorOn) {
  digitalWrite(RELAY_PIN, motorOn ? LOW : HIGH);
}

void handleRoot() {
  String statusText = alertTriggered ? "ALERT! Motor STOPPED" : (vibValue >= WARN_THRESHOLD ? "WARNING" : "NORMAL");
  String color = alertTriggered ? "red" : (vibValue >= WARN_THRESHOLD ? "orange" : "green");

  String html = "<html><head><meta charset='UTF-8'>";
  html += "<meta http-equiv='refresh' content='2'>";
  html += "<style>body { font-family: Arial; text-align: center; margin-top: 50px; }";
  html += "h1 { color: #333; } .status { font-size: 24px; font-weight: bold; color: " + color + "; }";
  html += ".value { font-size: 40px; color: #0066cc; }</style></head><body>";
  html += "<h1>Vibration Monitor Dashboard</h1>";
  html += "<p class='status'>Status: " + statusText + "</p>";
  html += "<p class='value'>Vibration: " + (alertTriggered ? "STOPPED" : String(vibPercent, 1) + " %") + "</p>";
  html += "</body></html>";
  
  server.send(200, "text/html", html);
}

void reconnectMQTT() {
  while (!mqttClient.connected()) {
    Serial.print("Attempting MQTT connection...");
    String clientId = "ESP32Client-Moo-";
    clientId += String(random(0xffff), HEX);
    
    if (mqttClient.connect(clientId.c_str())) {
      Serial.println("connected");
    } else {
      Serial.print("failed, rc=");
      Serial.print(mqttClient.state());
      Serial.println(" try again in 5 seconds");
      delay(5000);
    }
  }
}

void setup() {
  Serial.begin(115200);
  analogReadResolution(12);
  analogSetPinAttenuation(POT_PIN, ADC_11db);

  pinMode(LED_GREEN,  OUTPUT);
  pinMode(LED_YELLOW, OUTPUT);
  pinMode(LED_RED,    OUTPUT);
  pinMode(RELAY_PIN,  OUTPUT);

  for (int i = 0; i < SAMPLE_SIZE; i++) samples[i] = 0;
  setRelay(true);

  WiFi.begin(ssid, password);
  while (WiFi.status() != WL_CONNECTED) {
    delay(500);
    Serial.print(".");
  }
  Serial.println("\nWiFi Connected");

  server.on("/", handleRoot);
  server.begin();

  mqttClient.setServer(mqtt_server, 1883);

  setLEDs(true, true, true);  delay(300);
  setLEDs(false, false, false); delay(200);
  setLEDs(true, false, false);
}

void loop() {
  server.handleClient();

  if (!mqttClient.connected()) {
    reconnectMQTT();
  }
  mqttClient.loop();

  unsigned long now = millis();

  // --- ถ้าเครื่องยังทำงานปกติ (ยังไม่เจอ ALERT) ---
  if (!alertTriggered) {
    
    int raw = analogRead(POT_PIN);
    sampleSum -= samples[sampleIndex];
    samples[sampleIndex] = raw;
    sampleSum += raw;
    sampleIndex = (sampleIndex + 1) % SAMPLE_SIZE;

    vibValue   = sampleSum / SAMPLE_SIZE;
    vibPercent = (vibValue / 4095.0) * 100.0;

    if (now - lastPrint >= PRINT_INTERVAL) {
      char percentStr[8];
      dtostrf(vibPercent, 4, 1, percentStr);
      mqttClient.publish(topic_vibration, percentStr);
    }

    if (vibValue >= ALERT_THRESHOLD) {
      // --- จังหวะที่พุ่งชน ALERT ครั้งแรก ---
      alertTriggered = true;  
      motorOn        = false;
      setLEDs(false, false, true);
      setRelay(false);        
      
      // 1. ส่งค่าจริงๆ ที่สูงเกิน 80% ไปให้ Node-RED บันทึกก่อน!
      char percentStr[8];
      dtostrf(vibPercent, 4, 1, percentStr);
      mqttClient.publish(topic_vibration, percentStr);
      
      // 2. ส่งข้อความแจ้งเตือนสถานะ
      mqttClient.publish(topic_status, "ALERT! Motor STOPPED");

      // 3. หน่วงเวลาไว้ 0.2 วินาที เพื่อให้มั่นใจว่า Node-RED เซฟค่าด้านบนเสร็จแล้ว
      delay(200);
      
      // 4. ค่อยส่งค่า 0.0 เพื่อดึงเข็มไมล์ที่หน้าเว็บให้ตกมาเป็นศูนย์
      mqttClient.publish(topic_vibration, "0.0"); 
      
    } else if (vibValue >= WARN_THRESHOLD) {
      setLEDs(false, true, false);
      setRelay(true);
      if (now - lastPrint >= PRINT_INTERVAL) {
        mqttClient.publish(topic_status, "WARNING");
        lastPrint = now;
      }
    } else {
      setLEDs(true, false, false);
      setRelay(true);
      if (now - lastPrint >= PRINT_INTERVAL) {
        mqttClient.publish(topic_status, "NORMAL");
        lastPrint = now;
      }
    }

  } 
  // --- ถ้าเครื่องเข้าสถานะ ALERT (พัง/โดนตัดไฟ) ไปแล้ว ---
  else {
    if (now - lastBlink >= BLINK_INTERVAL) {
      blinkState = !blinkState;
      digitalWrite(LED_RED, blinkState ? HIGH : LOW);
      lastBlink = now;
    }
  }
  
  delay(50);
}