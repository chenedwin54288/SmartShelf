# ShelfSense image collection

The [expanded image folder](expanded/) contains the 380 source photos collected with the XIAO ESP32-S3 Sense camera. The names describe the capture group.

| Capture group | Images |
| --- | ---: |
| Cake | 70 |
| Fisherman | 70 |
| Nakd | 70 |
| Mixed products | 120 |
| Empty shelf | 50 |
| **Total** | **380** |

The deployed model has three product labels: `cake`, `fisherman`, and `nakd`. Mixed and empty scenes are examples used to collect product and background observations. The repository includes the source JPEGs and the trained Arduino export. Use the original Edge Impulse project to retrieve any bounding-box annotations and the exact train/test assignments. [Trained model ZIP](../SmartShelfTrainedModel/ei-smartshelf-1.zip)

## Collect more images

Use the [collection sketch](Collect_Images_for_EdgeImpulse/Collect_Images_for_EdgeImpulse.ino) with the EloquentEsp32cam library and the XIAO ESP32-S3 Sense camera. Set the Wi-Fi name and password in a local copy of the sketch, upload it, and open the collection server address printed in Serial Monitor at 115200 baud. Keep new capture sessions identifiable so that near-identical frames from one burst can stay together when splitting the data.
