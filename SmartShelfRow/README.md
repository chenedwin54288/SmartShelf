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

Use momentary, normally open buttons. The sketch enables the internal pull-ups. Connect the **10 kg load cell** to the HX711 excitation and signal inputs according to its wiring diagram. The 10 kg rating applies to the total load, including the platform. Verify that the HX711 digital output is safe for 3.3 V GPIO. The selected header pins are separate from the Sense camera bus. [Seeed pin map](https://wiki.seeedstudio.com/xiao_esp32s3_pin_multiplexing/)

## Calibrate an empty row

1. Leave the entire platform empty and still. Send `t` and wait for the tare confirmation.
2. Place a known reference mass, for example 200 g, and send `c 200`.
3. Remove the mass and check that the readings are close to zero. Move the reference mass between the two positions and check both readings for agreement.
4. Press each button. Confirm one Serial message per press. Restart the board with an empty platform and verify that the saved calibration still gives a near-zero reading.

## Exercise the workflow before model integration

Set `SMARTSHELF_BENCH` to `1` in the sketch for a bench build. Change the simulated camera result with `vision Apple`, `vision Apple|Apple`, `vision empty`, or `vision unavailable`. Then use physical weights and buttons as normal. The default build treats camera observations as unavailable until the model is integrated.

Bench thresholds start at 2 g stability, 5 g movement or empty tolerance, a 20 g minimum unit mass, and a 15% tolerance around expected stock weight. Tune them with the installed scale and actual products.

### One-row bench check

After calibration, use a known weight of at least 20 g to represent one Apple. Use two equal weights to test both positions. Set each simulated observation before changing the load or pressing Register.

| Action | Serial Monitor result after the platform settles |
| --- | --- |
| Press Reset with the platform empty. | `Product unassigned \| Count 0 \| Alert none` |
| Send `vision Apple`, place one weight, and press Register. | `Product Apple \| Count 1 \| Alert none` |
| Send `vision Apple\|Apple` and add the second weight. | `Product Apple \| Count 2 \| Alert none` |
| Send `vision Apple` and remove one weight. | `Product Apple \| Count 1 \| Alert none` |
| Send `vision Orange` and leave the same weight in place. | `Product Apple \| Count 1 \| Alert misplaced` on the next 30-second check. |
| Send `vision empty` and remove the last weight. | `Product Apple \| Count 0 \| Alert none` |

Power-cycle the board and press Register with the platform empty. The row should retain its Apple assignment and print `Reset the row before registering a new item`. Press Reset to clear the assignment and finish the bench check.

## Simulate the row in Wokwi

The [SmartShelf circuit](diagram.json) adapts the [reference ESP32 and HX711 project](https://wokwi.com/projects/376345342186724353) to the XIAO ESP32-S3 and adds Register and Reset buttons. Wokwi offers 5 kg and 50 kg load-cell models. This circuit uses the 5 kg model for the 0–400 g bench scenario. Use the physical 10 kg cell for final calibration and sensitivity testing. The virtual HX711 uses Wokwi’s 5 V pin. Follow the 3.3 V-compatible wiring above for hardware. [Wokwi HX711 reference](https://docs.wokwi.com/parts/wokwi-hx711)

From this directory, build the firmware with simulated camera observations and AWS sync disabled.

```sh
arduino-cli compile --fqbn esp32:esp32:XIAO_ESP32S3:USBMode=hwcdc,CDCOnBoot=default --build-property "compiler.cpp.extra_flags=-DSMARTSHELF_BENCH=1 -DSMARTSHELF_SIMULATION=1" --output-dir build .
```

Open this directory in VS Code and select **Wokwi: Start Simulator**. Enter load in kilograms in the HX711 control. Tare at **0 kg**, use **0.2 kg** for `c 200`, and use **0.4 kg** for two items. Follow the bench steps above with the virtual buttons and Serial Monitor.

After rebuilding, stop and restart the simulation to load the new image. The first SmartShelf message is `SmartShelf row starting (Wokwi)`. The XIAO simulator uses Hardware CDC and JTAG. With Espressif core 4.0.0, `CDCOnBoot=default` enables the sketch console on that interface.

To use the VS Code Serial Monitor extension’s input box, start the simulator and open **Serial Monitor**. Select **TCP**, enter host `localhost` and port `4000`, select **LF** as the line ending, and click **Start Monitoring**. Type commands in the message box and press **Enter**. Keep the Wokwi simulator tab visible. [Wokwi serial forwarding](https://docs.wokwi.com/vscode/project-config#serial-port-forwarding)

With an authenticated Wokwi CLI, run the [automated scenario](row-scenario.yaml).

```sh
wokwi-cli . --scenario row-scenario.yaml --timeout 60000
```

## Enable AWS sync

Install **PubSubClient** and create `secrets.h` locally from `secrets.example.h`. Set `ROW_ID` to the board’s IoT thing name, using `row-1`, `row-2`, or `row-3`. Enter the AWS IoT data endpoint hostname and this board’s certificate and private key. The sketch builds without the credentials file for local bench work.

The device saves each new snapshot before publishing. It retries the newest saved snapshot until AWS replies on the row’s acknowledgement topic. After restart it resends the saved snapshot so a lost acknowledgement is safe.
