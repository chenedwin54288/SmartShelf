# SmartShelf row firmware

[Four-mode implementation, power experiment and hardware observations](../POWER-CONSUMPTION.md)

Each row uses a XIAO ESP32-S3 Sense, an HX711 amplifier with a 10 kg load cell, and two buttons. The firmware uses the trained SmartShelf camera model. For the simulator build, serial commands, and test walkthrough, see the [Wokwi guide](../SmartShelfWokwi/README.md).

## Code map

- The sketch chooses Running or Test on a cold boot. The row application handles buttons, calibration, and storage in Running mode. [SmartShelfRow.ino](SmartShelfRow.ino), [RowMode.cpp](RowMode.cpp), [RowApp.cpp](RowApp.cpp)
- In Running, the controller applies the selected A–D strategy. Mode C monitors the HX711 during deep sleep. [RowController.cpp](RowController.cpp), [RowStrategy.cpp](RowStrategy.cpp), [RowSleep.cpp](RowSleep.cpp), [RowUlp.cpp](RowUlp.cpp)
- The camera worker serves Running modes A–C and manual Test requests. The photo code selects Running photos, the detection code formats Test results, and the sync worker handles AWS MQTT for the selected mode. [RowVision.cpp](RowVision.cpp), [RowPhoto.cpp](RowPhoto.cpp), [RowDetection.cpp](RowDetection.cpp), [RowSync.cpp](RowSync.cpp)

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

1. Open [SmartShelfRow.ino](SmartShelfRow.ino) in Arduino IDE.
2. Plug the board in with a USB data cable. In **Tools**, select **XIAO_ESP32S3**, choose its serial port, set **PSRAM** to **OPI PSRAM**, set **USB Mode** to **Hardware CDC and JTAG**, and set **USB CDC On Boot** to **Enabled**. Click **Upload**.
3. Open Arduino **Serial Monitor** at **115200 baud**. Select **New Line** as the line ending. When prompted, send `run-mode`. Send `mode b` to enable the scale and pause monitoring. If the scale is already calibrated, keep the assignment and skip steps 4–6. Recalibration requires an unassigned row. Send `reset` only if you intend to clear the current product, unit mass and count.
4. With the platform empty and still, send `t`. Wait for `Tare sampled`.
5. Put a known reference mass on the platform and send its weight in grams. For a **200 g** reference, send `c 200`. Wait for `Calibration saved`.
6. Try the reference mass at both product positions and compare the readings. Remove it and check for a reading near **0 g**. Calibration is saved across restarts and inventory resets.

### Choose a mode on startup

After a cold boot, the board waits up to 10 seconds for Wi-Fi unless the saved policy is `mode c off`. The Serial Monitor prompt reads `Enter test-mode or run-mode within 30 seconds. Default: run-mode.` Explicitly selecting Test enables networking for camera requests even when the saved Running policy is offline.

