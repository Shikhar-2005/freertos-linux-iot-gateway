# freertos-linux-iot-gateway protocol reference

Three links, one shared header (`lin_proto.h`) for the two binary ones.

## 1. UART: STM32 hub ↔ ESP32 bridge

115200 baud, 8N1, 3.3 V. Every message is a frame:

| bytes | field   | notes                                        |
|-------|---------|----------------------------------------------|
| 2     | sync    | `0xAA 0x55`                                  |
| 1     | type    | see table below                              |
| 1     | len     | payload length, 0..64                        |
| len   | payload | packed little-endian struct                  |
| 2     | crc16   | CRC-16/CCITT-FALSE over `type, len, payload` |

| type | direction    | payload             | meaning                                           |
|------|--------------|---------------------|---------------------------------------------------|
| 0x01 | hub → bridge | `lin_telemetry_t`   | 20 Hz: gyro rates, angles, CPU, heap, counters    |
| 0x02 | hub → bridge | `lin_event_t`       | button press, screen tap, boot                    |
| 0x10 | bridge → hub | `lin_cmd_rate_t`    | set sample rate (1–200 Hz)                        |
| 0x11 | bridge → hub | `lin_cmd_led_t`     | LED 0 (green) / 1 (red): off, on, toggle          |
| 0x12 | bridge → hub | `lin_cmd_mode_t`    | LCD screen 0/1/2, or `0xFF` = next                |
| 0x13 | bridge → hub | none                | re-measure gyro bias, zero the angles             |
| 0x20 | bridge → hub | `lin_bridge_stat_t` | 1 Hz: Wi-Fi / MQTT / remote status, RSSI          |

## 2. ESP-NOW: ESP32 remote ↔ ESP32 bridge

* The bridge broadcasts `lin_espnow_beacon_t` once a second on its Wi-Fi channel.
* The remote hops through channels 1–13 until it hears a beacon, then sends
  `lin_espnow_remote_t` packets (each action twice; the bridge drops duplicate `seq`)
  and a heartbeat every second.

## 3. MQTT: ESP32 bridge ↔ Linux gateway

Broker: Mosquitto inside the QEMU Linux image, port 1883. All payloads are JSON.

| topic               | publisher | example                                                                 |
|---------------------|-----------|-------------------------------------------------------------------------|
| `lin/hub/telemetry` | bridge    | `{"seq":812,"gx":-1.2,"gy":0.4,"gz":12.9,"ax":3.1,...,"cpu":4,"heap":40312}` |
| `lin/hub/event`     | bridge    | `{"kind":"button","value":1}`                                           |
| `lin/remote/event`  | bridge    | `{"action":"toggle_led","pad":27,"seq":5}`                              |
| `lin/bridge/status` | bridge    | `{"online":true,"rssi":-52,"channel":6,"hub":true,"remote":true}` (retained; last-will `{"online":false}`) |
| `lin/cmd`           | gateway   | `{"cmd":"rate","value":100}` · `{"cmd":"mode","value":"next"}` · `{"cmd":"led","led":1,"state":"toggle"}` · `{"cmd":"zero"}` |

Try it from the gateway's shell:

```sh
mosquitto_sub -t 'lin/#' -v                          # watch everything
mosquitto_pub -t lin/cmd -m '{"cmd":"mode","value":2}'   # STM32 shows the stats screen
```
