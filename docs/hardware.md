# Hardware Preparation (V3: real CAN demo)

This document prepares the optional real-hardware demo from [README section 15](../README.md#15-hardware-optional-v3): an ESP32 sensor node sends the README section 3 signals over a real CAN bus to a Raspberry Pi running the gateway.

- V1 and V2 need **no hardware**. Finish them on `vcan0` first (README section 11).
- CAN basics, SocketCAN and `can-utils` are in [can.md](can.md).
- Signal IDs, DLC, scale, period and timeout come only from README section 3.

---

## 1. Target setup

```text
 ┌──────────────────────────┐        twisted pair, < 1 m        ┌─────────────────────────────┐
 │ ESP32 sensor node        │  CANH ─────────────────── CANH    │ Raspberry Pi (gateway)      │
 │  3 potentiometers        │  CANL ─────────────────── CANL    │  CAN HAT: MCP2515 or        │
 │  2 fault buttons         │  GND  ─────────────────── GND     │  MCP2518FD + transceiver    │
 │  TWAI + SN65HVD230       │                                   │  can0, 500 kbit/s           │
 │  120 Ω ┤                 │                                   │                ├ 120 Ω      │
 └──────────────────────────┘                                   └─────────────────────────────┘
                     bus-off switch: momentary short of CANH to CANL
```

| Node | Role | Sends | Receives |
|---|---|---|---|
| ESP32 | Replaces `can-sim` | `0x100`, `0x101`, `0x102` at the README periods | Nothing |
| Raspberry Pi | Runs all gateway processes unchanged, on `can0` instead of `vcan0` | Nothing (only test frames, section 7) | Everything |

The gateway code must not change for hardware. Only the `--can` argument differs.

---

## 2. Bill of materials

### Required

| Qty | Part | Notes |
|:-:|---|---|
| 1 | Raspberry Pi 4 (2 GB or more) or Pi 5 | A Pi Zero 2 W works but builds slowly; cross-compile or build on a PC |
| 1 | Official Pi power supply | Pi 4: 5 V 3 A USB-C. Pi 5: 5 V 5 A (27 W) USB-C |
| 1 | microSD card, 16 GB or more, A1/A2 class | Raspberry Pi OS Lite 64-bit |
| 1 | CAN HAT with **3.3 V logic** | MCP2515 + SN65HVD230 (for example Waveshare RS485 CAN HAT), or MCP2518FD (for example Waveshare 2-CH CAN FD HAT, PiCAN FD). It must have a 120 Ω termination, fixed or by jumper |
| 1 | ESP32 dev board | ESP32-DevKitC (ESP32-WROOM-32), or ESP32-S3 / ESP32-C3. It needs a TWAI (CAN) controller: ESP32-C2 has none |
| 1 | SN65HVD230 transceiver module | 3.3 V supply and logic. Most modules have a 120 Ω resistor on board |
| 3 | 10 kΩ linear potentiometer | Speed, rpm, battery temperature |
| 2 | Push button | Fault injection: silence, bad CRC |
| 1 | Momentary push button or switch | Bus-off test (section 7) |
| 1 | Breadboard, jumper wires, twisted pair for CANH/CANL | An old Ethernet cable pair is fine |
| 1 | Multimeter | Termination and voltage checks |

### Strongly recommended

| Part | Why |
|---|---|
| USB-CAN adapter with candleLight firmware (for example CANable 2.0) | Shows up as `can0` on any Linux PC through the in-kernel `gs_usb` driver. Lets you test real CAN on the development PC and sniff the bus independently of the Pi |
| Logic analyser (8-channel, sigrok/PulseView compatible) | Decodes CAN on the RX/TX pins and SPI to the MCP2515 when bring-up fails |
| Spare 120 Ω resistors | For a third node or a missing termination |

### Avoid

| Part | Problem |
|---|---|
| Blue MCP2515 + TJA1050 module (8 MHz crystal) | The TJA1050 needs 5 V, so the module runs at 5 V and its SPI lines would drive 5 V into the Pi's 3.3 V GPIO. README section 15 already warns about this |
| MCP2515 boards without an interrupt line | The Linux driver needs the INT pin |
| "CAN" boards that are really RS485 only | Check for CANH/CANL terminals and a CAN transceiver chip |

---

## 3. Raspberry Pi setup

### 3.1 Operating system

1. Flash **Raspberry Pi OS Lite (64-bit)** with Raspberry Pi Imager. In the Imager settings set the hostname, a user, SSH and Wi-Fi.
2. Boot, connect with SSH, update:

   ```bash
   sudo apt update && sudo apt full-upgrade -y
   sudo apt install build-essential cmake pkg-config libsystemd-dev \
                    libgtest-dev libgmock-dev can-utils dbus clang-tidy git
   ```

This is the same package list as README section 12, so the gateway builds natively on the Pi.

### 3.2 Enable the CAN controller

Edit `/boot/firmware/config.txt` (older OS releases: `/boot/config.txt`) and add **one** of these blocks.

MCP2515 HAT. Set `oscillator` to the crystal on **your** board (read the marking: 8, 12 or 16 MHz) and `interrupt` to its INT GPIO (often 25):

```ini
dtparam=spi=on
dtoverlay=mcp2515-can0,oscillator=12000000,interrupt=25
```

MCP2518FD HAT (check the HAT's documentation for the SPI bus and interrupt):

```ini
dtparam=spi=on
dtoverlay=mcp251xfd,spi0-0,interrupt=25
```

Reboot, then check that the driver found the chip:

```bash
dmesg | grep -i -E 'mcp251|can'
ip link show can0
```

A wrong `oscillator` value gives no error: the interface comes up, but the real bitrate is wrong and every frame fails. It is the most common bring-up fault.

### 3.3 Wiring a bare module instead of a HAT

Only needed if you use a separate 3.3 V MCP2515 module. Pin numbers are physical header pins.

| Module pin | Pi pin | Pi GPIO |
|---|:-:|---|
| VCC (3.3 V) | 1 | 3V3 |
| GND | 6 | GND |
| SI (MOSI) | 19 | GPIO10 |
| SO (MISO) | 21 | GPIO9 |
| SCK | 23 | GPIO11 |
| CS | 24 | GPIO8 (CE0) |
| INT | 22 | GPIO25 |

### 3.4 Bring up `can0`

For testing:

```bash
sudo ip link set can0 up type can bitrate 500000 restart-ms 100
ip -details -statistics link show can0
```

To keep it across reboots, use systemd-networkd. Create `/etc/systemd/network/80-can0.network`:

```ini
[Match]
Name=can0

[CAN]
BitRate=500K
RestartSec=100ms
```

```bash
sudo systemctl enable --now systemd-networkd
```

`restart-ms` / `RestartSec` is the automatic bus-off recovery that clears `BUS_OFF` (README section 3). Without it, `can0` stays bus-off until `sudo ip link set can0 type can restart`.

Planned script: `scripts/setup_can0.sh`, next to `scripts/setup_vcan.sh`.

### 3.5 Self-test without a bus

The controller can loop frames back internally, so you can test the Pi before any wiring:

```bash
sudo ip link set can0 down
sudo ip link set can0 up type can bitrate 500000 loopback on
candump can0 &
cansend can0 123#DEADBEEF        # must appear in candump
sudo ip link set can0 down
sudo ip link set can0 up type can bitrate 500000 restart-ms 100 loopback off
```

---

## 4. ESP32 sensor node

### 4.1 Wiring

Use ADC1 pins for the potentiometers: ADC2 cannot be read while Wi-Fi is on. Avoid the strapping pins GPIO0, 2, 5, 12 and 15.

| Function | ESP32 pin (DevKitC) | Connects to |
|---|---|---|
| TWAI TX | GPIO21 | SN65HVD230 `CTX` / `D` |
| TWAI RX | GPIO22 | SN65HVD230 `CRX` / `R` |
| Transceiver supply | 3V3, GND | SN65HVD230 `3V3`, `GND` |
| Speed potentiometer | GPIO34 (ADC1) | Wiper; ends to 3V3 and GND |
| Rpm potentiometer | GPIO35 (ADC1) | Wiper |
| Battery temperature potentiometer | GPIO32 (ADC1) | Wiper |
| Button "silence" | GPIO25 | To GND, internal pull-up |
| Button "bad CRC" | GPIO26 | To GND, internal pull-up |
| Status LED | GPIO2 (on-board) | — |

On an ESP32-S3 or C3 the pins differ; any free GPIO can be TWAI TX/RX through the GPIO matrix.

A real sensor can replace the temperature potentiometer later (an NTC in a voltage divider, or a DS18B20). A potentiometer is better for the demo, because you can cross the 60 °C and 55 °C thresholds on purpose.

### 4.2 Firmware behaviour

The node must produce exactly what `can-sim --scenario normal` produces:

| Signal | Source | Rule |
|---|---|---|
| `0x100` VehicleSpeed | Speed pot → 0–250 km/h → raw = km/h × 100 | Every 20 ms. Byte 2 alive counter 0–15, byte 3 CRC-8 SAE J1850 over bytes 0–2 |
| `0x101` EngineRpm | Rpm pot → 0–8000 rpm → raw = rpm × 4 | Every 20 ms |
| `0x102` BatteryTemp | Temp pot → −40 to 100 °C → raw = °C + 40 | Every 500 ms |

- Write bytes little-endian, assembled explicitly, as in `can.md` section 3.
- Smooth ADC readings (for example an average of 8 samples). A noisy temperature near 60 °C would toggle `OVERHEAT`, although the 55 °C hysteresis limits this.
- **Silence button** held: stop sending all frames → `SENSOR_TIMEOUT`, state `Degraded`. Release → `Active` after 2 s.
- **Bad CRC button** held: send `0x100` with byte 3 inverted → frames rejected and counted; after 100 ms `SENSOR_TIMEOUT` for speed only.
- Handle the node's own bus-off: when the TWAI driver reports bus-off, call its recovery function and blink the LED.

### 4.3 Toolchain and code location

- Use **ESP-IDF** (v5.x) and its TWAI driver. Arduino-ESP32 also works, but ESP-IDF matches the C++17 style of the gateway.
- Proposed location: `firmware/esp32_node/`.
- **Reuse `src/core/crc8.cpp` and `include/gateway/core/crc8.hpp`** in the firmware build instead of rewriting the CRC. It has no OS dependency, and it keeps one CRC implementation for both ends.
- Decide whether `firmware/` follows MISRA (like `src/`) or not (like `tools/`). That is a rule change: add the row to [coding-standard.md](coding-standard.md) section 1 and to `.clang-tidy` in the same commit.

### 4.4 Self-test without a bus

TWAI has a no-acknowledge self-test mode (`TWAI_MODE_NO_ACK`): the node transmits and receives its own frames without another node. Use it to check the frame contents on the serial log before connecting the Pi.

---

## 5. Bus wiring

1. Connect **CANH to CANH, CANL to CANL** (never crossed) with a twisted pair.
2. Connect **GND** of the ESP32 and the Pi. The transceivers are not isolated; without a common ground the bus is unreliable.
3. Exactly **two** 120 Ω terminations, one at each end: the HAT's and the SN65HVD230 module's.
4. Power the ESP32 from USB. Do not power it from the Pi's 5 V pin while it is also on USB.

### Check with the multimeter, power off

| Measure | Expected | Meaning if not |
|---|---|---|
| Resistance CANH–CANL | about 60 Ω | 120 Ω: only one termination. About 40 Ω: three. Open: broken wire or no termination |

### Check with power on, bus idle

| Measure (to GND) | Expected |
|---|---|
| CANH | about 2.3–2.5 V |
| CANL | about 2.3–2.5 V |
| CANH − CANL | about 0 V (recessive) |

---

## 6. Bring-up order

Do one step at a time. Each step has one new thing that can fail.

| Step | Do | Pass when |
|:-:|---|---|
| 1 | Pi alone: overlay, `can0` in loopback (section 3.5) | `cansend` frame appears in `candump` |
| 2 | ESP32 alone: TWAI self-test mode, serial log | Frames, counter and CRC on the log match the README test vectors |
| 3 | Connect the bus, power off, measure | About 60 Ω |
| 4 | Power on, ESP32 in normal mode, `candump -td can0` on the Pi | Three IDs at about 20, 20 and 500 ms; `ip -s link show can0` shows no errors |
| 5 | Check values: set the pots and decode by hand | `100#10270065`-style frames give the expected km/h, rpm, °C |
| 6 | Run the gateway: `./build/can-telemetry-daemon --can can0`, manager, CLI | CLI shows live values; state `Active` |
| 7 | Fault tests (section 7) | Each row behaves as in README section 6 |
| 8 | Record: `candump -l can0` of a short drive | Log saved in `tests/data/` as a real-bus replay test |

---

## 7. Fault tests on real hardware

| Test | How | Expected |
|---|---|---|
| Silence | Hold the silence button, or unplug CANH/CANL | `SENSOR_TIMEOUT`, `Degraded`; `Active` 2 s after release |
| Overheat | Turn the temperature pot to ≥ 60 °C, then ≤ 55 °C | `OVERHEAT` raised, then cleared |
| Bad CRC | Hold the bad-CRC button | Rejections counted; speed times out; rpm and temperature unaffected |
| ESP32 reset | Press its EN button | Short `SENSOR_TIMEOUT` if the reboot takes longer than the timeout. The counter restarts at 0: accepted, with the gap counted as lost frames (rejected once only if it equals the last counter) |
| Interface down | `sudo ip link set can0 down`, then up | `CAN_DOWN`, then recovery without restarting the daemon |
| Bus-off | See below | `BUS_OFF` raised, then cleared by `restart-ms` |

### Causing a real bus-off

The gateway only receives, and receive errors alone never cause bus-off: only **transmit** errors do. So the Pi must transmit while the bus is broken:

1. Wire a momentary button between CANH and CANL. This holds the bus recessive. CAN transceivers tolerate it; **never** connect CANH or CANL to a supply voltage.
2. Hold the button and send from the Pi:

   ```bash
   cangen can0 -I 7FF -L 1 -g 1 -n 64
   ```

   Each failed frame adds 8 to the transmit error counter; after 32 failures the controller is bus-off. `0x7FF` is not a gateway signal, so the decoder ignores these frames.
3. `candump -e can0,0~0,#FFFFFFFF` shows the bus-off error frame, and the gateway raises `BUS_OFF`.
4. Release the button. After `restart-ms` the controller restarts, sends `CAN_ERR_RESTARTED`, and `BUS_OFF` clears.

The ESP32 may also go bus-off while the button is held. Its firmware recovers by itself (section 4.2).

---

## 8. Troubleshooting

| Symptom | Likely cause | Check |
|---|---|---|
| No `can0` after reboot | Overlay line wrong or SPI off | `dmesg`; `/dev/spidev0.0` disappears when the overlay claims CE0 |
| `can0` up, no frames, error counters rising | Wrong `oscillator`, or bitrates differ | Crystal marking; both sides 500 kbit/s |
| `ERROR-PASSIVE` right away | Missing termination, no common ground, or CANH/CANL swapped | Section 5 measurements |
| ESP32 TX fails, node goes bus-off alone | Pi not up, so nobody ACKs | Bring `can0` up first |
| Values jump | ADC noise | Average more samples; short pot wires |
| Pi reboots under load | Weak power supply | Official supply; `vcgencmd get_throttled` |
| `SO_RXQ_OVFL` drops on the Pi | Daemon too slow, or debug build with sanitizers | Release build; `ip -s link show can0` |

---

## 9. Shopping and preparation checklist

- [ ] V1 done on `vcan0`, including all README section 6 tests
- [ ] Raspberry Pi, power supply, microSD, CAN HAT (3.3 V logic, termination)
- [ ] ESP32 board with TWAI, SN65HVD230 module
- [ ] Potentiometers, buttons, breadboard, wires, twisted pair
- [ ] Multimeter; USB-CAN adapter and logic analyser if possible
- [ ] Crystal frequency and INT GPIO of the HAT written down
- [ ] Decision recorded in `docs/decisions.md`: MCP2515 or MCP2518FD, and why
- [ ] `firmware/` scope added to `coding-standard.md` and `.clang-tidy`
- [ ] Photos of the setup and a short video of normal → bus-off → recovery for the README
