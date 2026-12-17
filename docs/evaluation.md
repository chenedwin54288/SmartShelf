# ShelfSense evaluation

## Model and physical accuracy

| Evidence | Reported result |
| --- | --- |
| Edge Impulse validation | **99.0% F1** in the validation screenshot on the model training slide. The screenshot reports class F1 scores of 0.98 for cake, 0.98 for fisherman, and 1.00 for nakd. |
| Physical camera trials | The workbook contains 40 planned trials and zero recorded trial results. On-device exact-match accuracy and inference latency are pending. |
| Sensor fusion accuracy | A comparison of vision-only, weight-only, and fused decisions on the same scripted shelf events is pending. |

The release includes 380 source JPEGs and the 160 × 160 INT8 FOMO export. The dataset panel in the presentation shows 306 training and 74 test images. Keep the exact split membership and capture-session provenance with any future model evaluation. [Dataset](../SmartShelfImageCapture/README.md) · [Model and result slides](../ppt/ShelfSense-submission.pptx)

For physical camera trials, fix the camera position, vary product placement and lighting within the expected operating conditions, and record actual item counts, detected counts, inference time, and failed captures. A trial is an exact match when all three class counts agree. Report matches over scored captures and report capture failures separately. For the sensor fusion comparison, replay the same placement, removal, return, and wrong-product events and score the confirmed count and alert for each method. [Physical trial workbook](../ppt/ShelfSense-physical-accuracy.xlsx)

## USB power measurements

The presentation reports USB power measured with an FNIRSI FNAC-28 over the same **130-second** workload for all four configurations. Start with an assigned, empty shelf, measure idle from 0–30 s, and then follow this schedule.

| Time | Action |
| --- | --- |
| 31 s | Place the correct product. |
| 46 s | Remove the correct product. |
| 61 s | Place a wrong product. |
| 76 s | Remove the wrong product. |
| 91 s | Return the correct product. |
| 130 s | End the measurement. |

| Configuration | Mean idle power (mW) | Mean power, 31–130 s (mW) | Total energy (mWh) |
| --- | ---: | ---: | ---: |
| Vision only | 798.7 | 808.9 | 29.122 |
| Standard sensor fusion | 801.2 | 809.8 | 29.164 |
| ULP fusion | 128.7 | 262.7 | 8.332 |
| Weight only | 406.9 | 411.0 | 14.798 |

ULP fusion used about **71% less energy** than standard sensor fusion over this workload. These values are transcribed from the presentation. The `power-consumption` experiment branch documents the four selectable modes in its `POWER-CONSUMPTION.md`. The raw meter exports and the exact firmware revision used for these traces are pending. [Power methodology and results slides](../ppt/ShelfSense-submission.pptx)

## Submission verification

| Check | Result |
| --- | --- |
| Python unit tests | 34 passed from a clean source export. The fixtures cover inventory revisions, alert photo retries and expiry, and dashboard detection. |
| C++ host tests | All three test programs passed for the row controller, network configuration, and photo delivery. |
| AWS SAM | The source template passed lint validation and a fresh build produced all six Lambda targets. |
| Physical firmware and camera sketch | SmartShelfRow and CameraWebServer both built from the release sources using placeholder configuration. |
| Wokwi firmware | Built for XIAO ESP32-S3. All six stock and alert checkpoints in the scenario matched the host row controller. The live simulator walkthrough is pending Wokwi access. |
| Physical shelf and deployed AWS | The submission acceptance run is pending access to the physical shelf and its test stack. |

The Arduino build settings are XIAO ESP32-S3, Espressif Arduino core 4.0.0, hardware CDC/JTAG, and USB CDC on boot. The physical camera sketches use OPI PSRAM and the supplied SmartShelf Arduino model. The firmware build uses the HX711 Arduino Library 0.7.5 and PubSubClient 2.8 for AWS sync.

To repeat the local host and SAM checks from the repository root, use Python 3.12, a C++17 compiler, and the SAM CLI.

```sh
check_dir=$(mktemp -d)
PYTHONDONTWRITEBYTECODE=1 python3 -m unittest discover -s tests
g++ -std=c++17 -Wall -Wextra -Werror tests/row_controller.cpp SmartShelfRow/RowController.cpp -o "$check_dir/row_controller"
g++ -std=c++17 -Wall -Wextra -Werror tests/row_network.cpp -o "$check_dir/row_network"
g++ -std=c++17 -Wall -Wextra -Werror tests/row_photo.cpp SmartShelfRow/RowPhoto.cpp SmartShelfRow/RowController.cpp -o "$check_dir/row_photo"
"$check_dir/row_controller" && "$check_dir/row_network" && "$check_dir/row_photo"
sam validate --lint --template-file cloud/template.yaml --region eu-north-1
sam build --template-file cloud/template.yaml --build-dir "$check_dir/sam"
```

Follow the [Wokwi walkthrough](../SmartShelfWokwi/README.md#3-calibrate-and-test-inventory) to verify registration, stock changes, and alerts with simulated observations. For the physical acceptance run, record the firmware revision, Arduino board settings, model export, and test stack region.

1. Calibrate the empty scale, register one product, add a second, then remove and return an item. Confirm the count at each step and check the dashboard’s last update.
2. With the row assigned and empty, add a different recognized product. Verify the `misplaced` alert, preserved count, and one matching photo in the dashboard history.
3. Repeat the wrong-product event with the hotspot temporarily unavailable. Restore the hotspot and match the queued capture ID with the photo receipt. Repeat the check with a lost receipt if the bench can reproduce it. Verify that every retry uses the same capture ID and that the dashboard stores one entry.
4. Match the two acknowledgments in the serial log to the latest inventory revision and the capture ID, then confirm that the stable row returns to deep sleep. [AWS photo checks](../SmartShelfRow/README.md#photo-delivery-in-running-mode)

The [acceptance scenarios](../specs/001-smartshelf/spec.md#acceptance-scenarios) cover the remaining behaviors, including Test mode and the 24-hour photo cutoff.
