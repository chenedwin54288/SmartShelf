# SmartShelf row firmware

Each row uses a XIAO ESP32-S3 Sense, an HX711 amplifier with a 10 kg load cell, and two buttons. The default build uses the trained SmartShelf camera model. Bench mode lets you check the buttons and scale with simulated camera observations.

## 1. Install the Arduino tools

1. Install Arduino IDE. In **File → Preferences → Additional Boards Manager URLs**, add `https://espressif.github.io/arduino-esp32/package_esp32_index.json`. [Espressif installation guide](https://docs.espressif.com/projects/arduino-esp32/en/latest/installing.html)
2. In **Boards Manager**, install **esp32 by Espressif Systems**. SmartShelf was built with version **4.0.0**.
3. In **Library Manager**, install **HX711 Arduino Library** by Bogdan Necula. Install **PubSubClient** if you plan to enable AWS sync or already have a local `secrets.h`.
4. For real camera detection, use **Sketch → Include Library → Add .ZIP Library…** to install [ei-smartshelf-1.zip](../SmartShelfTrainedModel/ei-smartshelf-1.zip). It provides `SmartShelf_inferencing.h`.

## 2. Wire one row

Unplug USB while wiring. Use two momentary, normally open buttons. Each button connects its input to GND when pressed. The sketch enables the internal pull-ups. For a four-leg button, use two contacts that are electrically separate when released.

| Connect | XIAO ESP32-S3 Sense |
| --- | --- |
| HX711 DT or DOUT | **D0 / GPIO1** |
| HX711 SCK or CLK | **D1 / GPIO2** |
| Register button | **D3 / GPIO4** and **GND** |
| Reset button | **D4 / GPIO5** and **GND** |
| HX711 GND | **GND** |
| HX711 VCC | **3V3**, with a 3.3 V-compatible HX711 module |

Connect the load cell to the HX711 excitation and signal terminals using the load cell’s wiring diagram. The board’s GPIO uses 3.3 V logic. The load cell’s 10 kg rating includes the platform and everything placed on it. [Seeed XIAO pin map](https://wiki.seeedstudio.com/xiao_esp32s3_getting_started/)

## 3. Upload and calibrate

1. Open [SmartShelfRow.ino](SmartShelfRow.ino). For real camera testing, keep `SMARTSHELF_BENCH` at `0` in [RowVision.h](RowVision.h). Set it to `1` if you want to use the Serial Monitor `vision` commands.
2. Plug the board in with a USB data cable. In **Tools**, select **XIAO_ESP32S3**, choose its serial port, set **PSRAM** to **OPI PSRAM**, set **USB Mode** to **Hardware CDC and JTAG**, and set **USB CDC On Boot** to **Enabled**. Click **Upload**.
3. Open Arduino **Serial Monitor** at **115200 baud**. Select **New Line** as the line ending. If the row already has a product assignment from an earlier test, press **Reset** before calibrating.
4. With the platform empty and still, send `t`. Wait for `Tare sampled`.
5. Put a known reference mass on the platform and send its weight in grams. For a **200 g** reference, send `c 200`. Wait for `Calibration saved`.
6. Try the reference mass at both product positions and compare the readings. Remove it and check for a reading near **0 g**. Calibration is saved across restarts and inventory resets.

## 4. Test Register and Reset

### With real products

1. Check for `SmartShelf FOMO camera ready (160 x 160)` in Serial Monitor. Frame both product positions at the camera angle used to collect the training images.
2. Press **Reset** to clear the row, including any earlier bench assignment. Place one trained product (`cake`, `fisherman`, or `nakd`) and press **Register**. Leave the platform still until the row shows the product and count one.
3. Add a second unit of the same product and check that the count reaches two. Remove them one at a time and check that it falls to one, then zero. At zero, the row keeps its product assignment.
4. Try a different trained product in the assigned row and check for `misplaced`. With a same-weight swap, allow up to the next 30-second check. Press **Reset** before registering a different product.

To inspect the model’s detections on the original camera image, upload the [CameraWebServer sketch](../CameraWebServer/README.md) and use **Detect once**.

### With simulated detections

Use one or two equal weights, for example two 200 g weights. Enter the `vision` command before each change in weight, then wait for the platform to settle.

| Action | Expected row state in Serial Monitor |
| --- | --- |
| Press **Reset** with the platform empty. | Unassigned, count 0. |
| Send `vision Apple`, place one weight, and press **Register**. | Apple, count 1. |
| Send `vision Apple\|Apple` and add the second weight. | Apple, count 2. |
| Send `vision Apple` and remove one weight. | Apple, count 1. |
| Send `vision Orange` and leave the same weight in place. | The next 30-second check raises `misplaced`. The confirmed count stays at 1. |
| Send `vision empty` and remove the last weight. | Apple, count 0, alert cleared. |
| Press **Reset** again. | Unassigned, count 0. Register can now assign a new product. |

Bench defaults are a 2 g stability threshold, a 5 g movement and empty tolerance, a 20 g minimum unit mass, and a 15% tolerance around expected stock weight. Use `vision unavailable` to simulate an unclear camera check.

## Optional AWS sync

1. Deploy the backend using the [AWS stack guide](../cloud/README.md). For each device, attach its active certificate to its matching IoT Thing (`row-1`, `row-2`, or `row-3`) and attach the policy named in the stack’s `RowPolicyName` output.
2. Set up a local `secrets.h` using [secrets.example.h](secrets.example.h). Set `WIFI_SSID` and `WIFI_PASSWORD` to your **physical 2.4 GHz network**. Set `ROW_ID` to the Thing name and `AWS_IOT_ENDPOINT` to the endpoint hostname. Copy in `AmazonRootCA1.pem`, the device certificate, and the matching private key, including their PEM markers. Keep `secrets.h` local.
3. Upload the sketch. Use camera mode for real shelf observations or bench mode to exercise the AWS connection with `vision` commands.
4. In the AWS IoT MQTT test client, subscribe to `smartshelf/row-1/#`, substituting your row ID. Press Reset or register a product. The device sends the snapshot on `/events` over MQTT/TLS port `8883`. The backend replies with its revision on `/ack`. Check the dashboard for the resulting state. [AWS MQTT test client guide](https://docs.aws.amazon.com/iot/latest/developerguide/view-mqtt-messages.html)

A build without `secrets.h` runs the local workflow. With AWS enabled, the device saves the latest snapshot and retries it until it receives an acknowledgement.

## Optional offline Wokwi simulation

The [simulation circuit](diagram.json) adapts the [reference ESP32 load-cell project](https://wokwi.com/projects/376345342186724353) to the XIAO and adds the two buttons. It uses Wokwi’s 5 kg load-cell model for the 0–400 g test range. Follow the wiring table above for the physical 10 kg cell. [Wokwi HX711 reference](https://docs.wokwi.com/parts/wokwi-hx711)

From the `SmartShelfRow` directory, use Arduino CLI with the Espressif board package and HX711 library installed:

```sh
arduino-cli compile \
  --fqbn esp32:esp32:XIAO_ESP32S3:USBMode=hwcdc,CDCOnBoot=default \
  --build-property 'compiler.cpp.extra_flags=-DSMARTSHELF_BENCH=1 -DSMARTSHELF_SIMULATION=1' \
  --output-dir build .
```

`SMARTSHELF_SIMULATION=1` disables AWS sync for this build. If the XIAO package is installed in Windows Arduino IDE, run the build with that installation’s Arduino CLI. Ubuntu/WSL has a separate board package installation.

Open the folder in VS Code and select **Wokwi: Start Simulator**. In the VS Code **Serial Monitor** extension, select **TCP**, host `localhost`, port `4000`, and **LF** as the line ending. Start monitoring and use the message box to enter commands. Keep the simulator tab visible. [Wokwi serial forwarding](https://docs.wokwi.com/vscode/project-config#serial-port-forwarding)

Use **0 kg** to tare, **0.2 kg** for `c 200` and the one-item test, and **0.4 kg** for two items. With an authenticated Wokwi CLI, you can run the [automated scenario](row-scenario.yaml):

```sh
wokwi-cli . --scenario row-scenario.yaml --timeout 60000
```
