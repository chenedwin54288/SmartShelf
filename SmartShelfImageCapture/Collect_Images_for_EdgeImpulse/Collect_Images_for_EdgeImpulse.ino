/**
 * Collect images for Edge Impulse image
 * classification / object detection
 *
 * BE SURE TO SET "TOOLS > CORE DEBUG LEVEL = INFO"
 * to turn on debug messages
 */

// if you define WIFI_SSID and WIFI_PASS before importing the library,
// you can call connect() instead of connect(ssid, pass)
//
// If you set HOSTNAME and your router supports mDNS, you can access
// the camera at http://{HOSTNAME}.local

#define WIFI_SSID ""
#define WIFI_PASS ""
#define HOSTNAME "esp32cam"


#include <eloquent_esp32cam.h>
#include <eloquent_esp32cam/extra/esp32/wifi/sta.h>
#include <eloquent_esp32cam/viz/image_collection.h>

using eloq::camera;
using eloq::wifi;
using eloq::viz::collectionServer;

void setup() {
    Serial.begin(115200);
    delay(3000);
    Serial.println("SmartShelf image collector");

    camera.pinout.xiao();
    camera.resolution.face();  // 240 × 240
    camera.pixformat.jpeg();
    camera.quality.high();

    while (!camera.begin().isOk()) {
        Serial.println(camera.exception.toString());
        delay(1000);
    }
    Serial.println("Camera ready");

    while (!wifi.connect().isOk()) {
        Serial.println(wifi.exception.toString());
        delay(1000);
    }
    Serial.println("Wi-Fi connected");

    while (!collectionServer.begin().isOk()) {
        Serial.println(collectionServer.exception.toString());
        delay(1000);
    }

    Serial.println(collectionServer.address());
}

void loop() {
    delay(1000);  // The collection server runs in its own task.
}