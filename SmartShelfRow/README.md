# SmartShelf row firmware

Open `SmartShelfRow.ino` in Arduino IDE. Select **XIAO_ESP32S3** from the Espressif ESP32 boards package, enable **USB CDC On Boot**, and install **HX711 Arduino Library** by Bogdan Necula. Open Serial Monitor at 115200 baud with a newline line ending.

## Wiring

| Connection | XIAO ESP32-S3 Sense pin |
| --- | --- |
| HX711 DOUT | D0 / GPIO1 |
| HX711 SCK | D1 / GPIO2 |
| Register button to GND | D3 / GPIO4 |
| Reset button to GND | D4 / GPIO5 |
| HX711 power and ground | 3V3 and GND, using a 3.3 V compatible module |

Use momentary, normally open buttons. The sketch enables the internal pull-ups. Connect the load cell to the HX711 excitation and signal inputs according to its wiring diagram. Verify that the HX711 digital output is safe for 3.3 V GPIO. The selected header pins are separate from the Sense camera bus. [Seeed pin map](https://wiki.seeedstudio.com/xiao_esp32s3_pin_multiplexing/)

## Calibrate an empty row

1. Leave the entire platform empty and still. Send `t` and wait for the tare confirmation.
2. Place a known reference mass, for example 200 g, and send `c 200`.
3. Remove the mass and check that the readings are close to zero. Move the reference mass between the two positions and check both readings for agreement.
4. Press each button. Confirm one Serial message per press. Restart the board with an empty platform and verify that the saved calibration still gives a near-zero reading.

## Exercise the workflow before model integration

Set `SMARTSHELF_BENCH` to `1` in the sketch for a bench build. Change the simulated camera result with `vision Apple`, `vision Apple|Apple`, `vision empty`, or `vision unavailable`. Then use physical weights and buttons as normal. The default build treats camera observations as unavailable until the model is integrated.

Bench thresholds start at 2 g stability, 5 g movement or empty tolerance, a 20 g minimum unit mass, and a 15% tolerance around expected stock weight. Tune them with the installed scale and actual products.

## Enable AWS sync

Install **PubSubClient** and create `secrets.h` locally from `secrets.example.h`. Set `ROW_ID` to the board’s IoT thing name, using `row-1`, `row-2`, or `row-3`. Enter the AWS IoT data endpoint hostname and this board’s certificate and private key. The sketch builds without the credentials file for local bench work.

The device saves each new snapshot before publishing. It retries the newest saved snapshot until AWS replies on the row’s acknowledgement topic. After restart it resends the saved snapshot so a lost acknowledgement is safe.
