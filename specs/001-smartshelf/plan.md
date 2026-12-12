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

## Row photo history

### Firmware and MQTT

- Reuse the current camera worker and the original JPEG that feeds FOMO. Pass the JPEG and capture time through the same capture token as the observation. Evaluate photo eligibility once the row controller accepts the result, including the outcome after a verification retry. Copy the JPEG into bounded PSRAM before returning the camera buffer. Release the copy after publication, replacement, or invalidation.
- Select the first completed stock check at least 30 seconds after the last selected periodic photo, starting with the first completed verification. Use the active strategy’s existing trigger and settling rules. In C retain the selector in RTC memory and compare time across wakes using the synchronized clock. D produces no photos. Also select captures on entry into `misplaced` or `review_required`, entry into confirmed low stock, or a new terminal camera error. Match the existing low-stock notification condition, including an initial registration that qualifies. Record multiple reasons in one entry when they share a frame. Repeated instances of the same active alert use the periodic capture cadence.
- Keep one pending photo event in RAM. Give alert or error events priority and replace pending events with newer events of equal priority. Discard pending events after two minutes. On entry to deep sleep C gives a queued photo the same network grace period as the inventory and drops any unsent photo on sleep. A failed write drops the photo and closes the partial MQTT packet by disconnecting the transport. Keep existing inventory publish and acknowledgement handling independent. Use a metadata-only error entry when capture fails or yields an unusable JPEG. Skip photo publishing until the device clock synchronizes. Allocate photo upload buffers only in physical camera builds with AWS credentials.
- Add outbound topic `smartshelf/<row_id>/photos`. Use the existing TLS MQTT session and an unretained QoS 0 publish. Cap the JPEG at 56 KiB and the metadata at 4 KiB so the packet fits the installed PubSubClient. Send UTF-8 JSON followed by a newline and the original JPEG bytes, if present. The JSON includes `schema_version` set to `1`, `capture_id`, `captured_at` as UTC epoch seconds, `revision`, `reasons`, `alert`, optional `error`, and `jpeg_bytes`. Use a unique 32-character lowercase hexadecimal capture ID. The reason list can include `periodic`, `misplaced`, `review_required`, `low_stock`, and `camera_error`. Read the row identifier from the topic.

### Ingestion and retention

- Grant each Thing permission to publish only to its own photo topic. Deploy that policy before flashing the photo-enabled firmware. Route binary messages to a photo Lambda through an AWS IoT rule that base64-encodes the payload. Validate the source row, version, timestamp, JPEG length, and message structure. Accept a clock lead of up to 60 seconds and reject captures at or past expiry. Use a conditional write so repeated messages never replace an accepted capture. [AWS IoT Core binary payloads](https://docs.aws.amazon.com/iot/latest/developerguide/binary-payloads.html)
- Store the metadata and optional JPEG in a dedicated DynamoDB item keyed by `row_id` and `photo_key`. Build `photo_key` from a zero-padded 10-digit capture timestamp, a hyphen, and the capture ID so a row’s entries sort by capture time. Derive `expires_at` from `captured_at + 86400` and enforce that deadline on every read. Keep photo items outside the inventory stream and notification workflow.
- Schedule a cleanup Lambda every minute using SAM `ScheduleV2`. Query each configured row’s expired key range and delete expired items in batches. A later run can finish outstanding deletions after a failure. Enable DynamoDB TTL as a fallback. [EventBridge Scheduler in AWS SAM](https://docs.aws.amazon.com/serverless-application-model/latest/developerguide/using-eventbridge-scheduler.html), [DynamoDB TTL](https://docs.aws.amazon.com/amazondynamodb/latest/developerguide/TTL.html)

### Read-only dashboard

| Route | Behavior |
| --- | --- |
| `GET /rows/{row_id}/photos` | Return unexpired capture metadata newest first, 20 entries at a time with a continuation cursor. Include capture time, expiry, reason, and image availability. |
| `GET /rows/{row_id}/photos/{photo_key}/image` | Serve the matching JPEG from the same HTTPS origin with `Cache-Control: no-store`. Return `404` for a missing or expired capture, an image requested under the wrong row, or an event without a JPEG. |

- Use the existing `viewer` authentication on both routes. Keep the dashboard’s inventory layout and refresh cadence. Add a small latest-photo panel and expandable **Last 24 hours** history to each row card. Label the trigger and capture time. Fetch a JPEG when its ID changes and clear a displayed entry when it expires. Keep older photos clearly timestamped when the latest capture reports an error.
