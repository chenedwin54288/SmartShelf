# SmartShelf commit sequence

Complete each group in order. Keep each commit independently verifiable. Work through commit 6 with fixture observations while the project owner prepares the Edge Impulse export.

| Done | Commit | Requirements | Deliverable and verification |
| --- | --- | --- | --- |
| [x] | `docs(smartshelf): initialize inventory specification` | R1–R8 | Add the spec, plan, tasks, and draw.io file. Check diagram connectors and requirement coverage. |
| Hardware check pending | `feat(firmware): read row weight and buttons` | R1 | Add the row sketch, pin map, HX711 readings, calibration, and debounced buttons. Calibrate an empty row, load each position, and verify one event per button press. |
| Host verified | `feat(firmware): implement row inventory state machine` | R2–R6 | Add Register, Monitor, Reset, alerts, and 30-second checks. Use fixtures to verify 0–2 stock changes, same-weight swaps, unclear observations, and Reset during a capture. Check the normal build’s unavailable-observation path. |
| Device and AWS check pending | `feat(firmware): persist row state and publish revisions` | R6, R7 | Add NVS snapshots and MQTT revisions, reconnect, and acknowledgements. Restart while offline and verify that an old acknowledgement cannot clear a newer pending snapshot. |
| Fixture verified | `feat(aws): store row snapshots and notify on inventory events` | R6–R8 | Add IoT routing, Lambda, DynamoDB, row policies, and SNS. Replay duplicate and pre-Reset updates and verify row isolation and notification behavior. |
| Fixture verified | `feat(web): display current shelf inventory` | R8 | Add the read-only API and dashboard. Populate three rows with fixture events and verify each row’s assignment, stock, alert, and last sync time. |
| [ ] | `feat(firmware): integrate supplied Edge Impulse model` | R2–R5 | Connect the supplied model to the observation interface. Test both positions and all three products on one physical row, including a same-weight swap and repeated captures. |
| [ ] | `docs(smartshelf): record three-row commissioning` | R1–R8 | Record provisioning, hardware setup, and field results. Run the acceptance scenarios across all three physical rows, including an offline reset and independent restart. |

## Verification so far

- The C++ host tests passed for row transitions. Firmware sources also passed syntax checks against stub Arduino interfaces in normal, bench, and MQTT configurations.
- Python fixtures passed for AWS replay, row isolation, notifications, dashboard authorization, and dashboard snapshots. The SAM YAML parses and the dashboard JavaScript passed its syntax check.
- Pending checks require a XIAO board build and physical bench, a deployed AWS stack, and the project owner’s model export for real camera observations.
