# SmartShelf Wokwi simulation

Simulate one shelf row with a XIAO ESP32-S3, an HX711 load cell, and Register and Reset buttons. The Wokwi sketch uses the shared row workflow with simulated camera observations and runs offline. [Row firmware and hardware setup](../SmartShelfRow/README.md)

The circuit uses Wokwi’s 5 kg load-cell model for the 0–400 g walkthrough. [Simulation circuit](diagram.json) · [Original ESP32 load-cell project](https://wokwi.com/projects/376345342186724353) · [Wokwi HX711 reference](https://docs.wokwi.com/parts/wokwi-hx711)

## 1. Build the firmware

Use Python 3 and Arduino CLI with **esp32 by Espressif Systems 4.0.0** installed. The build uses the bundled HX711 Arduino Library 0.7.5.

Run this from the repository root.

```sh
cd SmartShelfWokwi
python3 build.py
```

On Windows, use `py build.py`. If you use the CLI bundled with Arduino IDE, pass its path with `--arduino-cli` and your Arduino IDE configuration path with `--config-file`. The executable is usually at `C:\Program Files\Arduino IDE\resources\app\lib\backend\resources\arduino-cli.exe` and the configuration file is at `%USERPROFILE%\.arduinoIDE\arduino-cli.yaml`. Use `/mnt/c/...` paths when running the Windows CLI from WSL.

The script stages the shared row code and the Wokwi-specific vision and offline sync code in a temporary folder. It writes `SmartShelfWokwi.ino.merged.bin` and `SmartShelfWokwi.ino.elf` to `build/` for Wokwi. Run it again after changing the row firmware. [wokwi.toml](wokwi.toml)

## 2. Start the simulator and connect Serial Monitor

1. Install **Wokwi for VS Code** and **Serial Monitor**. Activate Wokwi if the extension prompts for a license. [Wokwi installation guide](https://docs.wokwi.com/vscode/getting-started#installation)
2. Open `SmartShelfWokwi` as the folder in VS Code. Open the Command Palette and select **Wokwi: Start Simulator**.
3. In the **Serial Monitor** panel, select **TCP**, enter `localhost` and port `4000`, and choose **LF** as the line ending. Start monitoring and send commands from the message box. Keep the simulator tab visible. [Wokwi serial forwarding](https://docs.wokwi.com/vscode/project-config#serial-port-forwarding)

## 3. Calibrate and test inventory

Wokwi boots directly into Running. The [same four serial modes](../SmartShelfRow/README.md#4-choose-a-mode-in-serial-monitor) are available in the simulator. Start with `mode b`, then calibrate and send `start`. The `vision` command only updates the simulated scene. A reads it periodically, B and C read it on a stable weight change or registration, and D ignores it. **C stays awake in Wokwi** to test the event logic. Use a physical board to evaluate deep sleep, ULP wake and power consumption.

1. Set the simulated load to **0 kg** and press **Reset**. Send `t` in Serial Monitor and wait for `Tare sampled`.
2. Set the load to **0.2 kg** and send `c 200`. Wait for `Calibration saved`.
3. Send `start` and keep the load at **0.2 kg** for the first registration. Send each `vision` command before changing the load so the firmware sees the intended detection when it checks the scale.

| Action | Expected row state in Serial Monitor |
| --- | --- |
| Send `vision cake` and press **Register** at **0.2 kg**. | `cake`, count 1. |
| Send `vision cake\|cake` and set the load to **0.4 kg**. | `cake`, count 2. |
| Send `vision cake` and set the load to **0.2 kg**. | `cake`, count 1. |
| Send `vision nakd` and leave the load at **0.2 kg**. | Count stays at 1 with no new check, even after 30 s. |
| Change the load to **0.3 kg** with `vision nakd` still set. | After settling, `misplaced` appears and the confirmed count stays at 1. |
| Send `vision empty` and set the load to **0 kg**. | `cake`, count 0, alert cleared. |
| Press **Reset**. | Unassigned, count 0. |

Send `vision unavailable` to simulate an unclear camera result. If both attempts at an inventory check fail, the row keeps its last confirmed count and raises `review_required`. [Weight thresholds](../SmartShelfRow/README.md#weight-thresholds)

## 4. Run the automated scenario

With Wokwi CLI installed and `WOKWI_CLI_TOKEN` set, run this from `SmartShelfWokwi`. The scenario uses `Apple` and `Orange` as its simulated product labels. [Wokwi CLI setup](https://docs.wokwi.com/wokwi-ci/cli-usage) · [Scenario](row-scenario.yaml)

```sh
wokwi-cli . --scenario row-scenario.yaml --timeout 60000
```
