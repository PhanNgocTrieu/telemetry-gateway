# CAN in This Project

This document explains the parts of CAN that the gateway uses, and how to work with CAN while developing, testing and debugging it.

- The signal table (IDs, DLC, scale, period, timeout) lives in [README section 3](../README.md#3-can-signals). It is the only source of truth. This document explains it and never repeats the table.
- Code that touches CAN follows [coding-standard.md](coding-standard.md).

> **Status: M2 in progress.** The CAN socket, `CL_Can_Source`, the decoder, `can-sim` and the telemetry daemon exist. The fault detector does not yet. Code in this document shows the intended design.

---

## 1. CAN in short

CAN (Controller Area Network, ISO 11898) is a shared two-wire bus. Every node sees every frame. There are no addresses: a frame has an **identifier** that says what the data is, not who it is for.

### Classic CAN frame

| Field | Size | In this project |
|---|---|---|
| Identifier | 11 bits (standard) or 29 bits (extended) | Standard only. Extended frames are rejected |
| RTR bit | 1 bit | Remote frames are rejected |
| DLC | 4 bits, 0–8 bytes of data | Must match the table exactly |
| Data | 0–8 bytes | Little-endian signals |
| CRC, ACK, EOF | — | Handled by the controller. Software never sees them |

CAN FD (up to 64 bytes) is not used.

### Arbitration and priority

When two nodes send at the same time, the frame with the **lower ID wins** and the other node retries. `0x100` (speed) therefore has priority over `0x102` (battery temperature). On `vcan` there is no arbitration, because there is no physical bus.

### Error states

Each controller counts transmit and receive errors and moves between states:

```text
Error active ──(count ≥ 128)──► Error passive ──(TX count ≥ 256)──► Bus-off
     ▲                                                                 │
     └──────────────────── restart (restart-ms or manual) ◄────────────┘
```

A bus-off controller neither sends nor receives. The gateway reports it as the `BUS_OFF` fault. Linux reports these state changes as **error frames** (section 4).

### The bus CRC is not our CRC

The controller already checks a CRC on every frame. The extra CRC-8 and alive counter in `0x100` are **end-to-end protection**: they catch faults the bus cannot see, such as a sender that is stuck and repeats an old frame, or data corrupted inside an ECU before it was sent.

---

## 2. SocketCAN

Linux exposes CAN controllers as network interfaces (`can0`, `vcan0`) and frames through ordinary sockets. The same code runs on a virtual interface and on real hardware.

| Interface | Use |
|---|---|
| `vcan0` | Development, CI, integration tests. No hardware, no bitrate, no errors |
| `can0` | Real controller (V3). Needs a bitrate and can go bus-off |

### Setup

```bash
# Virtual interface
sudo modprobe vcan
sudo ip link add dev vcan0 type vcan
sudo ip link set vcan0 up

# Real interface, classic CAN at 500 kbit/s with automatic bus-off recovery
sudo ip link set can0 up type can bitrate 500000 restart-ms 100

# Inspect state, error counters and drops
ip -details -statistics link show can0
```

`scripts/setup_vcan.sh` will wrap the virtual setup.

### `struct can_frame`

```c
struct can_frame {
    canid_t can_id;     // 11/29-bit ID plus CAN_EFF_FLAG, CAN_RTR_FLAG, CAN_ERR_FLAG
    __u8    len;        // 0..8 (old name: can_dlc)
    __u8    __pad, __res0, len8_dlc;
    __u8    data[8];
};
```

| Flag in `can_id` | Value | Meaning | Decoder action |
|---|---|---|---|
| `CAN_EFF_FLAG` | `0x80000000` | Extended 29-bit ID | Reject and count |
| `CAN_RTR_FLAG` | `0x40000000` | Remote frame | Reject and count |
| `CAN_ERR_FLAG` | `0x20000000` | Error frame | Not a signal; turn it into a bus event |

`struct can_frame` contains a `union` and its names break the naming rules, so it must **never leave `hal/`**. `hal/` converts it into `gateway::core::ST_Can_Frame`; `core/` includes no Linux header (README section 7).

---

## 3. How the gateway uses CAN

```text
vcan0 / can0
    │  struct can_frame              (kernel filter: only 0x100, 0x101, 0x102 + error frames)
    ▼
hal::CL_Can_Socket  ── implements ──  CL_Can_Source   (fake in unit tests)
    │  ST_Can_Frame + timestamp_ns
    ▼
core decoder  ──► valid sample ──► CL_Broadcast_Ring_Writer (shared memory)
    │            └► rejection counters
    ▼
fault detector ──► OVERHEAT, SENSOR_TIMEOUT, CAN_DOWN, BUS_OFF ──► D-Bus
```

### Opening the socket (`hal/`)

The daemon opens one raw socket, in its `epoll` loop:

1. `socket(PF_CAN, SOCK_RAW, CAN_RAW)`, wrapped in `CL_Unique_Fd`.
2. `CAN_RAW_FILTER` with one filter per known ID and mask `CAN_SFF_MASK` (`0x7FF`). The kernel drops unknown IDs. The mask ignores the EFF and RTR flags on purpose: an extended or remote frame whose low 11 bits match a known ID still passes, so the decoder can reject and count it.
3. `CAN_RAW_ERR_FILTER` with `CAN_ERR_BUSOFF | CAN_ERR_RESTARTED | CAN_ERR_CRTL`.
4. `SO_RXQ_OVFL`, so each `recvmsg` reports how many frames the kernel dropped.
5. `timestamp_ns` is `CLOCK_MONOTONIC` at read time. See [decisions.md](decisions.md).
6. `if_nametoindex`, then `bind` to the interface. `bind` succeeds even if the interface is down, so check `SO_ERROR` afterwards. The cast to `sockaddr*` is deviation **D3**:

```cpp
// hal/can_socket.cpp
const int result = ::bind(fd_.get(),
                          reinterpret_cast<const sockaddr*>(&address),  // MISRA deviation D3
                          sizeof(address));  // NOLINT(...)
```

7. Set the socket non-blocking and add it to `CL_Event_Loop`.

If the interface is missing or goes down (`ENODEV`, `ENETDOWN`), raise `CAN_DOWN`, close the socket and retry with backoff from a `timerfd`. The daemon never exits because of CAN.

### Decoding (`core/`)

Decoding is pure logic: it takes an `ST_Can_Frame` and the time, and it never reads a clock or calls the OS.

Assemble bytes explicitly. Never cast `data` to a struct (Rules 8.2.5, 24.5.2):

```cpp
constexpr std::uint32_t read_u16_le(const std::array<std::uint8_t, MAX_CAN_DATA>& data,
                                    std::size_t offset) noexcept {
    return static_cast<std::uint32_t>(data[offset]) |
           (static_cast<std::uint32_t>(data[offset + 1U]) << 8U);
}
```

Keep values as scaled integers, not `double` (coding standard section 4). Values are in thousandths of the unit: 100.00 km/h is `100000`.

Check each frame in this order, and count every rejection under its own reason:

| Step | Check | Result if it fails |
|:-:|---|---|
| 1 | `CAN_ERR_FLAG` set | Bus event, not a signal |
| 2 | `CAN_EFF_FLAG` or `CAN_RTR_FLAG` set | Reject: wrong frame type |
| 3 | ID not in the table | Ignore (normally filtered by the kernel) |
| 4 | `len` differs from the table DLC | Reject: wrong length |
| 5 | `0x100` only: CRC-8 over bytes 0–2 differs from byte 3 | Reject: bad CRC |
| 6 | `0x100` only: counter > 15, or equal to the previous one | Reject: bad counter |
| 7 | `0x100` only: counter skipped values | Accept; add the gap to the lost-frame count |
| 8 | — | Valid: publish the sample, restart the signal timeout |

A rejected frame does not restart the timeout, so continuous corruption ends in `SENSOR_TIMEOUT`.

### End-to-end protection on `0x100`

CRC-8 SAE J1850 is implemented by `gateway::core::CL_Crc8`:

```cpp
gateway::core::CL_Crc8 crc;
for (std::size_t i = 0U; i < 3U; ++i) {
    crc.update(frame.data[i]);
}
const bool crc_ok = (crc.value() == frame.data[3]);
```

Alive counter rules:

- The valid range is 0–15. After 15 comes 0.
- Lost frames = `(counter - previous - 1) mod 16`. A difference of 0 means a repeated frame and is rejected.
- After startup, wake-up or a timeout there is no previous counter, so any value from 0 to 15 is accepted.

Worked example, 100.00 km/h with counters 0 to 3:

| Counter | Frame | Byte 3 (CRC) |
|:-:|---|:-:|
| 0 | `100#10270065` | `0x65` |
| 1 | `100#10270178` | `0x78` |
| 2 | `100#1027025F` | `0x5F` |
| 3 | `100#10270342` | `0x42` |

`0x2710` = 10000 raw × 0.01 = 100.00 km/h.

### Error frames

With `CAN_RAW_ERR_FILTER` set, error frames arrive on the same socket with `CAN_ERR_FLAG` in `can_id`. The class of error is in the other bits of `can_id`, and details are in `data[]` (`linux/can/error.h`):

| `can_id` bit | Detail | Gateway event |
|---|---|---|
| `CAN_ERR_BUSOFF` (`0x40`) | — | Raise `BUS_OFF` |
| `CAN_ERR_RESTARTED` (`0x100`) | — | Clear `BUS_OFF` |
| `CAN_ERR_CRTL` (`0x04`) | `data[1]`: warning, passive, back to active | Log and count; no fault in V1 |

`vcan` never produces error frames itself, but it forwards one sent by a program. The integration tests use this to check the socket. Use a fake `CL_Can_Source` to test the fault detector.

---

## 4. Tools (`can-utils`)

### Watch traffic

```bash
candump vcan0                          # everything
candump -td vcan0                      # with the time between frames
candump vcan0,100:7FF                  # only ID 0x100
candump -e vcan0,0~0,#FFFFFFFF         # only error frames, decoded
```

Check the periods from README section 3 with `-td`: about 0.020 s for `0x100` and `0x101`, and 0.500 s for `0x102`.

### Send frames by hand

```bash
cansend vcan0 100#10270065             # 100.00 km/h, counter 0
cansend vcan0 101#E02E                 # 3000 rpm   (0x2EE0 = 12000 × 0.25)
cansend vcan0 102#41                   # 25 °C      (0x41 = 65 − 40)
cansend vcan0 102#64                   # 60 °C, raises OVERHEAT

# Frames that must be rejected and counted
cansend vcan0 100#10270066             # bad CRC
cansend vcan0 101#E02E00               # wrong DLC
cansend vcan0 00000100#10270065        # extended ID (8 hex digits)
cansend vcan0 101#R                    # remote frame
```

Sending the same `0x100` frame twice in a row is a repeated counter, so the second one is rejected.

Payload bytes are written in bus order, so little-endian values look reversed: 50.00 km/h = 5000 = `0x1388` is sent as `88 13`, giving `100#8813005D`.

### Generate load

Use `can-sim`, not `cangen`, for real signals: `cangen` does not compute the counter or CRC, so every `0x100` frame would be rejected. `cangen` is still useful to check that unknown IDs are filtered:

```bash
cangen vcan0 -g 1 -I r                 # random IDs every 1 ms
```

`can-sim` sends the same frames in every run:

| Scenario | Traffic |
|---|---|
| `normal` | A 60 s drive cycle: 0 to 120 km/h, hold, brake. All signals at their README periods |
| `overheat` | As `normal`, but BatteryTemp goes from 45 to 70 °C and back in 25 s |
| `silence` | 5 s of `normal`, 5 s without frames, repeated |
| `malformed` | `normal`, plus a frame to reject every 100 ms: wrong length, extended, remote or repeated counter |
| `bad-crc` | `normal`, but every fifth speed frame has a wrong CRC. Never long enough for `SENSOR_TIMEOUT` |
| `burst` | Speed and rpm every 1 ms: about 2,000 frames/s, all valid |

```bash
./build/can-sim --can vcan0 --scenario normal                # until Ctrl+C
./build/can-sim --can vcan0 --scenario burst --duration 10   # seconds
```

### Watch the traffic

Start `can-watch` in a second terminal. It uses the same socket and decoder as the daemon, so it shows the decoded value, or why a frame was rejected:

```bash
./build/can-watch --can vcan0
```

Both tools show about two lines per second for each signal. `--show all` shows every frame and `--show none` only the summary. `can-watch` always shows rejected frames. Use `candump vcan0` to also see IDs that the gateway filters out.

### Record and replay

```bash
candump -l vcan0                       # writes candump-<date>.log
canplayer -I candump-<date>.log        # replays it on the recorded interface
canplayer -I tests/data/drive.log vcan0=vcan0
```

Recorded logs for replay tests go in `tests/data/`, together with the values the test expects.

---

## 5. Testing CAN code

| What | How | Needs root |
|---|---|:-:|
| Byte assembly, scaling, DLC, CRC, counter | Unit tests on the decoder with `ST_Can_Frame` values | No |
| Bus-off and error frames | Fake `CL_Can_Source`; error frames sent on `vcan0` for the socket | No |
| No allocation per frame | Test that counts `operator new` around the decode path | No |
| Socket, filters, `CAN_DOWN` | Integration tests on `vcan0` (`ip link set vcan0 down`, `ip link delete vcan0`) | Only `CAN_DOWN`, for `ip link` |
| End to end | Replay a log from `tests/data/` and compare the published samples | Yes, for `vcan` setup |

Every test vector in README section 3 must also be a unit test, as `Crc8.MatchesReadmeSpeedFrame` already is.

---

## 6. Troubleshooting

| Symptom | Likely cause | Check |
|---|---|---|
| `modprobe vcan` fails | Kernel without `vcan`, common on WSL2 | `wsl --update`; otherwise a VM or custom kernel (README section 12) |
| `Cannot find device "vcan0"` | Interface not created, or removed | `ip link show type vcan` |
| `cansend: write: No buffer space available` | TX queue full, often a real bus with no other node to ACK | `ip -details link show can0`; connect a second node and check the 120 Ω termination |
| Every speed frame rejected | Wrong CRC or repeated counter, for example from `cangen` or repeated `cansend` | Compute the CRC with `CL_Crc8`; use `can-sim` |
| `SENSOR_TIMEOUT` while `candump` shows traffic | Frames arrive but are rejected, or the period is longer than the timeout | Rejection counters in the CLI; `candump -td` |
| Real interface stays `BUS-OFF` | No automatic restart | Set `restart-ms`, or `sudo ip link set can0 type can restart` |
| Kernel drops reported | Daemon reads too slowly, or a burst exceeded the socket buffer | `SO_RXQ_OVFL` counter; raise `SO_RCVBUF` |

---

## 7. References

- Linux kernel documentation: [SocketCAN](https://docs.kernel.org/networking/can.html)
- Headers: `linux/can.h`, `linux/can/raw.h`, `linux/can/error.h`
- [can-utils](https://github.com/linux-can/can-utils)
- ISO 11898-1 (CAN data link layer); SAE J1850 (CRC-8 polynomial `0x1D`)
