# ShelfSense (SmartShelf)

ShelfSense tracks products on a shelf using a load cell and an ESP32-S3 camera on each row. The demonstrated shelf has **two rows with two product positions each**. The software supports up to three independent rows. Each row holds up to two units of one registered product. The included model recognizes `cake`, `fisherman`, and `nakd`.

## Try it

- **Run the simulator.** Use Wokwi to calibrate a virtual scale, register a product, and try stock changes and alerts. The simulator supplies camera observations and runs offline. [Wokwi setup and walkthrough](SmartShelfWokwi/README.md)
- **Set up one physical row.** Follow the steps below using a XIAO ESP32-S3 Sense, an HX711 with a 10 kg load cell, and two buttons. [Physical row guide](SmartShelfRow/README.md)

## Set up a physical row

1. Wire the HX711, load cell, **Register** button, and **Reset** button. [Wiring table](SmartShelfRow/README.md#2-wire-one-row)
2. Install the ESP32 board package, HX711 library, and trained model ZIP in Arduino IDE. Enable **OPI PSRAM** and upload `SmartShelfRow`. [Arduino setup](SmartShelfRow/README.md#1-install-the-arduino-tools) · [Model ZIP](SmartShelfTrainedModel/ei-smartshelf-1.zip)
3. Open Serial Monitor at **115200 baud** with **New Line**, then enter `run-mode` at the startup prompt. With the platform empty, send `t` and wait for `Tare sampled`. Place a known weight and send its mass in grams. For a 200 g reference, send `c 200`. Remove the reference after `Calibration saved`. [Upload and calibration](SmartShelfRow/README.md#3-upload-and-calibrate)
4. Place one recognized product weighing at least **20 g** within the camera’s view. Press **Register**, let the platform settle, and check for `Product registered` and `Count 1`.
5. Add a second unit, then remove both one at a time. The count should go **0 → 1 → 2 → 1 → 0** from the unassigned row through the full walkthrough. The assignment persists at zero. Press **Reset** before assigning a different product. [Stock and alert walkthrough](SmartShelfRow/README.md#4-test-register-and-reset)

## Connect to AWS

Start with the local stock workflow. For cloud sync, deploy the backend, create one IoT Thing and certificate per board, and copy the example header to a local `secrets.h` in the sketch folder. Enter your own Wi-Fi details and AWS IoT credentials there. Use the deployment’s **DashboardUrl** output and sign in as `viewer` with the password chosen during deployment. [AWS deployment](cloud/README.md) · [Firmware configuration](SmartShelfRow/README.md#optional-aws-sync)

**Team demo.** Sign in with the team’s deployment credentials. [Open the team dashboard](https://vhg7e08dk7.execute-api.eu-north-1.amazonaws.com/)

## How it works

In Running mode, the ULP coprocessor reads the scale while the main CPU and Wi-Fi sleep. A sustained weight change wakes the board. It checks the shelf with the camera and weight sensor while Wi-Fi reconnects. With AWS enabled, the board waits for the inventory revision and any queued alert photos to be acknowledged before sleeping again. The dashboard shows the last confirmed inventory and keeps alert photos available for 24 hours. [Running mode sequence](ppt/ShelfSense-running-sequence.md) · [Editable state machine](ppt/ShelfSense-state-machine.drawio)

Use the dashboard’s **Test** view for a manual camera check when the board boots into `test-mode`. The standalone CameraWebServer sketch also provides a camera test on the local network. [Dashboard Test mode](SmartShelfRow/README.md#5-open-the-aws-dashboard) · [CameraWebServer](CameraWebServer/README.md)

## Project materials

- [Final presentation](ppt/ShelfSense-submission.pptx) · [Evaluation results and verification](docs/evaluation.md)
- [Image dataset](SmartShelfImageCapture/README.md) · [Physical accuracy workbook](ppt/ShelfSense-physical-accuracy.xlsx)
- [Camera holder print files and dimensions](ref/XIAO-camera-holder-print-package.zip)
- [Specification and acceptance scenarios](specs/001-smartshelf/spec.md)
