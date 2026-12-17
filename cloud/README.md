# SmartShelf AWS stack

Use this guide after verifying one row locally. Deploy in the same region as your AWS IoT Core endpoint. The examples use Stockholm (`eu-north-1`), the team’s deployment region. [Local setup](../README.md#set-up-a-physical-row)

[Install the tools](#1-install-the-cli-tools-on-ubuntu-or-wsl) · [Deploy](#3-deploy-the-stack) · [Connect a device](#4-connect-the-boards-and-set-up-email-alerts) · [Open the dashboard](#5-open-the-dashboard) · [Protocol reference](#how-the-aws-stack-works)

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

From a clean checkout, validate the source template, build the six Lambda packages, and deploy the template produced by that build.

```sh
sam validate --lint --template-file template.yaml --region eu-north-1
sam build --template-file template.yaml
sam deploy --guided --template-file .aws-sam/build/template.yaml --region eu-north-1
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
2. Attach each certificate to its matching Thing and to the IoT policy listed in the stack’s `RowPolicyName` output. Copy `secrets.example.h` to `secrets.h` inside the row sketch folder. Fill in your Wi-Fi settings, matching Thing name, AWS IoT endpoint, root CA, device certificate, and private key. Keep this file local. [Firmware configuration](../SmartShelfRow/README.md#optional-aws-sync)
3. For email alerts, create an email subscription to the SNS topic listed in `AlertsTopicArn` and confirm it using the link in the message from AWS.

### Replace a board or erase flash

For a new or freshly erased board, use a fresh stack or a row ID that has never sent inventory to the target stack. Pick one of `row-1`, `row-2`, or `row-3` and provision that identity and its certificate as above. Use DHCP for `row-3`. After registration, confirm that the product, count, and last update time change on the dashboard.

The normal **Reset** button clears the assignment and advances the saved revision. Erasing flash restarts revisions from the beginning. If the same row ID already has a higher revision in DynamoDB, AWS can acknowledge the incoming revision as superseded while retaining the previous inventory. Choose a fresh stack if all three row IDs have been used.

## 5. Open the dashboard

In the AWS console, select **Stockholm (`eu-north-1`)**, open **CloudFormation → Stacks → smartshelf**, and select **Outputs**. Open the `DashboardUrl` value. [CloudFormation stack outputs](https://docs.aws.amazon.com/AWSCloudFormation/latest/UserGuide/outputs-section-structure.html)

You can also print the URL from the terminal.

```sh
aws cloudformation describe-stacks --stack-name smartshelf --region eu-north-1 \
  --query 'Stacks[0].Outputs[?OutputKey==`DashboardUrl`].OutputValue | [0]' --output text
```

Sign in as `viewer` and enter the password you set as `DashboardPassword`. The **Running** view refreshes every 30 seconds. Open **Last 24 hours** on a row card to see its capture history.

For a manual camera check, reboot a board and send `test-mode` at its Serial prompt. Open **Test**, select the board’s row, and click **Detect once** when its camera is ready. The dashboard draws FOMO detections over the JPEG from that request. It shows the confidence for each detection and the model’s inference time. Earlier Test captures are available under **Last 24 hours**. The dashboard tabs only change what you see in the browser. Use the board’s startup menu to resume Running. [Firmware startup guide](../SmartShelfRow/README.md#choose-a-mode-on-startup)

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

After a write succeeds or DynamoDB confirms the revision is already stored or superseded, the Lambda publishes the incoming revision as decimal text on `smartshelf/<row_id>/ack`. For the example above, the reply is `7` on `smartshelf/row-1/ack`. Duplicate messages leave the current row and history intact.

After a weight wake, the board verifies stock while the network task reconnects. It offers its latest saved snapshot again and retries pending deliveries while awake. With AWS enabled, a stable row goes back to sleep after the latest inventory revision and all queued Running photos have been acknowledged. The photo acknowledgment identifies the capture separately. [Running mode state machine](../SmartShelfRow/README.md#state-machine)

### Row photos and retention

The ESP32 publishes the capture metadata and inference JPEG to `smartshelf/<row_id>/photos`. An IoT rule passes the binary message and the source row from the topic to `PhotoIngest`. [AWS IoT Core binary payloads](https://docs.aws.amazon.com/iot/latest/developerguide/binary-payloads.html)

After DynamoDB stores the capture, `PhotoIngest` sends one QoS 1 acknowledgement. The capture ID is 32 lowercase hexadecimal characters. The payload is plain ASCII without JSON quotes or a newline.

| Capture metadata | Reply topic | Payload |
| --- | --- | --- |
| `ack_channel` absent | `smartshelf/<row_id>/photo-ack` | `<capture_id>` |
| `"ack_channel":"shared"` | `smartshelf/<row_id>/ack` | `photo:<capture_id>` |

The shared option works with a device policy that already allows the inventory ACK topic. Both routes require the updated Lambda code, its `IOT_ENDPOINT` environment variable and its `iot:Publish` permissions from `template.yaml`. Devices can receive replies only for their own Thing. Inventory replies remain decimal revision numbers. Older firmware can keep publishing captures without listening for photo replies.

When a reply is lost, resend the same capture ID, timestamp, metadata and JPEG. A conditional write preserves the original record and its 24-hour expiry. DynamoDB returns the existing item on a key collision, and the Lambda replies again only if all stored fields and JPEG bytes match. Invalid messages, conflicting captures and failed writes receive no reply. For a capture with a camera error and no JPEG, the reply confirms storage of the error record.

| Route | Response |
| --- | --- |
| `GET /rows/{row_id}/photos` | Up to 20 captures, newest first. Use `next_cursor` as the next request’s `cursor` query parameter. Each entry includes its photo key, capture and expiry times, reasons, and image availability. |
| `GET /rows/{row_id}/photos/{photo_key}/image` | The matching JPEG for an unexpired capture. |

Both routes use the dashboard’s `viewer` login. A capture expires 24 hours after the ESP32 took it. The API stops serving it at expiry, even if the scheduled deletion has yet to run. A cleanup Lambda runs every minute to delete expired records and retries pending deletions in later runs. DynamoDB TTL provides a fallback. [EventBridge Scheduler in AWS SAM](https://docs.aws.amazon.com/serverless-application-model/latest/developerguide/using-eventbridge-scheduler.html), [DynamoDB TTL](https://docs.aws.amazon.com/amazondynamodb/latest/developerguide/TTL.html)

Running firmware sends the check's JPEG on entry into `misplaced`, `review_required`, or confirmed low stock. To verify delivery, start with an empty registered row, then place a different product on it. Check the board's serial log for a matching photo acknowledgement and open the `misplaced` entry in **Running → Last 24 hours**. A retry of the same capture should leave one entry. Check that its image route returns `404` at expiry and that scheduled cleanup removes the record.

### Update an existing stack for photo acknowledgements

The stack owner needs AWS CLI access to the existing deployment. A dashboard viewer can check stored images only. The steps below target the existing `smartshelf` stack in Stockholm and preserve its current password and IoT endpoint. Verify the account and dashboard URL first. Use a clean build directory to avoid any cached SAM build or saved parameter overrides in the checkout.

From the repository root, use Bash with Python 3.12, AWS CLI and SAM CLI installed. Sign in as described in section 2, then check the deployment target.

```bash
export AWS_REGION=eu-north-1
export AWS_DEFAULT_REGION="$AWS_REGION"
aws sts get-caller-identity
aws cloudformation describe-stacks --stack-name smartshelf \
  --query 'Stacks[0].Outputs[?OutputKey==`DashboardUrl`].OutputValue | [0]' --output text
```

After confirming that the account and URL belong to the intended shelf, upload the packaged code and **prepare a change set for review**. This step does not execute the stack update.

```bash
stage=$(mktemp -d)
cp -R cloud/src cloud/template.yaml "$stage/"
change="photo-ack-$(date +%Y%m%d%H%M%S)"
(
  set -eu
  cd "$stage"
  sam validate --lint --template-file template.yaml
  sam build --template-file template.yaml
  sam package --template-file .aws-sam/build/template.yaml --resolve-s3 \
    --s3-prefix smartshelf --output-template-file packaged.yaml
  aws cloudformation create-change-set --stack-name smartshelf \
    --change-set-name "$change" --change-set-type UPDATE --capabilities CAPABILITY_IAM \
    --template-body file://packaged.yaml --parameters \
    ParameterKey=IoTDataEndpoint,UsePreviousValue=true \
    ParameterKey=DashboardPassword,UsePreviousValue=true
  aws cloudformation wait change-set-create-complete --stack-name smartshelf --change-set-name "$change"
  aws cloudformation describe-change-set --stack-name smartshelf --change-set-name "$change" \
    --query 'Changes[].ResourceChange.[Action,LogicalResourceId,Replacement]' --output table
)
```

Review the changes to `PhotoIngest`, its role and the existing row policy. The Lambda functions share a source directory, so packaging can change other function code references. Investigate unexpected replacements, deletions or changes to the API, inventory and photo tables before executing. After review, run the following in the same shell.

```bash
aws cloudformation execute-change-set --stack-name smartshelf --change-set-name "$change"
aws cloudformation wait stack-update-complete --stack-name smartshelf
```

Verify the [wrong-product test](../SmartShelfRow/README.md#photo-delivery-in-running-mode) on one row. A board already using the shared ACK channel needs no further upload.

### Manual detection protocol

The board uses the same MQTT connection and device certificate for Test. Deploy the AWS update before flashing the firmware so the IoT policy for each row includes the additional topics.

| MQTT topic | Purpose |
| --- | --- |
| `smartshelf/<row_id>/mode` | The board reports its boot ID, mode, and Test camera readiness after connecting and every 30 seconds. A report expires from the dashboard’s online view after 75 seconds. |
| `smartshelf/<row_id>/detect/request` | The Dashboard Lambda sends a request to the selected row at QoS 1. The JSON includes its boot ID, a unique request ID, a sequence number, and a 30-second deadline. |
| `smartshelf/<row_id>/detect/result` | The board sends metadata and the JPEG from the same frame used by the model. Metadata includes the model dimensions, boxes, confidence scores, and inference time. |

The authenticated dashboard starts a request with `POST /rows/{row_id}/tests` and checks progress with `GET /rows/{row_id}/tests/{request_id}`. DynamoDB admits one outstanding request per row. The firmware rejects stale and duplicate commands. The detection Lambda saves the completed request and its photo together. Test photos use the same 24-hour cutoff and cleanup as Running photos, and the photo routes use `?kind=test` to read their separate history. The Test path has no inventory writes.

For a pilot, run one board in Test mode and capture a frame with products in both positions. Compare the image, boxes, and scores, then check that its confirmed count and last inventory update are unchanged. Reboot into Running, verify the saved assignment, and check that the dashboard disables Detect once on that board.

### Email alerts and dashboard reads

DynamoDB Streams passes changes to current rows to the notification Lambda. It publishes to SNS when a row first reports `misplaced` or an assigned product enters low stock at one unit or fewer. SNS delivers the message to confirmed subscribers. A Lambda retry can repeat an email.

API Gateway routes `GET /` to the dashboard page and `GET /rows` to its read-only JSON API. The dashboard Lambda checks the shared HTTP Basic credentials over HTTPS and reads the latest confirmed state for each row from DynamoDB. The browser polls `GET /rows` every 30 seconds.
