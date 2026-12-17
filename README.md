# freertos-linux-iot-gateway

A small end-to-end IoT system I built to properly learn **FreeRTOS** and **embedded Linux** together, using the boards I had lying around: an STM32F429I-DISC1 and two ESP32-WROOM-32E dev boards. No Raspberry Pi, so the Linux side runs as a custom Buildroot image in QEMU on my PC.

You tilt the STM32 board, and the gyro data shows up live on its LCD and on a web dashboard served by the Linux gateway. Buttons on the dashboard (or a touch "remote" built from the second ESP32) send commands back to the STM32: change the screen, toggle the LEDs, change the sample rate, re-zero the gyro.

```
 ESP32 #2 "remote"           ESP32 #1 "bridge"                 STM32F429I-DISC1 "hub"
 touch pads + BOOT  ─ESP-NOW─▶ UART ⇄ MQTT       ◀──UART──▶   gyro · LCD · touch · LEDs
                                   │ Wi-Fi                      FreeRTOS, 6 tasks
                                   ▼
            Linux gateway (Buildroot, running in QEMU)
            Mosquitto · telemetryd (C + SQLite) · BusyBox httpd dashboard
```

## Why I built it this way

Most beginner projects pick either an RTOS or Linux. Real products usually use both: a microcontroller does the time-critical work and a Linux box handles networking, storage and UI. I wanted to understand that split, so each part does what it's actually good at:

- **STM32 + FreeRTOS:** samples the gyro on a strict schedule. The sensor task has the highest priority, so the LCD can lag but the sampling never does.
- **ESP32s + FreeRTOS (ESP-IDF):** wireless. One bridges UART to Wi-Fi/MQTT, the other is a remote that talks ESP-NOW directly, with no router involved.
- **Linux (Buildroot):** MQTT broker, a small C daemon that logs everything to SQLite, and a web dashboard.

## Hardware

| Part | Notes |
|---|---|
| STM32F429I-DISC1 | Mine is a newer revision with the **I3G4250D** gyro, not the L3GD20 |
| 2× ESP32-WROOM-32E dev boards | CP210x USB-serial |
| 3 jumper wires | STM32 ↔ bridge |
| A PC | Windows 11 + WSL2 for building Linux; QEMU for running it |

### Wiring

| STM32 | ESP32 bridge |
|---|---|
| PC12 (UART5 TX) | GPIO16 (RX2) |
| PD2 (UART5 RX) | GPIO17 (TX2) |
| GND | GND |

I picked UART5 on PC12/PD2 because almost everything else on the Discovery board is taken by the LCD, SDRAM and gyro. These two pins are free. Both boards are 3.3 V, so no level shifter is needed.

The remote needs no wiring. Its BOOT button switches the screen, and jumper wires on GPIO4 / GPIO27 / GPIO14 work as touch pads: touching the free end of a wire counts as a press.

## Repo layout

```
protocol/        lin_proto.h - frame format + CRC + parser, shared by all the firmware
stm32-hub/       STM32 firmware (FreeRTOS 10.3.1, ST HAL/BSP, plain Makefile)
esp32-bridge/    ESP-IDF project: UART <-> MQTT, ESP-NOW receiver
esp32-remote/    ESP-IDF project: touch pads -> ESP-NOW
linux-gateway/   Buildroot external tree: telemetryd, web dashboard, init scripts, config
esp32.ps1        helper to build/flash/monitor the ESP32 projects
```

The `lin_` code prefix and the `lin/...` MQTT topics come from the project's original working name ("lin"). I kept them when I renamed the repo so the firmware on my boards didn't need reflashing.

## Building and running

### STM32 hub

Uses the compiler bundled with STM32CubeIDE (`build.ps1` finds it), so there's no separate toolchain to install.

```powershell
cd stm32-hub
.\build.ps1          # build
.\build.ps1 flash    # build + flash over ST-LINK
```

The debug log comes out on the ST-LINK virtual COM port at 115200 baud.

### ESP32s

Needs ESP-IDF 5.5. Put your Wi-Fi details in a local file first. It's git-ignored, so the password never ends up in the repo:

```powershell
copy esp32-bridge\sdkconfig.local.defaults.example esp32-bridge\sdkconfig.local.defaults
# edit it: SSID, password, and the IP of the PC that runs QEMU
```

```powershell
.\esp32.ps1 bridge flash -Port COM19
.\esp32.ps1 remote flash -Port COM6
.\esp32.ps1 bridge monitor -Port COM19
```

My bridge board refused to enter download mode on its own. If yours does the same, start the flash, then hold BOOT and EN, release EN first, then BOOT. If it connects but dies halfway with "chip stopped responding", flashing without the stub fixed it for me (run inside `esp32-bridge\build`):

```powershell
python -m esptool --chip esp32 -p COM19 -b 115200 --connect-attempts 0 --no-stub write_flash "@flash_args"
```

### Linux gateway

Built with Buildroot 2025.02 LTS inside WSL2. The first build takes 30–60 minutes; after that it's a few minutes.

```powershell
wsl -d Ubuntu -- bash /mnt/d/Projects/freertos-linux-iot-gateway/linux-gateway/scripts/build.sh
```

