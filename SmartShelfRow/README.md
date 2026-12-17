# SmartShelf row firmware

Each row uses a XIAO ESP32-S3 Sense, an HX711 amplifier with a 10 kg load cell, and two buttons. Set up and test one local row first, then follow the AWS steps to add cloud sync. For the simulator build, serial commands, and test walkthrough, see the [Wokwi guide](../SmartShelfWokwi/README.md).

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
3. Open Arduino **Serial Monitor** at **115200 baud**. Select **New Line** as the line ending. When prompted, send `run-mode`. If the row already has a product assignment from an earlier test, press **Reset** before calibrating.
4. With the platform empty and still, send `t`. Wait for `Tare sampled`.
5. Put a known reference mass on the platform and send its weight in grams. For a **200 g** reference, send `c 200`. Wait for `Calibration saved`.
6. Try the reference mass at both product positions and compare the readings. Remove it and check for a reading near **0 g**. Calibration is saved across restarts and inventory resets.

### Choose a mode on startup

On a cold boot, the board opens the Serial menu after Wi-Fi connects or after waiting 10 seconds. You have 30 seconds from the prompt to enter `run-mode` or `test-mode`. Running is the default and restores the saved assignment and calibration. A wake from deep sleep resumes Running directly.

Choose `test-mode` to use the camera from the AWS dashboard. Weight sensing, registration, resets, and automatic inventory checks are paused for that boot. To change modes, unplug and reconnect USB to reboot the board when USB is its only power source. Reopen Serial Monitor if it disconnects and enter the other mode at the prompt.

## 4. Test Register and Reset

### With real products

1. Frame both product positions at the camera angle used to collect training images. In Running mode, the camera starts when a registration or stock check needs it.
2. Press **Reset** to clear the row. Place one trained product (`cake`, `fisherman`, or `nakd`) and press **Register**. Leave the platform still until the row shows the product and count one.
3. Add a second unit of the same product and check that the count reaches two. Remove them one at a time and check that it falls to one, then zero. At zero, the row keeps its product assignment.
4. Remove the assigned item, let the board confirm the removal, then place a different trained product and check for `misplaced`. A swap within the 5 g movement threshold can go undetected. Press **Reset** before registering a different product.

Check the AWS dashboard for photos from new misplaced, review-required, or low-stock alerts. Use the dashboard’s **Test** view with the board in Test mode to inspect detection boxes and confidence scores.

### Weight thresholds

These thresholds apply to both the physical shelf and the Wokwi bench.

| Setting | What it means |
| --- | --- |
| **2 g stability** | The weight must stay within 2 g of the reference reading for 1 second before a camera check can start. |
| **5 g movement** | On an assigned row, a change of at least 5 g from the last checked weight triggers a new check once the weight settles. |
| **5 g empty tolerance** | If the camera detects zero items, a reading within 5 g of zero counts as empty. |
| **20 g minimum** | Register accepts a single detected item that weighs at least 20 g and saves its measured weight as the unit weight. |
| **15% stock tolerance** | The firmware multiplies the saved unit weight by the detected count. It accepts a scale reading within 15% of that expected weight, with a minimum tolerance of 5 g. For two 100 g items, the accepted range is 170–230 g. |

## 5. Open the AWS dashboard

