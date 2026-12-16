# SmartShelf

SmartShelf tracks inventory across three shelf rows. Each row holds up to two units of the same product and uses a load cell and an ESP32 camera to confirm the count. The supplied camera model recognizes `cake`, `fisherman`, and `nakd`.

## Four-mode power experiment

For the [Mode C Wi-Fi comparison](POWER-CONSUMPTION.md#compare-wi-fi-in-mode-c), use `mode c connected`, `mode c wake` or `mode c off` in the same firmware. The connected reference keeps the main CPU awake. Wake and off use ULP deep sleep.

Use [one firmware and the four-mode guide](POWER-CONSUMPTION.md) to compare vision only (A), sensor fusion (B), low-power fusion with the ESP32-S3 ULP (C) and weight only (D). At the [startup prompt](SmartShelfRow/README.md#choose-a-mode-on-startup), send `run-mode` or wait for the timeout. Choose an experiment with `mode a` through `mode d`, then send `start`. B and C have no periodic camera checks. The guide includes the implementation, test sequence, hardware findings and a note about waking C safely.

## Start here

| I want to… | Where to start |
| --- | --- |
| Try SmartShelf in a simulator | Use Wokwi to calibrate a virtual scale and step through registration, stock changes, and alerts. [Wokwi walkthrough](SmartShelfWokwi/README.md) |
| Set up a physical shelf | Start with one row and follow the steps below. [Wiring and firmware setup](SmartShelfRow/README.md) |
| Check what the camera detects | With the updated AWS stack, send `test-mode` at startup, open [Test](SmartShelfRow/README.md#6-open-the-aws-dashboard) and click **Detect once**. For a separate local camera sketch, see [CameraWebServer](CameraWebServer/README.md). |
| View the deployed inventory | Open the dashboard and sign in as `viewer` with the deployment password. [Dashboard access](SmartShelfRow/README.md#6-open-the-aws-dashboard) |

## Use a physical row for the first time

1. Connect the XIAO ESP32-S3 Sense, HX711, 10 kg load cell, and **Register** and **Reset** buttons. [Wiring table](SmartShelfRow/README.md#2-wire-one-row)
2. Install the ESP32 board package, HX711 library, and SmartShelf model ZIP in Arduino IDE. Enable **OPI PSRAM** and upload the `SmartShelfRow` sketch. [Arduino setup](SmartShelfRow/README.md#1-install-the-arduino-tools) · [Trained model ZIP](SmartShelfTrainedModel/ei-smartshelf-1.zip)
3. Open Serial Monitor at **115200 baud** with **New Line** selected. Send `run-mode` at the prompt, then `mode b`. Empty the platform, send `t`, and wait for `Tare sampled`. Then place a known weight on the platform and send its weight in grams. For a 200 g reference, send `c 200`. Wait for `Calibration saved` and remove the reference weight. [Calibration steps](SmartShelfRow/README.md#3-upload-and-calibrate)
4. Place one recognized product weighing at least **20 g** in view of the camera. Send `register` and leave the platform still. Serial Monitor should show `Product registered` and `Count 1`. [Registration walkthrough](SmartShelfRow/README.md#5-test-register-and-reset)
5. Send `start`. Add a second unit, then remove the two units one at a time. Watch the confirmed count go from **1 → 2 → 1 → 0**. Send `reset` when you want to clear the assignment for a different product.

In the default fusion mode, if the camera sees a different product during a check, the row reports `misplaced`. If it still can’t confirm the count after one retry, it reports `review_required`. Both alerts preserve the last confirmed count.

## Connect to AWS

Once the first row works, use the cloud guide to install the AWS and SAM CLIs, deploy the stack, and set up AWS IoT Core. Give each connected board its own Thing and certificate for `row-1`, `row-2`, or `row-3`, then enter its settings in a local `secrets.h`. The dashboard shows the latest synced state of each row, and SNS can send email alerts. [AWS deployment guide](cloud/README.md) · [Row AWS configuration](SmartShelfRow/README.md#optional-aws-sync)

## Reference files

- [Editable state-machine diagram](ref/docs/SmartShelf-state-machine.drawio)
- [Printable camera holder and dimensions](ref/XIAO-camera-holder-print-package.zip)
- [Project specification and acceptance scenarios](specs/001-smartshelf/spec.md)
