# SmartShelf grocery camera

SmartShelf runs a 160 × 160 RGB Edge Impulse FOMO model on a Seeed Studio XIAO ESP32-S3 Sense. The model detects `cake`, `fisherman`, and `nakd`. Press **Detect once** in the browser to capture one image and see the detections overlaid on it.

Upload this standalone sketch to check the camera and model. Upload [SmartShelfRow](../SmartShelfRow/README.md) to run the shelf’s scale, buttons, and inventory workflow.

## Assemble the hardware

You’ll need a **Seeed Studio XIAO ESP32-S3 Sense**, its **Sense camera expansion board**, the included **Wi-Fi antenna**, a **USB-C data cable**, and access to a **2.4 GHz Wi-Fi network**.

1. With USB power disconnected, align the expansion board’s connector with the matching connector on the XIAO and press straight down until it seats. Make sure the camera ribbon is fully seated and its latch is closed.
2. Attach the included antenna to the XIAO. See the [Seeed hardware guide](https://wiki.seeedstudio.com/xiao_esp32s3_getting_started/#hardware-preparation) for connector locations and assembly photos.
3. Connect the XIAO to your computer with the USB-C data cable.

The camera uses the Sense expansion board’s connector. No jumper wires, microSD card, or scale hardware are required for this sketch. If you’re using the adjustable holder, the [3D-print package](XIAO-camera-holder-print-package.zip) includes the printable parts and dimension sheet. Pass both rods through the plate and the two pairs of uprights at the same height, then position the camera on the plate with the lens unobstructed.

## Set up Arduino IDE

1. Install Arduino IDE. In **File → Preferences → Additional Boards Manager URLs**, add the Espressif package index if it isn’t already listed.

   ```text
   https://raw.githubusercontent.com/espressif/arduino-esp32/gh-pages/package_esp32_index.json
   ```

2. In Boards Manager, install **esp32 by Espressif Systems**. The SmartShelf model was built and checked with core **4.0.0**.
3. In **Sketch → Include Library → Add .ZIP Library…**, select [ei-smartshelf-1.zip](../SmartShelfTrainedModel/ei-smartshelf-1.zip). This provides `SmartShelf_inferencing.h`.
4. Open [CameraWebServer.ino](CameraWebServer.ino) and keep `ei_memory.cpp` and `partitions.csv` in the same folder.
5. Under **Tools**, select **XIAO_ESP32S3**, choose the board’s USB serial port, and set **PSRAM → OPI PSRAM**. If the USB Serial Monitor is blank after upload, check **USB CDC On Boot → Enabled** where that option is available.

## Create your own `secrets.h`

**Before compiling, copy [secrets.example.h](secrets.example.h) to `secrets.h` beside `CameraWebServer.ino`.** The filename is `secrets.h`, with a final `s`. Replace the placeholders with your own 2.4 GHz Wi-Fi network name and password.

```cpp
#pragma once

#define WIFI_SSID "your-2.4-GHz-network"
#define WIFI_PASSWORD "your-wifi-password"
```

The sketch reads these values when it compiles. Keep the populated file on your own machine. The sketch folder’s `.gitignore` excludes it from version control.

## Run your first detection

1. Upload the sketch. Open **Serial Monitor** at **115200 baud** and reset the board if you missed the startup messages.
2. Wait for `Camera initialized` and `Camera Ready!`. On a phone or computer connected to the same local network, open the `http://` address printed by the board.
3. Place a product in view and press **Detect once**. The page shows the captured image, any detected labels, and inference timing. Press the button again to take another image.

## Troubleshooting

| Symptom | What to check |
| --- | --- |
| `secrets.h: No such file or directory` | Create `secrets.h` next to `CameraWebServer.ino`. Check that the editor didn’t append `.txt`. |
| `SmartShelf_inferencing.h: No such file or directory` | Add `ei-smartshelf-1.zip` as an Arduino library, then compile again. |
| `PSRAM: NO` | Select **XIAO_ESP32S3**, enable **OPI PSRAM**, and upload again. |
| `Camera init failed` | Disconnect USB power and check the Sense expansion board and camera ribbon connections. Reconnect and retry. |
| `Wi-Fi connection failed` | Check the SSID and password in `secrets.h`, confirm the network offers 2.4 GHz, and upload again if you changed the file. |
| The page won’t open | Use the current IP printed in Serial Monitor, include `http://`, and check that both devices are on a network that allows them to reach each other. |
