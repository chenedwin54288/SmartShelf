# SmartShelf CameraWebServer

Use this sketch to test the XIAO ESP32-S3 Sense camera and trained SmartShelf model from a browser on your local network. The model is a quantized int8 Edge Impulse FOMO model that recognizes `cake`, `fisherman`, and `nakd`.

For the shelf’s scale, buttons, and inventory workflow, use the SmartShelfRow sketch. [SmartShelfRow setup](../SmartShelfRow/README.md)

## Assemble the hardware

You’ll need a **Seeed Studio XIAO ESP32-S3 Sense**, its **Sense camera expansion board**, the included **Wi-Fi antenna**, a **USB-C data cable**, and access to a **2.4 GHz Wi-Fi network**.

1. With USB power disconnected, align the expansion board’s connector with the matching connector on the XIAO and press straight down until it seats. Make sure the camera ribbon is fully seated and its latch is closed.
2. Attach the included antenna to the XIAO. [Seeed hardware guide](https://wiki.seeedstudio.com/xiao_esp32s3_getting_started/#hardware-preparation)
3. Connect the XIAO to your computer with the USB-C data cable.

If you use the adjustable holder, pass both rods through the plate and uprights at the same height and keep the lens unobstructed. [Printable parts and dimensions](../ref/XIAO-camera-holder-print-package.zip)

## Set up Arduino IDE

1. Install Arduino IDE. In **File → Preferences → Additional Boards Manager URLs**, add the Espressif package index if it isn’t already listed.

   ```text
   https://espressif.github.io/arduino-esp32/package_esp32_index.json
   ```

2. In Boards Manager, install **esp32 by Espressif Systems** version **4.0.0**. [Espressif installation guide](https://docs.espressif.com/projects/arduino-esp32/en/latest/installing.html)
3. Install the model using **Sketch → Include Library → Add .ZIP Library…**. The ZIP provides `SmartShelf_inferencing.h`. [SmartShelf model ZIP](../SmartShelfTrainedModel/ei-smartshelf-1.zip)
4. Open `CameraWebServer.ino`. Keep `ei_memory.cpp` beside it for aligned model allocations in PSRAM, and keep `partitions.csv` for the sketch’s flash layout. [CameraWebServer.ino](CameraWebServer.ino) · [Espressif partition documentation](https://docs.espressif.com/projects/arduino-esp32/en/latest/tutorials/partition_table.html#using-a-custom-partition-scheme)
5. Under **Tools**, select **XIAO_ESP32S3** and its USB port. Set **PSRAM** to **OPI PSRAM**, **USB Mode** to **Hardware CDC and JTAG**, and **USB CDC On Boot** to **Enabled**.

## Create your own `secrets.h`

Before compiling, create `secrets.h` beside `CameraWebServer.ino` and enter your 2.4 GHz Wi-Fi network name and password.

```cpp
#pragma once

#define WIFI_SSID "your-2.4-GHz-network"
#define WIFI_PASSWORD "your-wifi-password"
```

The sketch reads these values when it compiles. The sketch folder’s `.gitignore` keeps `secrets.h` local.

## Run your first detection

1. Upload the sketch. Open **Serial Monitor** at **115200 baud** and reset the board if you missed the startup messages.
2. Check for `Model input: 160 x 160, FOMO=1`, then wait for `Camera Ready!`. Open the printed `http://` address on a phone or computer connected to the same local network.
3. Place a trained product in view and press **Detect once**. The page shows the captured image, detection boxes, labels, confidence scores, and timing. That image stays visible until the next capture.

Each press calls `/detect` to capture a fresh **240 × 240** JPEG and run inference on a **160 × 160 RGB** image. The browser loads the matching JPEG from `/frame` using its sequence number and draws the detections on it. The supplied model uses a **50% confidence threshold**.

## Troubleshooting

| Symptom | What to check |
| --- | --- |
| `secrets.h: No such file or directory` | Create `secrets.h` next to `CameraWebServer.ino`. Check that the editor didn’t append `.txt`. |
| `SmartShelf_inferencing.h: No such file or directory` | Add `ei-smartshelf-1.zip` as an Arduino library, then compile again. |
| `PSRAM: NO` | Select **XIAO_ESP32S3**, enable **OPI PSRAM**, and upload again. |
| `Camera init failed` | Disconnect USB power and check the Sense expansion board and camera ribbon connections. Reconnect and retry. |
| `Wi-Fi connection failed` | Check the SSID and password in `secrets.h`, confirm the network offers 2.4 GHz, and upload again if you changed the file. |
| The page won’t open | Use the current IP printed in Serial Monitor, include `http://`, and check that both devices are on a network that allows them to reach each other. |
| `No products above threshold` | Frame a trained product clearly and match the camera angle and lighting used for training. |
| `Another viewer captured a frame. Please retry.` | Press **Detect once** again. The server stores the latest capture. |
