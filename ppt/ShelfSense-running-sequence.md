# ShelfSense Running mode sequence

```mermaid
sequenceDiagram
    participant U as ULP + load cell
    participant E as ESP32 main CPU
    participant W as iPhone hotspot
    participant A as AWS IoT + Lambda

    Note over U,E: CPU asleep, Wi-Fi off
    U->>E: Wake on a sustained weight change of at least 5 g

    par Verify the shelf
        E->>E: Restore the saved row assignment and inventory
        E->>E: Confirm stable weight
        E->>E: Take a photo and run FOMO
        E->>E: Save changed inventory in flash
    and Reconnect to AWS
        opt Static IP profile enabled
            E->>E: Apply fixed IPv4 address
        end
        E->>W: Scan for and join the hotspot
        W-->>E: Wi-Fi associated
        opt DHCP enabled
            E->>W: Request an IP address
            W-->>E: Assign IP address
        end
        E->>E: Wait for clock sync if needed
        E->>A: Connect over TLS and MQTT
        A-->>E: MQTT connection accepted
        E->>A: Subscribe to ACK topics
    end

    E->>A: Publish latest inventory revision
    A->>A: Confirm revision in DynamoDB
    A-->>E: Inventory ACK with revision number

    opt New Misplaced, Review Required, or Low Stock alert
        E->>A: Upload JPEG with capture ID
        A->>A: Store capture in DynamoDB
        A-->>E: Photo ACK with capture ID
    end

    loop If an ACK is missing
        E->>A: Retry pending revision or same JPEG and capture ID
        A-->>E: Return matching ACK
    end

    Note over E: Shelf stable and all pending ACKs received
    E->>W: Disconnect and turn Wi-Fi off
    E->>U: Arm weight monitoring and enter deep sleep
```

A saved snapshot can sync as soon as MQTT connects. If the check changes inventory, the new revision supersedes the previous one. Each queued photo keeps its own capture ID.
