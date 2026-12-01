#include <Arduino.h>
#include <PubSubClient.h>
#include <WiFi.h>
#include <WiFiClientSecure.h>
#include <time.h>

#include "secrets.h"

constexpr uint16_t MQTT_PORT = 8883;
constexpr char MQTT_TOPIC[] = "smartshelf/telemetry";
constexpr unsigned long RETRY_MS = 10000;
constexpr unsigned long PUBLISH_INTERVAL_MS = 30000;
constexpr time_t EARLIEST_VALID_TIME = 1704067200; // 2024-01-01 UTC

WiFiClientSecure tls;
PubSubClient mqtt(tls);
bool wifiWasConnected = false;
bool clockStarted = false;
bool clockReady = false;
unsigned long lastConnectionAttempt = 0;
unsigned long lastPublish = 0;
unsigned long lastWaitingLog = 0;

void publishHeartbeat() {
  lastPublish = millis();
  const char payload[] = "{\"status\":\"online\"}";
  if (mqtt.publish(MQTT_TOPIC, payload)) {
    Serial.printf("Sent to %s: %s\n", MQTT_TOPIC, payload);
  } else {
    Serial.println("MQTT publish failed");
  }
}

void setup() {
  Serial.begin(115200);
  WiFi.mode(WIFI_STA);
  WiFi.setAutoReconnect(true);
  WiFi.begin(WIFI_SSID, WIFI_PASSWORD);
  Serial.println("Connecting to Wi-Fi");

  tls.setCACert(AWS_ROOT_CA);
  tls.setCertificate(AWS_DEVICE_CERT);
  tls.setPrivateKey(AWS_DEVICE_PRIVATE_KEY);
  tls.setHandshakeTimeout(10);
  mqtt.setServer(AWS_IOT_ENDPOINT, MQTT_PORT);
  mqtt.setSocketTimeout(5);
}

void loop() {
  const unsigned long now = millis();
  if (WiFi.status() != WL_CONNECTED) {
    if (wifiWasConnected) {
      tls.stop();
      wifiWasConnected = false;
    }
    if (now - lastWaitingLog >= RETRY_MS) {
      Serial.println("Waiting for Wi-Fi. Check the 2.4 GHz network and credentials.");
      lastWaitingLog = now;
    }
    delay(100);
    return;
  }

  if (!wifiWasConnected) {
    wifiWasConnected = true;
    lastConnectionAttempt = now - RETRY_MS;
    Serial.print("Wi-Fi connected, IP: ");
    Serial.println(WiFi.localIP());
  }
  if (!clockStarted) {
    configTime(0, 0, "pool.ntp.org", "time.nist.gov");
    Serial.println("Waiting for the clock to sync before starting TLS");
    clockStarted = true;
    lastWaitingLog = now;
  }
  if (!clockReady) {
    clockReady = time(nullptr) >= EARLIEST_VALID_TIME;
    if (!clockReady) {
      if (now - lastWaitingLog >= RETRY_MS) {
        Serial.println("Still waiting for time sync. Check that the network allows NTP.");
        lastWaitingLog = now;
      }
      delay(100);
      return;
    }
  }

  if (!mqtt.connected()) {
    if (now - lastConnectionAttempt >= RETRY_MS) {
      Serial.println("Connecting to AWS IoT Core");
      if (mqtt.connect(AWS_THING_NAME)) {
        Serial.println("MQTT connected");
        publishHeartbeat();
      } else {
        Serial.printf("MQTT connect failed (state %d)\n", mqtt.state());
      }
      lastConnectionAttempt = millis();
    }
  } else if (mqtt.loop() && now - lastPublish >= PUBLISH_INTERVAL_MS) {
    publishHeartbeat();
  }
  delay(10);
}