The script layers my options (`configs/freertos-linux-iot-gateway.config`) on top of Buildroot's `qemu_aarch64_virt_defconfig`. That means I don't maintain a full defconfig, and kernel and toolchain upgrades come for free.

Run it with QEMU for Windows (`winget install SoftwareFreedomConservancy.QEMU`):

```powershell
.\linux-gateway\scripts\run-qemu.ps1
```

* **Ports:** MQTT is forwarded on 1883 and the dashboard on 8088.
* **Dashboard URL:** open **http://localhost:8088/index.html**. The bare `/` returns a 404 because of a bug in BusyBox 1.37's httpd; see below.
* **Login:** `root`, no password.
* **Useful commands inside the gateway:** `mosquitto_sub -t 'lin/#' -v` shows every message, and `logread -f` shows the daemon's log.

### Bring-up order

Doing it one piece at a time saved me a lot of debugging:

1. **STM32 alone:** the LCD works and the log says `gyro init OK`.
2. **Bridge plus wires:** the **W** dot on the LCD goes green once Wi-Fi connects.
3. **Start QEMU:** the **M** dot goes green and the dashboard comes alive.
4. **Power the remote:** the **R** dot goes green.

## How it works (short version)

**STM32:** six FreeRTOS tasks.

| Task | Priority | Job |
|---|---|---|
| sensor | 5 | `vTaskDelayUntil` at the sample rate: read gyro, remove bias, integrate angles |
| comms_rx | 4 | parse frames that the UART5 ISR pushes into a stream buffer |
| comms_tx | 4 | 20 Hz telemetry; interrupt-driven TX, then sleeps on a task notification |
| button | 3 | woken by a semaphore from the EXTI interrupt |
| ui | 2 | three screens (graph, tilt, live task stats) plus touch input |
| super | 1 | CPU load from run-time stats; feeds the watchdog only if every task checked in |

**UART protocol:** `AA 55 | type | len | payload | CRC16`. It's defined once in `protocol/lin_proto.h` and compiled into both the STM32 and the ESP32, so the two sides can't drift apart. Details are in `protocol/PROTOCOL.md`.

**Bridge:** converts frames to JSON on MQTT topics (`lin/hub/telemetry`, `lin/hub/event`, `lin/bridge/status` with a last-will) and turns `lin/cmd` messages back into frames.

**Remote:** ESP-NOW only works if both radios are on the same channel, and the bridge's channel is chosen by the router. So the bridge broadcasts a beacon every second, and the remote hops channels until it hears one.

**Gateway:** `telemetryd` subscribes to `lin/#` and stores telemetry and events in SQLite (WAL mode, last hour kept). It also rewrites `/tmp/freertos-linux-iot-gateway/latest.json` atomically ten times a second. The dashboard is plain JS and canvas, served by BusyBox httpd with three small CGI scripts. The command CGI whitelists every parameter before anything gets near `mosquitto_pub`.

## Things that bit me

- **`HAL_Delay()` hung forever during LCD init.** Creating *any* FreeRTOS object before the scheduler starts masks interrupts, so SysTick stops ticking. The fix was to initialise the LCD before creating the first mutex.
- **The gyro wasn't detected** (`WHO_AM_I` read back garbage). Newer DISC1 boards use the I3G4250D, and ST's BSP only probes for it with `USE_STM32F429I_DISCOVERY_REVD` defined.
- **The LCD and the gyro share SPI5.** So the LCD gets initialised before any task runs, and after that only the sensor task touches the bus.
- **One ESP32 just didn't show up in Windows.** The cause was a charge-only USB cable.
- **Port 8080 was already in use** on my PC, so the dashboard moved to 8088.
- **BusyBox 1.37 httpd returns 404 for `/`.** Its URL-decoding guard trips on a bare slash before it ever looks for `index.html`. I just use `/index.html`.
- **The CGI scripts initially sent bare `\n` header lines.** Browsers don't care, but PowerShell's `Invoke-WebRequest` does. They now send proper CRLF.

## Known limitations

- **The angles drift.** They're gyro-only integration with no accelerometer fusion; the "Zero" button resets them.
- **No authentication anywhere** (MQTT, the dashboard, ESP-NOW). This is meant for a home network, not the internet.
- **The LCD is single-buffered**, so you can occasionally see tearing.

## Ideas / TODO

- [ ] UART RX via DMA + idle-line interrupt instead of an interrupt per byte
- [ ] LVGL for the LCD, with double buffering
- [ ] Accelerometer + complementary filter for proper tilt
- [ ] ESP-NOW encryption and OTA updates for the ESP32s
- [ ] Run the gateway on a real Raspberry Pi
- [ ] WebSockets instead of polling for the dashboard

## Credits

- ST's STM32CubeF4 package (HAL, CMSIS, BSP drivers, fonts) and the FreeRTOS kernel are included under `stm32-hub/` under their own licenses (BSD-3-Clause / Apache-2.0 / MIT); see the headers in those files.
- ESP-IDF, Buildroot, Mosquitto, SQLite and BusyBox are used as-is.
