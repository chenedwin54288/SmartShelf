# SmartShelf AWS IoT setup

[SmartShelfAwsIoT.ino](SmartShelfAwsIoT.ino) is a standalone connection test for the XIAO ESP32-S3 Sense. It uses MQTT over TLS on port **8883** and publishes `{"status":"online"}` to **`smartshelf/telemetry`** when it connects and every 30 seconds afterward.

## 1. Prepare Arduino IDE

- Connect the XIAO with a USB-C data cable. Use a **2.4 GHz Wi-Fi network** with internet access.
- Install **esp32 by Espressif Systems** in Boards Manager and **PubSubClient** by Nick O’Leary in Library Manager.
- Open `SmartShelfAwsIoT.ino`, select **XIAO_ESP32S3**, and choose the board’s USB serial port.

## 2. Register the ESP32 in AWS IoT Core

Select **Europe (Stockholm)** (`eu-north-1`) in the AWS console for the current SmartShelf setup. Create one Thing and one device certificate per board. Start with `smartshelf-01`, then repeat for `smartshelf-02` and `smartshelf-03` when those boards are ready.

1. Under **Security → Policies**, create a separate policy for each board using [iot-policy.example.json](iot-policy.example.json) as the starting point. Use your AWS account ID in both ARNs and the board’s exact Thing name in the `iot:Connect` ARN. The `iot:Publish` ARN ends in `topic/smartshelf/telemetry` for all three boards. If you’re editing a policy, save the new version as active.
2. Under **All devices → Things → Create things**, choose **Create single thing** and enter the board’s name.
3. Generate a device certificate, make sure it is **Active**, and attach the policy to that certificate. Download the **device certificate**, its **matching private key**, and **Amazon Root CA 1** before leaving the download screen.

The three boards can share the endpoint and root CA. Each board needs its own certificate, private key, and MQTT client ID. The sketch uses `AWS_THING_NAME` as its client ID. [AWS guide to creating a Thing, policy, and certificate](https://docs.aws.amazon.com/iot/latest/developerguide/create-iot-resources.html)

## 3. Find the device data endpoint

In the AWS IoT Core sidebar, scroll up to **Connect → Domain configurations** (**接続 → ドメイン設定**). Find **`iot:Data-ATS`** and copy its **Domain name** (**ドメイン名**). For Stockholm, the hostname looks like `your-prefix-ats.iot.eu-north-1.amazonaws.com`. [AWS guide in Japanese](https://docs.aws.amazon.com/ja_jp/iot/latest/developerguide/iot-quick-start-test-connection.html)

You can also retrieve the hostname from AWS CloudShell with this command.

```sh
aws iot describe-endpoint --endpoint-type iot:Data-ATS --region eu-north-1 --query endpointAddress --output text
```

## 4. Create your local `secrets.h`

Copy [secrets.example.h](secrets.example.h) to **`secrets.h`** beside `SmartShelfAwsIoT.ino` and fill in the values for the board you’re about to upload to.

| Field | What to enter |
| --- | --- |
| `WIFI_SSID` and `WIFI_PASSWORD` | Your 2.4 GHz Wi-Fi network name and password |
| `AWS_IOT_ENDPOINT` | The hostname from `iot:Data-ATS`, without `https://`, a port, or a path |
| `AWS_THING_NAME` | The exact Thing name, such as `smartshelf-01`. It must match the final `client/` segment of the `iot:Connect` ARN. |
| `AWS_ROOT_CA` | The full contents of `AmazonRootCA1.pem` |
| `AWS_DEVICE_CERT` | The full contents of this board’s device certificate file |
| `AWS_DEVICE_PRIVATE_KEY` | The full contents of the matching private key file |

Paste each PEM file’s **text** between the template’s `R"PEM(` and `)PEM"` delimiters, including the `-----BEGIN ...-----` and `-----END ...-----` lines. Keep the completed `secrets.h` and downloaded private keys local. The folder’s `.gitignore` covers `secrets.h` and files ending in `.pem`, `.crt`, or `.key`.

## 5. Upload and confirm delivery

1. In Stockholm’s AWS IoT Core console, open **Test → MQTT test client** (**テスト → MQTT テストクライアント**) and subscribe to `smartshelf/telemetry`. [AWS MQTT test client guide](https://docs.aws.amazon.com/iot/latest/developerguide/view-mqtt-messages.html)
2. Upload the sketch and open Serial Monitor at **115200 baud**. Wait for Wi-Fi, clock sync, and `MQTT connected`.
3. Confirm that the console receives `{"status":"online"}`. Start by testing each board separately so you can tell which board’s message arrived.

## Troubleshooting

| Symptom | What to check |
| --- | --- |
| `secrets.h: No such file or directory` | Create `secrets.h` in the sketch folder and check the filename, including the final `s`. |
| `PubSubClient.h: No such file or directory` | Install PubSubClient in Arduino Library Manager. |
| `Waiting for Wi-Fi` | Check the Wi-Fi credentials and use a 2.4 GHz network. |
| `Still waiting for time sync` | Check that the network allows internet access and NTP. The sketch needs a valid clock for TLS. |
| `MQTT connect failed (state -2)` | Verify `AWS_IOT_ENDPOINT` first. A value beginning with `arn:aws:iot:` is a resource identifier and cannot be resolved as a hostname. Then check TCP port 8883, the root CA, and the device certificate and key. |
| MQTT connects but the test client shows no message | Check the console region and exact topic. Confirm that the active policy attached to the device certificate allows `iot:Publish` on `topic/smartshelf/telemetry`. |
| A board disconnects when another one comes online | Check that the boards have different `AWS_THING_NAME` values and that each certificate’s policy permits its own client ID. |
