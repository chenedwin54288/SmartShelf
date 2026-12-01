#pragma once

// Copy to secrets.h and fill in your own values. Keep secrets.h local.
constexpr char WIFI_SSID[] = "your-2.4-GHz-network";
constexpr char WIFI_PASSWORD[] = "your-wifi-password";

// Device data endpoint hostname only, without a scheme, port, or path.
constexpr char AWS_IOT_ENDPOINT[] = "your-prefix-ats.iot.your-region.amazonaws.com";
constexpr char AWS_THING_NAME[] = "smartshelf-xiao";

// Replace the placeholder text with the complete files, including PEM markers.
constexpr char AWS_ROOT_CA[] = R"PEM(Paste AmazonRootCA1.pem here)PEM";
constexpr char AWS_DEVICE_CERT[] = R"PEM(Paste the device certificate here)PEM";
constexpr char AWS_DEVICE_PRIVATE_KEY[] = R"PEM(Paste the device private key here)PEM";
