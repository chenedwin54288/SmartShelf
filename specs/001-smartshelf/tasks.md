# SmartShelf commit sequence

Complete each group in order. Keep each commit independently verifiable. Fixture observations cover the workflow independently of the Edge Impulse export.

| Done | Commit | Requirements | Deliverable and verification |
| --- | --- | --- | --- |
| [x] | `docs(smartshelf): initialize inventory specification` | R1–R8 | Add the spec, plan, tasks, and draw.io file. Check diagram connectors and requirement coverage. |
| Hardware check pending | `feat(firmware): read row weight and buttons` | R1 | Add the row sketch, pin map, HX711 readings, calibration, and debounced buttons. Calibrate an empty row, load each position, and verify one event per button press. |
| Host verified | `feat(firmware): implement row inventory state machine` | R2–R6 | Add Register, Monitor, Reset, alerts, and 30-second checks. Use fixtures to verify 0–2 stock changes, same-weight swaps, unclear observations, and Reset during a capture. Check the normal build’s unavailable-observation path. |
| Device and AWS check pending | `feat(firmware): persist row state and publish revisions` | R6, R7 | Add NVS snapshots and MQTT revisions, reconnect, and acknowledgements. Restart while offline and verify that an old acknowledgement cannot clear a newer pending snapshot. |
| Fixture verified | `feat(aws): store row snapshots and notify on inventory events` | R6–R8 | Add IoT routing, Lambda, DynamoDB, row policies, and SNS. Replay duplicate and pre-Reset updates and verify row isolation and notification behavior. |
| Fixture verified | `feat(web): display current shelf inventory` | R8 | Add the read-only API and dashboard. Populate three rows with fixture events and verify each row’s assignment, stock, alert, and last sync time. |
| Simulator run pending | `test(firmware): add Wokwi inventory walkthrough` | R1–R6 | Run the [Wokwi walkthrough](../../SmartShelfWokwi/README.md) with both buttons and serial observation fixtures. Verify stock moves through 0, 1, 2, 1, and 0, including an equal-weight wrong-product alert. |
| XIAO builds verified, physical camera check pending | `feat(firmware): integrate supplied Edge Impulse model` | R2–R5 | Use the supplied int8 FOMO model in the row observation interface and the standalone CameraWebServer sketch. Test both positions and all three products on one physical row, including a same-weight swap and repeated captures. |
| [ ] | `docs(smartshelf): record three-row commissioning` | R1–R8 | Record provisioning, hardware setup, and field results. Run the acceptance scenarios across all three physical rows, including an offline reset and independent restart. |

## Verification so far

- The C++ host tests passed for row transitions. Firmware sources also passed syntax checks against stub Arduino interfaces in normal, bench, and MQTT configurations.
- Python fixtures passed for AWS replay, row isolation, notifications, dashboard authorization, and dashboard snapshots. The dashboard JavaScript passed its syntax check.
- The AWS template passed `sam validate --lint` for Stockholm (`eu-north-1`). `sam build` produced all three Lambda packages. The local SAM transform produced the expected IoT rule, Lambda invoke permission, DynamoDB stream mapping, and HTTP API.
- The Wokwi bench firmware compiled for XIAO ESP32-S3 using Espressif Arduino core 4.0.0. The Wokwi circuit pins match the firmware, and the startup log confirmed simulated HX711 readings. The full scenario has passed static validation.
- SmartShelfRow and CameraWebServer compiled for XIAO ESP32-S3 with core 4.0.0, OPI PSRAM, and the installed SmartShelf Arduino export.
- Pending checks require an authenticated Wokwi run, a physical bench with the 10 kg load cell and the camera, and a deployed AWS stack.

## Row photo history checkpoints

Use `feature/row-photo-history` from the original `main` at `e37c880`. At each checkpoint, show the project owner the diff and verification results and agree on the commit before starting the next group. Confirm AWS deployment before the physical pilot.

| Status | Suggested commit | Deliverable and verification |
| --- | --- | --- |
| Committed | `docs(spec): define row photo history` | Archived the experiment and restored the original baseline. Defined R9–R12 and the photo interface. Validated the draw.io pages, photo workflow connectors, and SDD links. The existing C++ row-controller tests and five Python cloud tests passed. |
| Committed | `feat(firmware): publish row verification photos` | Reused the stock-check frame and existing MQTT connection. Host tests passed for periodic and alert selection, invalidated captures, pending upload priority, metadata, and inventory. Both the XIAO ESP32-S3 release and Wokwi bench built with ESP32 core 4.0.0. Verify the uploaded JPEG against the physical shelf during the pilot. |
| Committed | `feat(aws): store row photos for 24 hours` | Added the IoT rule, private photo table, authenticated read routes, and scheduled purge. All 13 cloud tests passed, including duplicate uploads, row isolation, error-only records, and the expiry boundary. SAM validation and build passed with artifacts in a temporary directory. |
| In review | `feat(dashboard): show row photo history` | Added per-row photo panels and history. Chromium fixtures verified photo selection, pagination, errors, expiry, and the mobile layout. The physical pilot still needs deployment, periodic and alert captures from a real row, and verification of expired image deletion. |

### Integration with `power-consumption`

- Merged the four photo-history commits through `9f5a593`. Photo selection uses the frames that A, B and C already request. D remains camera-free during monitoring.
- The simulated 130-second sequence preserved 130, 5, 5 and 0 automatic camera requests in A through D. With a synchronized clock, 5, 3, 3 and 0 frames qualified for periodic uploads respectively. Alert reasons can share a frame.
- All three C++ suites and 13 Python tests passed. A local MQTT fixture exercised C's sleep delay, the timeout, a failed write and delivery of a 56 KiB test payload to the cloud decoder. The XIAO build with placeholder AWS settings and the Wokwi build compiled. SAM lint and build passed. Desktop and mobile dashboard fixtures covered selection, pagination, camera errors and expiry.
- Live delivery, expiry cleanup in AWS and measurements on the physical shelf still need a deployed stack and the updated firmware.

## Boot-selected camera testing

| Status | Suggested commit | Deliverable and verification |
| --- | --- | --- |
| In review | `feat(firmware): select row mode at boot` | Added the Serial menu and Test capture path. Tested startup commands, offline timeout, and detection message handling on the host. The XIAO ESP32-S3 and Wokwi firmware builds passed. |
| In review | `feat(aws): handle Test capture requests` | Scoped topics by device, tracked mode and request state, and added 24-hour retention. Tested conditional reservation and completion, expiry, row isolation, and authorization. The SAM template validates and builds. |
| In review | `feat(dashboard): add boot-selected Test view` | Added row selection, Detect once, overlays and history. Verified the Running and Test views in Chromium with fixtures. The live pilot needs the updated AWS stack and a physical row. |

### Integration with the four power modes

- Keep the boot choice (`StartupMode`) separate from the four inventory strategies (`RowMode`). Check that the default and explicit `run-mode` paths restore the saved strategy. A C wake should skip the startup delay.
- In `test-mode`, check that one dashboard request produces one response and leaves the inventory revision and saved experiment unchanged. Reboot and confirm that D still reports zero automatic camera requests when it was the last selected strategy.
