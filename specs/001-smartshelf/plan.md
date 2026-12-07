# SmartShelf implementation plan

## Firmware

- Develop a separate `SmartShelfRow` sketch. Use the existing camera and AWS sketches as references. Verify the XIAO pin map against the camera, then document wiring and the calibration procedure.
- Implement a row controller with a clock, input events, and an observation interface. Each observation carries the stable net weight and a camera result containing detected labels or an unavailable result. Bench mode injects observations through Serial and has its own build setting. The normal build treats an unavailable camera as a failed observation.
- Start with a 500 ms stable window, a further 500 ms hands-off delay, and one retry after 1 second. Treat these as bench defaults and tune the stability and unit-weight tolerances from measured readings. Restart settling if movement occurs during a check. Debounce both buttons and process Reset before other pending input. Use an operation generation to reject late camera results after movement or Reset.
- Store the assignment, unit weight, confirmed count, alert, revision and pending snapshot together in NVS. Keep physical scale calibration across Reset. A reboot restores the last confirmed state and schedules an initial verification for an assigned row.

## AWS and dashboard

- Give each device a dedicated AWS IoT thing, certificate and row ID (`row-1`, `row-2`, or `row-3`). Use `smartshelf/<row_id>/events` and `smartshelf/<row_id>/ack`, and scope each device’s permissions to its own client ID and topics.
- Publish full row snapshots with `schema_version`, `row_id`, `revision`, `product`, `count`, and `alert`. Increment the revision for confirmed changes, alert transitions, registration, and Reset. A Reset snapshot carries a null product, zero count, and no alert.
- Use an AWS IoT rule and Lambda to conditionally apply newer revisions in DynamoDB and record accepted changes. Acknowledge the accepted or already superseded revision after the database operation. Snapshot retries are safe. Keep the latest pending snapshot on the device until AWS acknowledges that revision or a newer one. When several changes happen offline, AWS receives the latest state and the cloud history may omit intermediate offline changes.
- Add SNS delivery when a row enters wrong-product or low-stock status. Serve the read-only `GET /rows` API and dashboard on the same HTTPS endpoint with a shared viewer login. Report the time AWS last accepted a new snapshot for each row.

## Model handoff

Integrate the project owner’s Edge Impulse Arduino export behind the observation interface after the shelf workflow has been verified with fixtures. Validate that the supplied model identifies the three supported labels and counts both positions reliably. Commission all three rows with the supplied model after one physical row passes the acceptance checks.
