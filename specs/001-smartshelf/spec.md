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
| R6 | Reset takes effect in any row state. Cancel the active operation and clear the row’s assignment, unit weight, confirmed count, and alert locally. Synchronize the cleared row to AWS. A new product requires a successful Register press. |
| R7 | Persist the row’s state and pending sync across restart. Apply cloud updates independently for each row and in revision order so that older or duplicate messages cannot undo a later Reset. |
| R8 | The dashboard shows each row’s product, confirmed count out of two, alert, and last sync time. AWS sends notifications for wrong-product placement and entry into confirmed low stock of one unit or fewer after registration. |

The project owner trains the three-item Edge Impulse model separately. The supplied Arduino export provides live camera observations in the row firmware and the CameraWebServer sketch. Deterministic observations exercise the row behavior in host tests and bench mode. Validate camera accuracy on the physical shelf.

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