- **Running** — send `run-mode` or let the 30-second prompt expire. The board restores the saved A–D mode, product assignment and calibration. Monitoring works offline. C starts paused after a cold boot. ULP and button wakes from deep sleep skip the startup menu.
- **Test** — send `test-mode` to enable manual camera checks from the [AWS dashboard](#6-open-the-aws-dashboard). This boot skips weighing, registration, inventory resets and automatic checks. A manual camera request leaves the saved inventory and A–D selection intact.

To switch between Running and Test, reboot the board and reopen Serial Monitor if necessary. While the board is prompting, wait for Running to start before sending `mode a` through `mode d` or `status`. Wokwi goes straight to the simulated stock workflow.

## 4. Choose a mode in Serial Monitor

One upload includes all four [strategies](RowStrategy.cpp). In Running, send one command per line at **115200 baud** with **New Line** selected. A new board starts in **B**. Sending a mode command saves the choice, pauses monitoring and preserves the calibration and product assignment. Send `start` when ready.

| Command | Mode | HX711 | Camera and AI | Processor and Wi-Fi with AWS enabled |
| --- | --- | --- | --- | --- |
| `mode a` | Vision only | Powered down | Active. Check 1 s after the previous check finishes | Awake, connected |
| `mode b` | Sensor fusion | Active | Active. Check after a stable weight change | Awake, connected |
| `mode c` | Low-power fusion | ULP samples during sleep | Software standby in sleep. Check after confirming the weight change on the main CPU | Deep sleep between events, reconnect on wake |
| `mode c wake` | Same as `mode c` | ULP samples during sleep | Standby between checks | Reconnect Wi-Fi and attempt AWS sync on wake |
| `mode c off` | Offline control | ULP samples during sleep | Standby between checks | Deep sleep, Wi-Fi disabled even while awake |
| `mode c connected` | Connected reference | Main CPU reads the HX711 | Standby between checks | CPU awake with Wi-Fi and MQTT, ULP inactive |
| `mode d` | Weight only | Active | Software standby. No inference | Awake, connected |

[RowSelection.h](RowSelection.h) stores the mode and Wi-Fi choice together. A plain `mode c` always selects reconnect on wake. See the [Wi-Fi comparison instructions](../POWER-CONSUMPTION.md#compare-wi-fi-in-mode-c) for the Mac controls and measurement procedure.

**B and C have no periodic AI checks.** A manual registration is a separate camera request. For each weight event, the controller can retry one unclear result after 1 s. A stable reading with no change never schedules another check, even during an alert. An equal-weight swap with no settled intermediate change is invisible to both modes. For the wrong-product test, remove the correct item and wait for the empty row to be confirmed before adding the wrong one.

| Command | Effect |
| --- | --- |
| `help`, `status` | Show commands or the mode, sensors, inventory and number of automatic camera requests. The counter includes retries, excludes registration, survives C sleep and resets on mode selection or cold boot. |
| `start`, `stop` | Run or pause monitoring. Stop cancels pending decisions and keeps the controls awake. Calibration and manual registration are available while paused. |
| `register` | Same as Register on an unassigned row. In A, one detection registers a camera-only product with no unit weight. In B/C, one detection plus a stable weight saves both. In D, the button or plain command records the unit weight under `weight-only`. |
| `register cake` | D only. Supply the product name yourself and place exactly one unit on the scale. |
| `reset` | Clear assignment, count, unit weight and alerts, keeping scale calibration and selected mode. The row Reset button does the same. |
| `t`, `c 200` | Tare and calibrate with 200 g, or substitute the known mass. Available in B/C/D on an unassigned row. |

D rounds the measured mass to a unit count and checks the tolerance below. An implausible mass keeps the previous count and raises `review_required`. A same-weight substitute is counted as the assigned item. D briefly initializes the camera to put it into standby. If standby is unverified, check the camera before using a power measurement.

### Prepare the same row for all four trials

1. Select `mode b`. Calibrate if needed. With one correct item on the shelf, send `register` and wait for count 1. If you already have a valid assignment with unit weight, reuse it.
2. Send `start`, remove the item, and wait for count 0 with the product still assigned. Keep this assignment between runs. An assignment made from scratch in A has no unit weight. Use `reset` and register in B before a scale-based trial in that case.
3. Send the desired mode command, then `start`. Check that the initial shelf is empty and stable. In C wait for sleep with wake/off or an online MQTT connection with connected. Start the external power recording after setup so you can compare idle power across runs.
4. Leave the shelf empty for 30 s. At 31 s place the correct item, at 46 s remove it, at 61 s place a wrong product, at 76 s remove it, and at 91 s place the correct item again. These are operator actions. Firmware decisions have no knowledge of the schedule.
5. After recording, send `stop` while awake or follow the wake instructions below for C. Remove the final item and let the row confirm zero in a running mode before the next trial. Use the same camera framing, products, network and measurement window each time.

### Waking C and changing modes

C stays awake while unassigned, paused, awaiting a fresh stable weight or saving an update. The [ULP program](RowUlp.cpp) reads HX711 channel A at gain 128 approximately every 125 ms. A weight wake requires **nine consecutive readings** spanning about one second. Each must be at least 5 g from the last checked mass on the same side of that baseline and within 2 g of the first reading in the group. A larger jump starts a new group. A missing or in-band reading clears it. After 16 consecutive missing or invalid conversions the row wakes paused for troubleshooting. Check the wiring and send `start`.

On a weight wake, `status` shows the baseline, the final ULP reading in grams and its raw HX711 value. The ESP32 checks fresh samples for another second before starting the camera. If the change has already disappeared, the camera stays in standby. The baseline includes the measured mass of a misplaced item even when the confirmed count is zero. A genuine change typically needs at least two seconds of steady weight before a camera check.

[USB disconnects during deep sleep](https://docs.espressif.com/projects/esp-idf/en/stable/esp32s3/api-guides/usb-serial-jtag-console.html#deep-sleep). The firmware expects **Register** on D3 to wake and pause, and **Reset** on D4 to clear the assignment. **Verify the wiring first.** On the demo shelf, the button identified as Register produced `Row reset`. Until the cause is resolved, power-cycle that board once C is asleep, reopen Serial Monitor, choose `run-mode` at the prompt and then send `status` or choose a new mode. After a power cycle, C starts paused and the other modes resume monitoring when their assignment is usable. On an ordinary scale wake C resumes automatically. A setup failure leaves C paused for inspection.

## 5. Test Register and Reset

### With real products in B

1. Send `mode b` and `start` if needed. Check for `SmartShelf FOMO camera ready (160 x 160)` in Serial Monitor. Frame both product positions at the camera angle used to collect the training images.
2. Send `reset` to clear the row if it has an earlier assignment. Place one trained product (`cake`, `fisherman`, or `nakd`) and send `register`. Leave the platform still until the row shows the product and count one.
3. Add a second unit of the same product and check that the count reaches two. Remove them one at a time and check that it falls to one, then zero. At zero, the row keeps its product assignment.
4. Try a different trained product in the assigned row and check for `misplaced`. Start from a confirmed empty row. Send `reset` before registering a different product.

Check the AWS dashboard for photos from the row’s stock checks. For detection boxes and confidence scores, reboot into `test-mode` and use the dashboard’s **Test** view.

### Weight thresholds

These thresholds apply to the scale-based modes on the physical shelf and the Wokwi bench. A ignores weight.

| Setting | What it means |
| --- | --- |
| **2 g stability** | The weight must stay within 2 g of the reference reading for 1 second before a camera check can start. |
| **5 g movement** | On an assigned row, a change of at least 5 g from the last checked weight triggers a new check once the weight settles. |
| **5 g empty tolerance** | If the camera detects zero items, a reading within 5 g of zero counts as empty. |
| **20 g minimum** | B/C require one detection and at least 20 g. D records the mass of one manually supplied unit of at least 20 g. |
| **15% stock tolerance** | The firmware multiplies the saved unit weight by the detected count. It accepts a scale reading within 15% of that expected weight, with a minimum tolerance of 5 g. For two 100 g items, the accepted range is 170–230 g. |

## 6. Open the AWS dashboard

Open the dashboard in your browser and sign in as `viewer` with the `DashboardPassword` set during deployment. [Open the SmartShelf dashboard](https://vhg7e08dk7.execute-api.eu-north-1.amazonaws.com/)

The page shows each row’s assigned product, confirmed count, alert, last cloud update, and latest photo. Open **Last 24 hours** to select an earlier capture. Each entry shows when the device took it and why. If a camera error leaves an entry without an image, the row can still show an earlier photo with its original capture time.

**Deploy the [updated AWS stack](../cloud/README.md#manual-detection-protocol) before flashing a board with AWS credentials.** The device policy must allow the [photo topic](../cloud/README.md#row-photos-and-retention), mode reports and the Test request and result topics. The Running view refreshes every 30 seconds.

To check the model, boot the board in Test mode, open **Test** on the dashboard, and select its row. When the dashboard says **Camera ready**, click **Detect once**. The returned image shows the FOMO boxes, confidence scores, and inference time. Test captures appear in their own **Last 24 hours** history.

### Photo selection in Running

The physical camera shares the JPEG it already used for inference after clock synchronization. The first completed verification qualifies, then the next existing verification at least 30 seconds later. A new misplaced, review, low-stock or camera-error event can qualify sooner. One frame can carry multiple reasons. A discarded frame or a first attempt awaiting a retry never creates a history entry.

- A selects photos from its regular scans.
- B and C select photos from weight-triggered checks. The photo interval never initiates AI or wakes C. C retains the selection time across sleep and gives pending uploads the existing six-second network grace period.
- D, the Wokwi simulator and builds without AWS credentials send no photos. Earlier entries remain visible until expiry.

For a quick check in B, start with an assigned empty row and place a different trained product on it. Look for **Wrong product detected** in **Last 24 hours**. For another deployment, use that stack’s `DashboardUrl`. [Find your dashboard URL](../cloud/README.md#5-open-the-dashboard)

## Fusion state machine

This diagram follows a cold boot into Test or the default B strategy in Running. C also has a sleep and wake path [described above](#waking-c-and-changing-modes).

```mermaid
stateDiagram-v2
    [*] --> Boot
    Boot --> ModeMenu: Wi-Fi connects or 10 seconds elapse
    ModeMenu --> Unassigned: Running selected or 30-second timeout, no saved assignment
    ModeMenu --> Monitoring: Running selected or 30-second timeout, restore saved assignment
    ModeMenu --> TestReady: Enter test-mode and start camera
    TestReady --> TestCapture: Receive Detect once request for this boot
    TestCapture --> TestReady: Return image and FOMO results or an error

    Unassigned --> Registering: Press Register with a fresh weight reading
    Registering --> Monitoring: Detect exactly one item weighing at least 20 g
    Registering --> Unassigned: Registration fails or reaches the 15 s limit

    Monitoring --> Verifying: Stable weight changes by at least 5 g
    Verifying --> Retry: First unclear result
    Retry --> Verifying: Wait at least 1 s and let the weight settle
    Verifying --> Monitoring: Confirm the count or record an alert

    Monitoring --> Unassigned: Press Reset
```

**Reset** also returns the row to **Unassigned** during registration, verification, or a retry. It clears the product assignment, count, and alert, and discards any pending camera result.


## Optional AWS sync

1. Deploy the backend using the [AWS stack guide](../cloud/README.md). For each device, attach its active certificate to its matching IoT Thing (`row-1`, `row-2`, or `row-3`) and attach the policy named in the stack’s `RowPolicyName` output.
2. Set up a local `secrets.h` using [secrets.example.h](secrets.example.h). Set `WIFI_SSID` and `WIFI_PASSWORD` to your **physical 2.4 GHz network**. Set `ROW_ID` to the Thing name and `AWS_IOT_ENDPOINT` to the endpoint hostname. Copy in `AmazonRootCA1.pem`, the device certificate, and the matching private key, including their PEM markers. Keep `secrets.h` local.
3. Upload the sketch and use the real camera and shelf items to exercise the AWS connection.
4. In the AWS IoT MQTT test client, subscribe to `smartshelf/row-1/#`, substituting your row ID. Press Reset or register a product. The device sends the snapshot on `/events` over MQTT/TLS port `8883`. The backend replies with its revision on `/ack`. Check the dashboard for the resulting state. [AWS MQTT test client guide](https://docs.aws.amazon.com/iot/latest/developerguide/view-mqtt-messages.html)

A build without `secrets.h` runs the local workflow. With AWS enabled, the device saves the latest snapshot and retries it while online. In C wake the sync worker waits for acknowledgement or a six-second grace period before shutting down Wi-Fi. A connection already in progress may extend this time. The next wake offers the latest saved state again. There is no periodic network wake. C off skips cloud work, and C connected keeps the worker active.

## Local tests

From the repository root, use a C++17 compiler and Python 3 to run the controller, four-mode experiment, photo-selection, ULP and cloud tests. The experiment simulates the five events above and C waking from sleep. The [ULP tests](../tests/test_ulp.py) replay the wake filter with noisy and settled inputs. Physical inference latency, wake timing, Wi-Fi delivery and current draw need bench measurements.

```sh
bash tools/test.sh
```
