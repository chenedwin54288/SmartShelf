# SmartShelf inventory specification

## Goal

Track stock on a shelf with three independent rows. Each row has two product positions, one weight platform with a 10 kg load cell and an HX711 amplifier, one XIAO ESP32-S3 Sense with a camera, and separate Register and Reset buttons. A row can hold up to two units of its assigned product. A shared AWS database stores the current state of all rows.

## Requirements

The [four-mode experiment](../../SmartShelfRow/README.md#4-choose-a-mode-in-serial-monitor) uses B and C for the fusion requirements below. A and D are single-sensor comparisons. A accepts a visual registration without unit mass. D uses a manually supplied product name and unit weight measured during registration.

| ID | Requirement |
| --- | --- |
| R1 | Each row starts unassigned with zero confirmed stock. Commission the platform using an empty shelf and a known reference weight. Keep this calibration across resets. |
| R2 | In an unassigned row, the user places one item and presses Register. A stable weight and exactly one confident detection of a supported product assign its type, record the unit weight, and set stock to one. Empty, multiple-item, unclear, or unavailable observations leave the row unassigned and give feedback. Register on an assigned row gives feedback to use Reset first. |
| R3 | A runs periodic vision checks. In B and C only a settled weight change of at least 5 g triggers automatic verification. One retry is allowed for unclear evidence. C uses the ULP to watch for changes during deep sleep. D evaluates weight alone. Run one check at a time per row. |
| R4 | Update confirmed stock only when camera and weight evidence agree on zero, one, or two units of the assigned product. Confirm zero when the camera sees an empty shelf and the weight is near the calibrated tare. Infer the removed item’s type from the row assignment and verify the units that remain. Keep the assignment when stock reaches zero. |
| R5 | Flag a confidently detected different product as misplaced and preserve the last confirmed stock. Retry ambiguous or inconsistent evidence once. If it remains unresolved, show that the row needs review and preserve its last confirmed stock. Clear the alert on a valid check. |
| R6 | In Running, Reset takes effect in any row state. Cancel the active operation and clear the row’s assignment, unit weight, confirmed count, and alert locally. Synchronize the cleared row to AWS. A new product requires a successful Register press. |
| R7 | Persist the row’s state and pending sync across restart. Apply cloud updates independently for each row and in revision order so that older or duplicate messages cannot undo a later Reset. |
| R8 | The dashboard shows each row’s product, confirmed count out of two, alert, and last sync time. AWS sends notifications for wrong-product placement and entry into confirmed low stock of one unit or fewer after registration. |
| R9 | With AWS enabled, A, B and C share the first completed verification JPEG and the next available verification at least 30 seconds after each periodic selection. Selection follows R3 and never triggers an extra check. D sends no photos. A, B and C also share the frame that produced a new misplaced or review-required alert, entry into confirmed low stock, or a new terminal camera error. Use one photo entry when a check qualifies for several reasons. |
| R10 | Publish photos from the device over its existing AWS IoT connection. Link the image to the accepted stock check and its capture time. Discard stale results after movement or Reset. If a qualifying check ends in a camera error with no usable JPEG, publish an event with the error and capture time. Inventory decisions and deliveries continue independently of photo uploads. |
| R11 | The authenticated dashboard shows the latest capture and its reason alongside each row’s inventory. An expandable history shows that row’s recent captures, including alert and error entries. Display an older photo with its own capture time if the latest entry has no usable JPEG. |
| R12 | Each capture is available for 24 hours from capture. At expiry, hide it from history and block direct JPEG retrieval. Delete expired capture data on the next successful scheduled cleanup run. |
| R13 | The physical ESP32 selects Test or Running at cold boot through Serial Monitor. Show the prompt after Wi-Fi connects or after 10 seconds. Accept `test-mode` or `run-mode` for 30 seconds and default to Running. A cold reboot starts a new selection. Wakes from deep sleep bypass this prompt. |
| R14 | Running restores the saved inventory and experiment A–D. Its experiment can change by serial command. Test starts the camera and AWS connection for manual captures without changing inventory. Running or Test is fixed until reboot. |
| R15 | The authenticated dashboard offers **Detect once** for a ready Test row. Each request returns the matching JPEG with detection rectangles, labels, confidence and inference time, or reports a failure. Keep Test results in their own 24-hour history. |

The project owner trains the three-item Edge Impulse model separately. The supplied Arduino export provides live camera observations in the row firmware and the CameraWebServer sketch. Deterministic observations exercise the row behavior in host tests and Wokwi. Validate camera accuracy on the physical shelf.

## Acceptance scenarios

| Scenario | Expected result |
| --- | --- |
| Register one supported item, add a second of the same kind, and remove both in sequence | Confirmed stock moves through 1, 2, 1, and 0. The row stays assigned. |
| Press Register with an empty row, two items, or an unavailable observation | The row stays unassigned and shows feedback. |
| Replace the assigned item with a supported different item of similar weight | A can identify the swap at its next check. B and C require a settled weight change, such as removal before replacement. D cannot distinguish equal masses. |
| Move items during a capture or provide inconsistent evidence | Discard the stale observation. Persistent uncertainty after the retry raises a review alert. A subsequent valid observation clears it. |
| Reset during a capture and while offline, then replay an earlier update after reconnecting | The capture cannot restore stock. AWS converges to the cleared row and ignores the stale update. A valid new registration creates a new assignment. |
| Restart an ESP32 with an unacknowledged update while another row is active | The first row restores and synchronizes its own state. The second row continues independently. |
| Observe stock and alerts from the dashboard | Each of the three rows shows the last confirmed state, alert, and cloud update time. |
| Wait 30 seconds after a periodic photo, then trigger the next verification | A can select its next scheduled scan. B and C wait for a stable weight change. C retains the interval across deep sleep. D performs no capture. |
| Take a product away and enter confirmed low stock, or trigger a misplaced or review-required alert | The row’s history shows the matching verification photo and reason. When the periodic update coincides with the alert, one history entry carries both reasons. |
| A verification ends with a camera error and lacks a usable JPEG | The latest entry explains the error. Any older displayed photo keeps its original timestamp. |
| Reset the row or move an item while an image is being evaluated | The invalidated evaluation produces no photo entry and cannot update inventory. |
| Disconnect the device, then reconnect with periodic and alert updates due | Local verification continues. A pending alert photo takes priority over a periodic photo, and stale pending photos are discarded. |
| View a photo just before and at its 24-hour expiry, including from a direct URL | Authenticated users can view it before expiry. At expiry the history and image routes stop returning it, the open dashboard clears it, and scheduled cleanup deletes the record. |
| Boot with Wi-Fi unavailable or let the prompt expire | The prompt appears after the Wi-Fi wait. The board defaults to Running after the selection window. It restores the saved experiment, with C paused after cold boot. |
| Choose Test, capture from the dashboard, then reboot into Running | Test shows the matching frame and detections. Running restores the saved inventory and A–D selection. Automatic checks follow the selected strategy. |
| Trigger a stable weight change while C sleeps | The board resumes Running without the startup menu. The main CPU confirms the change before starting the camera. |
| Replay a request, reboot during capture, or let the request expire | The board accepts at most one capture per request. The dashboard identifies the expired or superseded result. |
