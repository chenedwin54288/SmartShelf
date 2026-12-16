# SmartShelf AWS stack

Deploy the stack in the same region as the devices’ AWS IoT Core endpoint. The current SmartShelf deployment uses Stockholm (`eu-north-1`).

## 1. Install the CLI tools on Ubuntu or WSL

These commands use the `x86_64` installers. Check your architecture with `uname -m`. For ARM64 or another operating system, choose the matching installers in the AWS guides. [AWS CLI installation](https://docs.aws.amazon.com/cli/latest/userguide/getting-started-install.html) · [AWS SAM CLI installation](https://docs.aws.amazon.com/serverless-application-model/latest/developerguide/install-sam-cli.html)

### AWS CLI v2

The `aws` command signs in to your AWS account and looks up resources such as the IoT endpoint and CloudFormation stack outputs.

1. Install the download and extraction tools.

   ```sh
   sudo apt update
   sudo apt install curl unzip
   ```

2. Download and extract the installer in a temporary directory.

   ```sh
   aws_cli_install_dir=$(mktemp -d)
   cd "$aws_cli_install_dir"
   curl -fL https://awscli.amazonaws.com/awscli-exe-linux-x86_64.zip -o awscliv2.zip
   unzip awscliv2.zip
   ```

3. Install the CLI and check that the output starts with `aws-cli/2.`.

   ```sh
   sudo ./aws/install
   aws --version
   ```

### AWS SAM CLI

The `sam` command validates the template, builds the Lambda packages, and deploys the stack through CloudFormation.

1. Download and extract the official SAM CLI release in a temporary directory.

   ```sh
   sam_cli_install_dir=$(mktemp -d)
   cd "$sam_cli_install_dir"
   curl -fL https://github.com/aws/aws-sam-cli/releases/latest/download/aws-sam-cli-linux-x86_64.zip -o aws-sam-cli.zip
   unzip aws-sam-cli.zip -d sam-installation
   ```

2. Install SAM and check that it prints `SAM CLI, version` followed by a version number.

   ```sh
   sudo ./sam-installation/install
   sam --version
   ```

## 2. Sign in to AWS

Run `aws login --region eu-north-1` and finish signing in through the browser. If WSL cannot open a browser, add `--remote` and follow the instructions printed in the terminal. [AWS CLI sign-in](https://docs.aws.amazon.com/cli/latest/userguide/cli-configure-sign-in.html)

Check that the CLI shows the account where you want to deploy SmartShelf.

```sh
aws sts get-caller-identity --region eu-north-1
```

## 3. Deploy the stack

From the repository root, enter `cloud/` and look up your account’s AWS IoT Data-ATS hostname.

```sh
cd cloud
aws iot describe-endpoint --endpoint-type iot:Data-ATS --region eu-north-1 --query endpointAddress --output text
```

Validate `template.yaml`, build the Lambda packages, and start guided deployment.

```sh
sam validate --lint --region eu-north-1
sam build
sam deploy --guided --region eu-north-1
```

Enter these values when prompted.

| Prompt | Value |
| --- | --- |
| Stack Name | `smartshelf` |
| AWS Region | `eu-north-1` |
| `IoTDataEndpoint` | The hostname printed by `aws iot describe-endpoint` |
| `DashboardPassword` | A unique password of at least 24 characters |
| Allow SAM CLI IAM role creation | `Y` |

If SAM asks `Dashboard has no authentication. Is this okay?`, answer `y` for this template. The dashboard Lambda checks the credentials for both the page and the API. If SAM asks to confirm the change set, review it and approve it to start deployment. Choose `n` at **Save arguments to configuration file** to keep the dashboard password out of `samconfig.toml`. [SAM guided deployment](https://docs.aws.amazon.com/serverless-application-model/latest/developerguide/sam-cli-command-reference-sam-deploy.html)

## 4. Connect the boards and set up email alerts

1. In AWS IoT Core, create a Thing named `row-1`, `row-2`, or `row-3` for each board you use. Create and activate a separate device certificate for each board.
2. Attach each certificate to its matching Thing and to the IoT policy listed in the stack’s `RowPolicyName` output. Configure the Thing name, endpoint, and certificate files in the board’s local `secrets.h`. [Firmware configuration](../SmartShelfRow/README.md#optional-aws-sync)
3. For email alerts, create an email subscription to the SNS topic listed in `AlertsTopicArn` and confirm it using the link in the message from AWS.

## 5. Open the dashboard

In the AWS console, select **Stockholm (`eu-north-1`)**, open **CloudFormation → Stacks → smartshelf**, and select **Outputs**. Open the `DashboardUrl` value. [CloudFormation stack outputs](https://docs.aws.amazon.com/AWSCloudFormation/latest/UserGuide/outputs-section-structure.html)

You can also print the URL from the terminal.

```sh
aws cloudformation describe-stacks --stack-name smartshelf --region eu-north-1 \
  --query 'Stacks[0].Outputs[?OutputKey==`DashboardUrl`].OutputValue | [0]' --output text
```

Sign in as `viewer` and enter the password you set as `DashboardPassword`. The **Running** view refreshes every 30 seconds. Open **Last 24 hours** on a row card to see its capture history.

For a manual camera check, cold boot a board and send `test-mode` at its Serial prompt. Open **Test**, select the board’s row, and click **Detect once** when its camera is ready. The dashboard draws FOMO detections over the JPEG from that request. It shows the confidence for each detection and the model’s inference time. Earlier Test captures are available under **Last 24 hours**. The dashboard tabs only change what you see in the browser. Use the board’s startup menu to resume Running. [Firmware startup guide](../SmartShelfRow/README.md#choose-a-mode-on-startup)

## How the AWS stack works

```mermaid
flowchart LR
    Row[ESP32 row] -->|MQTT snapshot| IoT[AWS IoT Core]
    IoT -->|IoT rule| Ingest[Ingest Lambda]
    Ingest -->|Save revision| Inventory[(DynamoDB)]
    Ingest -->|Publish acknowledgement| IoT
    IoT -->|MQTT acknowledgement| Row
    Inventory -->|DynamoDB Stream| Notify[Notification Lambda]
    Notify --> Alerts[SNS email alerts]
    Browser -->|HTTPS| Api[API Gateway]
    Api --> Dashboard[Dashboard Lambda]
    Dashboard -->|Read current rows| Inventory
```

### Device protocol and inventory writes

Each ESP32 connects to AWS IoT Core using MQTT over mutual TLS on port `8883`. It checks the AWS server certificate against its root CA and authenticates with its own device certificate and private key. The IoT policy binds its MQTT client ID and topics to its Thing name. [AWS IoT device protocols](https://docs.aws.amazon.com/iot/latest/developerguide/protocols.html)

When inventory changes, the device saves its latest row snapshot locally and publishes the full state as JSON to `smartshelf/<row_id>/events`. For example, `row-1` could send this snapshot to `smartshelf/row-1/events`.

```json
{
  "schema_version": 1,
  "row_id": "row-1",
  "revision": 7,
  "product": "cake",
  "count": 1,
  "alert": "none"
}
```

The IoT rule routes `smartshelf/+/events` to the ingest Lambda. The Lambda validates the snapshot and checks that its `row_id` agrees with the topic. DynamoDB applies only newer revisions and writes the current row and a history entry in one transaction.

After a write succeeds or DynamoDB confirms the revision is already stored or superseded, the Lambda publishes the incoming revision as decimal text on `smartshelf/<row_id>/ack`. For the example above, the reply is `7` on `smartshelf/row-1/ack`. The board retries until it receives an acknowledgement for the revision it sent. Duplicate messages leave the current row and history intact. If inventory changes several times while the device is offline, it sends the latest snapshot when it reconnects.

### Row photos and retention

Deploy the updated stack before flashing photo-enabled firmware so the Thing policy permits the device to publish to `smartshelf/<row_id>/photos`. The ESP32 uses its existing MQTT connection to send the capture metadata and the JPEG used for inference. An IoT rule passes the binary payload to the photo ingest Lambda, which stores the capture in a dedicated DynamoDB table. The topic identifies the row, and a duplicate delivery preserves the original record. [AWS IoT Core binary payloads](https://docs.aws.amazon.com/iot/latest/developerguide/binary-payloads.html)

| Route | Response |
| --- | --- |
| `GET /rows/{row_id}/photos` | Up to 20 captures, newest first. Use `next_cursor` as the next request’s `cursor` query parameter. Each entry includes its photo key, capture and expiry times, reasons, and image availability. |
| `GET /rows/{row_id}/photos/{photo_key}/image` | The matching JPEG for an unexpired capture. |

Both routes use the dashboard’s `viewer` login. A capture expires 24 hours after the ESP32 took it. The API stops serving it at expiry, even if the scheduled deletion has yet to run. A cleanup Lambda runs every minute to delete expired records and retries pending deletions in later runs. DynamoDB TTL provides a fallback. [EventBridge Scheduler in AWS SAM](https://docs.aws.amazon.com/serverless-application-model/latest/developerguide/using-eventbridge-scheduler.html), [DynamoDB TTL](https://docs.aws.amazon.com/amazondynamodb/latest/developerguide/TTL.html)

To verify a deployed row, select `run-mode` at cold boot, register a product in mode B, start monitoring and remove it. Let the scale settle for the first weight-triggered check. Compare the image and capture time with the physical shelf. Trigger a wrong-product alert and open the matching entry in **Last 24 hours**. Save a capture’s key for the retention check and verify that its image route returns `404` at expiry and the scheduled cleanup removes the DynamoDB record.

### Manual detection protocol

The board uses the same MQTT connection and device certificate for Test. Deploy the AWS update before flashing the firmware so the IoT policy for each row includes the additional topics.

| MQTT topic | Purpose |
| --- | --- |
| `smartshelf/<row_id>/mode` | The board reports its boot ID, mode, and Test camera readiness after connecting and every 30 seconds. A report expires from the dashboard’s online view after 75 seconds. The timer runs only while connected. A sleeping C row can appear offline until its next wake. |
| `smartshelf/<row_id>/detect/request` | The Dashboard Lambda sends a request to the selected row at QoS 1. The JSON includes its boot ID, a unique request ID, a sequence number, and a 30-second deadline. |
| `smartshelf/<row_id>/detect/result` | The board sends metadata and the JPEG from the same frame used by the model. Metadata includes the model dimensions, boxes, confidence scores, and inference time. |

The authenticated dashboard starts a request with `POST /rows/{row_id}/tests` and checks progress with `GET /rows/{row_id}/tests/{request_id}`. DynamoDB admits one outstanding request per row. The firmware rejects stale and duplicate commands. The detection Lambda saves the completed request and its photo together. Test photos use the same 24-hour cutoff and cleanup as Running photos, and the photo routes use `?kind=test` to read their separate history. The Test path has no inventory writes.

For a pilot, run one board in Test mode and capture a frame with products in both positions. Compare the image, boxes, and scores, then check that its confirmed count and last inventory update are unchanged. Reboot into Running, verify the saved assignment, and check that the dashboard disables Detect once on that board.

### Email alerts and dashboard reads

DynamoDB Streams passes changes to current rows to the notification Lambda. It publishes to SNS when a row first reports `misplaced` or an assigned product enters low stock at one unit or fewer. SNS delivers the message to confirmed subscribers. A Lambda retry can repeat an email.

API Gateway routes `GET /` to the dashboard page and `GET /rows` to its read-only JSON API. The dashboard Lambda checks the shared HTTP Basic credentials over HTTPS and reads the latest confirmed state for each row from DynamoDB. The browser polls `GET /rows` every 30 seconds.