Open the deployment’s `DashboardUrl` and sign in as `viewer` with the `DashboardPassword` set during deployment. [Find your dashboard URL](../cloud/README.md#5-open-the-dashboard)

The page shows each row’s assigned product, confirmed count, alert, last cloud update, and latest photo. Open **Last 24 hours** to select an earlier capture. Each entry shows when the device took it and why. If a camera error leaves an entry without an image, the row can still show an earlier photo with its original capture time.

The Running dashboard view refreshes every 30 seconds and shows the last synced inventory. Shelf checks run when the weight changes, and photos are uploaded when a qualifying alert begins. See the [team demo link](../README.md#connect-to-aws) for the existing deployment.

To check the model, boot the board in Test mode, open **Test** on the dashboard, and select its row. When the dashboard says **Camera ready**, click **Detect once**. The returned image shows the FOMO boxes, confidence scores, and inference time. Test captures appear in their own **Last 24 hours** history.

## Optional AWS sync

1. Deploy the backend using the [AWS stack guide](../cloud/README.md). For each device, attach its active certificate to its matching IoT Thing (`row-1`, `row-2`, or `row-3`) and attach the policy named in the stack’s `RowPolicyName` output.
2. Set up a local `secrets.h` using [secrets.example.h](secrets.example.h). Set `WIFI_SSID` and `WIFI_PASSWORD` to your **physical 2.4 GHz network**. Set `ROW_ID` to the Thing name and `AWS_IOT_ENDPOINT` to the endpoint hostname. Copy in `AmazonRootCA1.pem`, the device certificate, and the matching private key, including their PEM markers. Keep `secrets.h` local.
3. Upload the sketch and use the real camera and shelf items to exercise the AWS connection.
4. In the AWS IoT MQTT test client, subscribe to `smartshelf/row-1/#`, substituting your row ID. Press Reset or register a product. The device sends the snapshot on `/events` over MQTT/TLS port `8883`. The backend replies with its revision on `/ack`. Check the dashboard for the resulting state. [AWS MQTT test client guide](https://docs.aws.amazon.com/iot/latest/developerguide/view-mqtt-messages.html)

A build without `secrets.h` runs locally. An AWS-enabled build retries pending updates while awake. For a board with erased flash, follow the [replacement and reprovisioning guide](../cloud/README.md#replace-a-board-or-erase-flash).

## State machine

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

    Monitoring --> WaitingForAcks: Stable, saved row with AWS deliveries pending
    WaitingForAcks --> Monitoring: New shelf event while waiting
    WaitingForAcks --> Sleep: Shelf stable and pending inventory and photos acknowledged
    Monitoring --> Sleep: Stable and saved, with cloud sync complete or disabled
    Sleep --> Monitoring: ULP detects a sustained weight change
    Sleep --> Unassigned: Press Reset
    Sleep --> Monitoring: Press Register on assigned row
    Monitoring --> Verifying: First check after a cold boot or a confirmed weight change of at least 5 g
    Verifying --> Retry: First unclear result
    Retry --> Verifying: Wait at least 1 s and let the weight settle
    Verifying --> Monitoring: Confirm the count or record an alert

    Monitoring --> Unassigned: Press Reset
```

**Reset** also returns the row to **Unassigned** during registration, verification, or a retry. It clears the product assignment, count, and alert, and discards any pending camera result. [Running mode sequence](../ppt/ShelfSense-running-sequence.md) · [Editable diagram](../ppt/ShelfSense-state-machine.drawio)

## Low-power Running mode

The board stays awake during calibration and registration. An assigned row can sleep once its weight is stable and its inventory is saved. With AWS enabled, it also waits for all pending acknowledgments before turning off Wi-Fi. USB Serial disconnects while the ESP32 sleeps. The ULP reads the HX711 about every 125 ms and wakes the ESP32 on a sustained change of at least 5 g. Register and Reset can also wake it. Keep the platform clear of other surfaces so sensor readings reflect the shelf load.

On wake, the firmware restores the product assignment, unit weight, and last confirmed inventory from flash. The main CPU confirms the weight change before starting the camera. Wi-Fi reconnects while the row works locally. The camera returns to standby after inference. In an AWS-enabled build, a stable, saved row enters deep sleep only after AWS acknowledges the latest inventory revision and every queued Running photo. The scale can still detect a new event while the network task retries. A newer inventory snapshot supersedes the previous one. Each queued photo keeps its own acknowledgement.

### Optional static IPv4 for the two iPhone hotspot rows

Enable this profile only on the configured `172.20.10.0/28` hotspot. Add `#define SMARTSHELF_IPHONE_STATIC 1` to the local `secrets.h` or add `-DSMARTSHELF_IPHONE_STATIC=1` to a local `build_opt.h` before compiling. Each board still needs its own `ROW_ID` and AWS credentials. Builds without this option keep DHCP. Row 3 has no static address and rejects this profile at compile time.

| ROW_ID | Address | Mask | Gateway and DNS |
|---|---|---|---|
| `row-1` | `172.20.10.11` | `255.255.255.240` | `172.20.10.1` |
| `row-2` | `172.20.10.12` | `255.255.255.240` | `172.20.10.1` |

The firmware applies the address before joining Wi-Fi on every boot and wake. The static profile waits 2 seconds after a failed Wi-Fi attempt or a stalled IP setup before retrying, including during startup mode selection. An active scan can take longer than 2 seconds. The Arduino core retries the first failure itself. If no scan result arrives for 10 seconds, the firmware restarts the station. DHCP stays off on failure. These timers do not cap clock synchronization or AWS acknowledgement time. Deep sleep and ULP monitoring are unchanged.

Check for the row ID, the expected IP, `DHCP=off`, `Wi-Fi_retry=2000 ms` and an inventory ACK. The phone can still lease either address to another client. If addresses conflict or the hotspot changes subnet, disable the profile and rebuild or use a network with a managed DHCP pool.

### Photo delivery in Running mode

A new [AWS deployment](../cloud/README.md#3-deploy-the-stack) includes the photo handler and its permissions. For an older deployment, follow the [photo acknowledgment update](../cloud/README.md#update-an-existing-stack-for-photo-acknowledgements). To use a device policy that permits only the inventory ACK topic, put `#define SMARTSHELF_SHARED_PHOTO_ACK 1` in your local `secrets.h` and rebuild. The updated handler reads the requested channel from each capture. **An older handler can store the photo without returning a photo ACK, which keeps the board awake.**

The network task retries the latest inventory every five seconds and pending photos at least three seconds apart once connected. Failed writes trigger a reconnect. The board retries Wi-Fi, time synchronization and MQTT when necessary. It keeps the original JPEG, capture ID and timestamp in RAM until the matching photo ACK arrives. A retry uses that image without triggering another camera capture or AI inference. The queue holds three waiting photos and three in flight. If all slots are occupied, a new photo can be dropped with a serial warning.

**During a network outage**, the board stays awake and retries. Keep it powered while restoring the network. The server rejects photos aged 24 hours or more, so a prolonged outage can leave the board awake indefinitely. A reboot discards any undelivered photos held in RAM. The saved inventory survives and can sync on the next boot.

1. Boot into `run-mode` with an assigned, empty row. Wait for the row to settle before adding a wrong product with its label visible. A direct swap under the 5 g movement threshold can go unnoticed.
2. Check Serial at 115200 baud for `Alert misplaced` and `Photo queued` with a nonzero JPEG size. The capture ID must stay identical on all `Photo attempt` lines.
3. Check for both `Inventory ACK` and `Photo ACK` before `Running: entering deep sleep`. Numeric inventory receipts never confirm a photo. For an error-only capture, the ACK confirms the error record and reports zero image bytes.
4. Confirm a single wrong-product image under **Running → Last 24 hours**. Remove the product, let the alert clear and repeat if needed. An unchanged alert does not request another image.
5. To test recovery on a bench, start with a registered empty shelf and a temporarily unavailable hotspot. Trigger a wrong-product alert and wait past 15 seconds. Look for `Photo queued` and connection retries. Restore the hotspot without moving the item or resetting the board. Verify the same capture ID on `Photo attempt` and `Photo ACK`, an `Inventory ACK` for the latest revision, one image in history, and sleep after both replies.

### Diagnose a slow update

Open Serial Monitor at **115200 baud** and look for `TIMING`. Each `t` is milliseconds since this boot. It restarts after a deep-sleep wake. Cold boot includes Wi-Fi startup and a mode prompt. On a shelf wake the prompt is skipped. Network setup and product detection run concurrently, so their durations can overlap.

1. Match the revision in `inventory changed`, `inventory send` and `inventory ACK`. `queue_to_send` measures the wait after the snapshot was queued. `write` measures the local publish call.
2. Find the preceding `connect #` line. `Wi-Fi` includes association retries. `ip_wait` runs from association to IP readiness for either addressing method. `clock_wait` is the time blocked waiting for a usable clock. A retained clock may allow TLS before a new NTP reply.
3. `DNS` measures the AWS hostname lookup. `TCP_setup` includes TCP and TLS context setup, `TLS` measures the handshake and `MQTT` measures the broker connection including CONNACK. A value of `-1` means the stage was skipped or unavailable. A failed attempt and the following retry delay are logged separately.
4. `first_send_to_ack` includes retries. `latest_send_to_ack` is measured from the most recent attempt. The receipt identifies the revision or capture, so it cannot tell which retransmission arrived. A photo has its own ACK and `capture_to_ack`. After both queues drain, look for `Running: entering deep sleep`.

## Code map

- The sketch chooses the startup mode. The row application handles buttons, calibration, and storage in Running mode. The ULP reads the load cell during deep sleep. [SmartShelfRow.ino](SmartShelfRow.ino), [RowApp.cpp](RowApp.cpp), [RowSleep.cpp](RowSleep.cpp), [RowUlp.cpp](RowUlp.cpp)
- The row controller decides when to verify stock and how to update inventory from weight and camera results. [RowController.cpp](RowController.cpp)
- The camera captures frames and runs the model in both modes. The photo code selects Running photos, the detection code formats Test results, and the sync worker handles AWS MQTT for the selected mode. [RowVision.cpp](RowVision.cpp), [RowPhoto.cpp](RowPhoto.cpp), [RowDetection.cpp](RowDetection.cpp), [RowSync.cpp](RowSync.cpp)
