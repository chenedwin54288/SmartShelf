# SmartShelf · Four power consumption modes

One [Arduino sketch](SmartShelfRow/SmartShelfRow.ino) runs all four modes on a **Seeed XIAO ESP32-S3 Sense**. Each shelf row holds zero, one or two units of one registered product. Upload once, choose `run-mode` at the [startup prompt](SmartShelfRow/README.md#choose-a-mode-on-startup), then select an experiment in Serial Monitor. The separate `test-mode` boot option enables manual camera checks on the dashboard and suspends inventory work.

| Command | What decides the count | Camera | HX711 | Main CPU |
| --- | --- | --- | --- | --- |
| `mode a` · Vision | Labels and count in the image | Periodic inference | Powered down | Awake |
| `mode b` · Fusion | Image checked against mass | Active, triggered by a stable weight change | Active | Awake |
| `mode c` · Low-power fusion | Same decision as B | Standby until a confirmed change or registration | ULP samples during sleep | Deep sleep between events |
| `mode d` · Weight | Measured mass divided by unit mass | Software standby, zero inference | Active | Awake |

**B and C have no periodic AI inference.** A manual registration can use the camera. An unclear automatic check can have one retry. The ULP in C samples the scale without running the camera model.

[Build and run](#build-and-run) · [How the code works](#how-the-code-works) · [Repeat the experiment](#repeat-the-experiment) · [Tests and simulation](#tests-and-simulation) · [Optional AWS sync](#optional-aws-sync)

## Build and run

### Wire the row

The XIAO Sense camera connects through its expansion board. Connect a 3.3 V-compatible HX711 and load cell to the header pins below. Each normally open button connects its input to ground when pressed. The firmware enables internal pull-ups.

| Signal | XIAO pin |
| --- | --- |
| HX711 DOUT | D0 · GPIO1 |
| HX711 SCK | D1 · GPIO2 |
| Register | D3 · GPIO4 |
| Reset | D4 · GPIO5 |
| HX711 power | 3V3 and GND |

**Check the button wiring before relying on it.** During the hardware demo, pressing the button identified as Register while C was asleep produced `Row reset` and cleared the assignment. The cause remains unverified. On that setup, use the serial commands while awake. To regain USB from sleep, power-cycle the board after it has settled. C starts paused on a cold boot.

### Compile and upload

1. In Arduino IDE's Boards Manager, install **esp32 by Espressif Systems 4.0.0**. If needed, add `https://espressif.github.io/arduino-esp32/package_esp32_index.json` in the additional board manager URLs.
2. Choose **Sketch → Include Library → Add .ZIP Library…** for [HX711 0.7.5](libraries/HX711_Arduino_Library-0.7.5.zip) and the [SmartShelf Edge Impulse model 1.0.1](SmartShelfTrainedModel/ei-smartshelf-1.zip). Add [PubSubClient 2.8](libraries/PubSubClient-2.8.zip) for AWS. Skip libraries already installed at those versions.
3. Open [SmartShelfRow.ino](SmartShelfRow/SmartShelfRow.ino). Select **XIAO_ESP32S3**, the board's USB port, **OPI PSRAM**, **USB CDC On Boot → Enabled**, and **USB Mode → Hardware CDC and JTAG**. Click **Upload**.
4. Open Serial Monitor at **115200 baud** with **New Line**. At cold boot, send `run-mode` when prompted or wait for the 30-second timeout after the initial Wi-Fi wait (up to 10 seconds). Then send `status`. New boards default to B. Wakes from deep sleep bypass the menu. The source package runs locally without Wi-Fi until you supply the optional device configuration.

For a command-line build on macOS or Linux, install Arduino CLI, the same ESP32 core and `unzip`. Run these commands from the directory containing this guide. The build helper extracts the bundled libraries into a temporary directory and leaves the board untouched.

```sh
bash tools/build.sh xiao
bash tools/test.sh
```

The hardware build goes to `build/xiao/`. The local tests require a C++17 compiler and Python 3. The build scripts and tests are independent.

### Set up once in B

Reuse a calibrated scale and an existing assignment with a valid unit mass when available. Otherwise, start with an unassigned row.

1. Send `mode b`. Empty the platform and send `t`. Wait for `Tare sampled`.
2. Put a known reference mass on the platform. For **200 g**, send `c 200`. Substitute the actual mass in grams. Wait for `Calibration saved`, then remove the reference and check that the reading returns near zero.
3. Place exactly one trained product, label visible, and send `register`. The model recognizes `cake`, `fisherman` and `nakd`. B needs one detection and a stable mass of at least 20 g. Check for count 1 and a sensible unit mass.
4. Send `start`, remove the item and wait for count 0. The row keeps its product name and unit mass. You can now run all four trials with the same assignment.

| Serial command | Effect |
| --- | --- |
| `mode a`, `mode b`, `mode c`, `mode d` | Save the selected mode, pause monitoring and clear the automatic camera request counter. Calibration and assignment survive. |
| `start` / `stop` | Run or pause automatic decisions. A paused scale may still print readings. |
| `status` / `help` | Inspect sensors, state and request count, or list commands. The counter includes retries and excludes manual registration. |
| `register` | Register an unassigned row. A learns a label without a mass. B/C learn both. D uses the default name `weight-only`. |
| `register fisherman` | In D, supply a label manually and measure one unit. |
| `reset` | Clear the product, unit mass, count and alert. Keep scale calibration and selected mode. This also updates inventory when AWS is enabled. |

A product registered solely in A lacks a unit mass. To use a scale-based mode with it, intentionally reset and register it again in B. Calibration commands require an unassigned row with the scale enabled.

## How the code works

### Strategy pattern

[RowStrategy.h](SmartShelfRow/RowStrategy.h) defines two operations. `checkDue()` decides when to evaluate a shelf. `evaluate()` returns a count and an alert. Three flags tell the sketch whether the selected strategy uses the camera, uses the scale or sleeps.

```text
RowStrategy
├── VisionOnly                  A
└── WeightTriggered             shared 5 g trigger
    ├── Fusion                  B
    │   └── LowPowerFusion      C, inherits B's decision
    └── WeightOnly              D
```

[RowStrategy.cpp](SmartShelfRow/RowStrategy.cpp) creates one static instance per mode. For example, `mode c` passes through `handleCommand()`, `parseMode()` and `selectMode()`. The [controller](SmartShelfRow/RowController.cpp) swaps its strategy pointer via `strategyFor()`. The [row application](SmartShelfRow/RowApp.cpp) applies the hardware settings and waits for `start`.

The controller owns registration, stability, retries and the [inventory state](SmartShelfRow/RowTypes.h). A capture gets a token. Reset, stopping, a mode switch or significant scale movement invalidates an outstanding result. This keeps an old frame from changing the row after a new operation begins.

### A · Vision only

The sketch calls `scale.power_down()`. On a running, assigned row, the next check becomes due **1 second after the previous decision finishes**. Actual frame spacing includes processing time. [RowVision.cpp](SmartShelfRow/RowVision.cpp) discards the queued frame, decodes a fresh 240 × 240 JPEG, resizes it to 160 × 160 and runs the Edge Impulse FOMO detector in a worker task. The packaged model accepts detections at confidence 0.5 or above.

Matching labels give the count. A different product raises `misplaced`. Unavailable or ambiguous evidence can trigger a single retry after 1 second. An unresolved result raises `review_required`. Alerts preserve the previous confirmed count.

### B · Sensor fusion

The main CPU polls the HX711. Before a check, readings must stay within 2 g of the stability anchor for 1 second. The most recent sample must be at most 500 ms old. A change of **at least 5 g** from the last checked mass triggers the camera.

The controller first checks the labels. For a matching scene, fusion accepts the camera count only when the scale agrees.

```text
expected mass = detected count × registered unit mass
tolerance     = max(5 g, 0.15 × expected mass)
accept when   |measured mass − expected mass| ≤ tolerance
```

For a 20.92 g unit, a one-item reading must be between 15.92 and 25.92 g. A disagreement gets one retry after 1 second. Completed checks update the measured baseline even when the count is held. Small drift back inside tolerance can therefore leave a review alert active until the next qualifying change. A direct equal-weight swap can go undetected in both B and C.

### C · Low-power fusion

C inherits B's trigger and decision. The difference is who monitors the shelf between events.

1. The sketch waits for stable weight, a saved assignment and no pending inference. It lets [RowSync.cpp](SmartShelfRow/RowSync.cpp) finish network work, then puts the camera in standby and stops its clock.
2. [RowSleep.cpp](SmartShelfRow/RowSleep.cpp) saves the last observed weight, inventory revision and request count in RTC memory. The measured weight matters when a wrong item is present but the confirmed count is zero.
3. [RowUlp.cpp](SmartShelfRow/RowUlp.cpp) reads 24 bits from the HX711 about every 125 ms. The 25th clock selects channel A at gain 128. Nine consecutive readings must stay at least 5 g above or below the baseline and within 2 g of the first candidate. The eight intervals between them span about one second. Direction changes and larger jumps restart the window. A missing or in-band reading breaks the sequence. Sixteen consecutive missing or invalid conversions cause a separate fault wake.
4. The CPU restores the saved state and checks fresh weight samples for another second. A disturbance that has disappeared leaves the camera in standby. Once the change is confirmed, the driver starts and the controller checks the weight again before requesting a frame. USB disconnects in deep sleep. Fault and control wakes pause monitoring.

For an idle test, record USB reconnects with an untouched empty shelf, then repeat with a stationary packet. Check `status` for the ULP trigger reading, stored baseline and cumulative camera requests. A USB reconnect, an inference request and a photo upload are separate observations. The dashboard alone cannot count wakes. A sustained drift beyond 5 g can still look like an item change.

### D · Weight only

The sketch puts the camera in software standby. The controller calls `processWeightOnly()` from the scale sampling path. It rounds measured mass divided by unit mass to the nearest integer, requires a count from 0 to 2 and applies the same mass tolerance as B. An invalid estimate raises `review_required` without any camera request. Equal-mass products are indistinguishable in D.

## Repeat the experiment

For each mode, select it, send `start` and begin with a confirmed empty, assigned shelf. Exclude the startup prompt and any Wi-Fi setup from the measurement window. Let C enter sleep before measuring idle power. Use the same products, placement, network configuration and time window for every run.

| Elapsed time | Action |
| --- | --- |
| 0–30 s | Leave the shelf empty. |
| 31 s | Place the correct product. |
| 46 s | Remove it. |
| 61 s | Place a wrong product. |
| 76 s | Remove it. |
| 91 s | Return the correct product. |
| 130 s | End the observation and record count, alert and automatic camera requests. |

The operator controls the timing. The firmware does not know the schedule. Record the external meter trace separately. Compare average idle power in watts and energy per event in joules over consistent windows. Score each event against the expected count and alert, and record delays or false wakes separately.

### What happened on the physical shelf

The 12 December 2026 walkthrough tested different actions in each mode. These observations describe functionality and failure cases. They do not establish a comparative accuracy score or measured power savings.

| Mode | Observed result |
| --- | --- |
| A | 21 automatic camera requests in about 32 seconds. A single packet was briefly counted twice before removal was recognized. |
| B | One camera request confirmed one `fisherman` packet with no alert. |
| C | Removing the packet without pressing a button woke the board, cleared the alert and returned it to sleep. Additional wakes occurred. |
| D | The camera stayed in standby with zero requests. Scale drift caused a missed removal and a review alert. After re-registration at 20.92 g, the return was confirmed about 31 seconds after placement. |

Before formal trials, check for platform contact, verify the empty reading and compare a known mass with the camera active and in standby. Resolve the button discrepancy before using the physical wake button. Power consumption still requires a meter run.

### Mode C wake filter retest

The earlier run recorded three extra wakes with a stationary packet and one with an empty shelf. Its ULP accepted three readings on the same side of the threshold, even if they varied widely. That spanned only about 250 ms. The old firmware did not log the triggering values, so the physical cause of those readings is unknown.

With the one-second stability filter, the XIAO recorded **two weight wakes and no unexpected USB reconnects** in one placement and removal trial. The intervals below run from the sleep message to the next USB connection, including wake and USB startup time. The final interval is a minimum observation before the operator was asked to reconnect USB.

| Shelf during sleep | Observation | Next trigger | Confirmed count |
| --- | --- | --- | --- |
| Empty | 74 s | Placement, 0.00 g baseline to 24.61 g | 1 |
| Packet stationary | 111 s | Removal, 24.54 g baseline to −0.98 g | 0 |
| Empty again | At least 90 s | None | 0 |

Both wakes initially reported camera standby. Placement used two automatic camera requests in one wake, removal used one. Neither produced an inventory alert. The board saved the removal locally and reported a pending AWS acknowledgement before sleeping. The serial log is the source for these observations. The trial does not establish a long-term false wake rate.

## Tests and simulation

- [ULP tests](tests/test_ulp.py) replay the filter instructions against bursts, missing samples, reversals, slow drift and stable changes across signed and 16-bit boundaries. They check the program fits the RTC reservation. They do not simulate pin timing or power.
- [Controller tests](tests/row_controller.cpp) cover registration, stale results, settling, alerts and one retry. [Experiment tests](tests/row_experiments.cpp) replay the table above with simulated observations and restore C's state across wakes. The expected automatic request counts are **A 130, B 5, C 5, D 0** with zero simulated inference latency. The Python tests exercise the cloud code with mocks.
- Run `bash tools/build.sh wokwi`, then open [SmartShelfWokwi](SmartShelfWokwi) in VS Code and start the Wokwi simulator. Connect a TCP Serial Monitor to `localhost:4000` with LF line endings. The [scenario](SmartShelfWokwi/row-scenario.yaml) exercises a virtual scale and buttons.
- In the simulator, send `vision cake`, `vision cake|cake`, `vision nakd`, `vision empty` or `vision unavailable` **before** changing the scale. These commands set the next observation. B/C still require registration or a weight event. Wokwi keeps C awake and disables AWS. Test deep sleep, real camera performance and current draw on hardware.

## Optional AWS sync

**Deploy the [updated AWS stack](cloud/README.md#row-photos-and-retention) before flashing with AWS enabled.** The [manual detection protocol](cloud/README.md#manual-detection-protocol) also requires the updated IoT policy. In Running, the firmware can publish the same JPEG used for inference to `smartshelf/<row-id>/photos`. The dashboard shows the latest photo and a **Last 24 hours** history for each row. See [photo selection by mode](SmartShelfRow/README.md#6-open-the-aws-dashboard).

The 30-second photo interval selects existing checks. B and C remain event-triggered, and D sends no pictures. C retains photo timing across wakes and gives a queued photo the existing network grace period before sleeping. Photo delivery is best effort. Use the same AWS settings for every trial and record whether photo uploads were enabled when comparing energy use.

The [AWS SAM template](cloud/template.yaml) and [backend source](cloud/src) implement MQTT ingestion, revision acknowledgements, storage, alerts and a dashboard. No deployment or private credentials are included.

For a provisioned deployment, copy [secrets.example.h](SmartShelfRow/secrets.example.h) to `SmartShelfRow/secrets.h` locally. Supply the Wi-Fi details, IoT endpoint hostname, matching Thing name (`row-1` through `row-3`), root CA, device certificate and private key. Keep this file and builds made with it private.

A, B and D keep the sync worker active. C reconnects on wake. It waits for acknowledgement or a six-second grace period before stopping Wi-Fi. A network operation already in progress can extend this interval. The next wake offers the latest saved state again. The device publishes to `smartshelf/<row-id>/events` and receives acknowledgements on `smartshelf/<row-id>/ack`.
