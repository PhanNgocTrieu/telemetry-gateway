# Automotive Telemetry Gateway

[![CI](https://github.com/PhanNgocTrieu/telemetry-gateway/actions/workflows/ci.yml/badge.svg)](https://github.com/PhanNgocTrieu/telemetry-gateway/actions/workflows/ci.yml)

A multi-process embedded Linux system in **C++17**. It reads vehicle data from CAN, shares it with other processes through shared memory, and reports faults and system state over D-Bus. It runs on any Linux PC or WSL2, with no hardware.

The focus is **predictable behaviour under failure**: every process can be killed, frozen or restarted, and the rest of the system keeps working or recovers.

> **Status: M2 in progress.** The build, CI, the shared memory ring, the CAN decoder, the CAN socket, the event loop, `can-sim` and the telemetry daemon exist. The CLI and the manager do not yet. The rest of this document is the design. Numbers marked *target* are goals, not results.

---

## 1. Scope

| Version | Content |
|---|---|
| **V1 (core)** | CAN → decoder → shared memory → CLI, D-Bus control and alerts, state machine, CI, fault tests, benchmark |
| **V2 (production features)** | systemd integration, DBC file support, MQTT forwarder, uevent monitoring, fuzzing |
| **V3 (pick one)** | UDS diagnostics over ISO-TP, a Yocto recipe running on QEMU, or a real CAN hardware demo |

**Not in scope:** cloud services, GUI, SOME/IP, real vehicle data.

Finish V1 completely, including its README and measurements, before starting V2.

---

## 2. Architecture

```text
 can-sim ──► vcan0
               │ SocketCAN
               ▼
   ┌───────────────────────┐   shared memory    ┌──────────────────┐
   │ can-telemetry-daemon  │ ─────────────────► │ diag-cli-monitor │
   │ decode, detect faults │   (read-only map)  │ (0..N instances) │
   └───────────────────────┘                    └──────────────────┘
          │         ▲                                    │
   faults │         │ SetStreaming, Ping                 │ GetState,
  (D-Bus) ▼         │ (D-Bus)                            │ Sleep, Wake
   ┌─────────────────────────────┐                       │ (D-Bus)
   │ connectivity-manager-daemon │ ◄─────────────────────┘
   │ owns the system state       │
   └─────────────────────────────┘
```

| Process | Responsibility | Owns |
|---|---|---|
| `can-telemetry-daemon` | Read and decode CAN frames, publish samples, detect sensor faults | Shared memory segment, fault list |
| `connectivity-manager-daemon` | Run the state machine, supervise the telemetry daemon | System state |
| `diag-cli-monitor` | Show live data and state, send commands | Nothing |
| `can-sim` (test tool) | Generate realistic CAN traffic by scenario | Nothing |

**Data and control are separate.** Continuous samples use shared memory. Rare events and commands use D-Bus. The CLI sends commands only to the manager, so there is one authority for system state.

The **gateway** role is completed in V2: `mqtt-forwarder` will be one more read-only reader of the shared memory that publishes samples to an MQTT broker. V1 keeps all data on the host.

Each daemon is **single-threaded** around one `epoll` loop that handles CAN, D-Bus, `timerfd` and `signalfd`. No locks are needed inside a process.

---

## 3. CAN Signals

Standard 11-bit IDs, little-endian. This table is the only source of truth for the decoder, `can-sim` and tests.

| ID | Signal | DLC | Raw type | Scale | Offset | Unit | Period | Timeout |
|---|---|:-:|---|---|---|---|---|---|
| `0x100` | VehicleSpeed | 4 | `uint16` | 0.01 | 0 | km/h | 20 ms | 100 ms |
| `0x101` | EngineRpm | 2 | `uint16` | 0.25 | 0 | rpm | 20 ms | 100 ms |
| `0x102` | BatteryTemp | 1 | `uint8` | 1 | -40 | °C | 500 ms | 1500 ms |

`physical = raw * scale + offset`

The raw value starts at byte 0. `0x100` also carries end-to-end protection, as safety-relevant automotive messages commonly do:

| Byte | Content |
|:-:|---|
| 0–1 | Raw speed |
| 2 | Alive counter, 0–15, then wraps to 0 |
| 3 | CRC-8 SAE J1850 (polynomial `0x1D`, initial value `0xFF`, final XOR `0xFF`) over bytes 0–2 |

Test vectors:

| Command | Expected value |
|---|---|
| `cansend vcan0 100#10270065` | 100.00 km/h (counter 0) |
| `cansend vcan0 101#E02E` | 3000 rpm |
| `cansend vcan0 102#41` | 25 °C |
| `cansend vcan0 102#64` | 60 °C, raises `OVERHEAT` |

Decoding rules:
- Assemble bytes explicitly. Do not cast the payload to a struct.
- Reject a known ID with the wrong DLC, and extended or remote frames. Count each rejection.
- For `0x100`, reject a wrong CRC, a counter above 15, or a repeated counter. If the counter skips values, accept the frame and count the lost ones. The first frame after startup, wake-up or a timeout is accepted with any counter from 0 to 15.
- A rejected frame is not a valid frame, so continuous corruption ends in `SENSOR_TIMEOUT`.
- Error frames are not signals. Subscribe to them with `CAN_RAW_ERR_FILTER` and turn them into bus-state events for the fault detector.
- Ignore unknown IDs, using a kernel filter (`CAN_RAW_FILTER`).

Faults:

| Fault | Raised | Cleared |
|---|---|---|
| `OVERHEAT` | BatteryTemp ≥ 60 °C | BatteryTemp ≤ 55 °C (hysteresis) |
| `SENSOR_TIMEOUT` | No valid frame within the signal timeout | Next valid frame |
| `CAN_DOWN` | Interface down or missing | Interface is back and readable |
| `BUS_OFF` | Error frame with `CAN_ERR_BUSOFF` | Error frame with `CAN_ERR_RESTARTED`, or next valid frame |

Fault rules:
- Faults are independent, and several can be active at once.
- `OVERHEAT` stays active if BatteryTemp then times out. Only a valid reading at or below 55 °C clears it.
- Timeout timers start when streaming is turned on, so a signal that never arrives also raises `SENSOR_TIMEOUT`.
- While streaming is off, signals are not decoded or published. `SENSOR_TIMEOUT` is cleared and not evaluated, `OVERHEAT` keeps its last state, and `CAN_DOWN` and `BUS_OFF` are still tracked.
- `vcan` has no physical bus and never goes bus-off by itself. Test `BUS_OFF` with a fake `CL_Can_Source`, and on real hardware in V3.

---

## 4. Shared Memory

### Why a broadcast ring

A classic SPSC queue is wrong here: two CLI instances would fight over one read index, and a frozen reader would fill the queue. The design is a **single-writer, multi-reader broadcast ring**:

- The writer never waits and never knows how many readers exist.
- Old samples are overwritten.
- Each reader keeps its position in its own memory and counts the samples it missed.
- Readers map the segment `PROT_READ`, so they cannot corrupt it.

### Layout

```text
Header:  magic | version | slot_size | capacity | generation | heartbeat_ns
         write_index                      (on its own cache line)
         rejected | lost | dropped        (frame counters, updated with the heartbeat)
Slots:   [ seq | payload words ] x 1024   (each slot aligned to 64 bytes)
```

Payload: `timestamp_ns` (`CLOCK_MONOTONIC`), signal ID, flags, value. The value is a signed 64-bit integer in thousandths of the unit, so 100.00 km/h is `100000`. This is exact for every signal in section 3.

### Protocol

For sample number `i`, in slot `i % capacity`:

```text
Writer                                  Reader
1. seq = 2i + 1        (relaxed)        1. s1 = seq          (acquire)
2. release fence                           s1 < 2i + 2: not ready yet
3. write payload       (relaxed)           s1 > 2i + 2: overwritten, count as missed
4. seq = 2i + 2        (release)        2. copy payload      (relaxed)
5. write_index = i + 1 (release)        3. acquire fence
                                        4. seq != s1: discard the copy, count as missed
```

- The payload is an array of `std::atomic<uint64_t>`. With plain memory, an overwrite during a read would be a data race and undefined behaviour.
- Readers must copy, so this is **not zero-copy**. The benefit is no system call per sample and no way for a reader to block the writer.
- `static_assert(std::atomic<uint64_t>::is_always_lock_free)`: a lock-based atomic would not work across processes.
- A new reader starts at `write_index`, so it shows only new samples.
- An overwritten reader resumes at `write_index - capacity / 2` and counts every sample it skipped. Resuming at the oldest slot would risk being overwritten again at once. A CPU may show the new `seq` before the new `write_index`, so the reader uses the larger of `write_index` and `seq / 2`.
- Readers poll. The CLI refreshes at 10 Hz and does not need a wake-up mechanism.

### Lifecycle

| Situation | Handling |
|---|---|
| Two daemons started | `flock` on a lock file (`<segment>.lock` in `/dev/shm`, never deleted); the second one exits with a clear error |
| Startup | Unlink any stale segment, create with `O_EXCL`, reserve the memory with `posix_fallocate` (so a full `/dev/shm` is an error, not a later `SIGBUS`), initialise, then store `magic` last |
| Reader opens too early | Check size with `fstat` before mapping (avoids `SIGBUS`), check `magic`, then retry |
| Reader runs as another user | It must be in the daemon's group: the segment has mode `0640` |
| Different version or size | Reader refuses to attach and prints both versions |
| Daemon killed or frozen | `heartbeat_ns` stops; after 1 s the reader shows `STALE` and tries to reopen the segment |
| Daemon restarted | New segment with a new `generation`, a random 64-bit value from `getrandom()`, so it does not depend on the unlinked segment; readers attach to it and reset their position |

The daemon updates the heartbeat from a 100 ms timer, so a silent CAN bus is not mistaken for a dead daemon.

---

## 5. D-Bus and State Machine

Library: **`sd-bus`**. It is a small C API already present on systemd-based systems, and its file descriptor integrates directly into an `epoll` loop.

| | Telemetry daemon | Manager |
|---|---|---|
| Bus name | `org.example.Telemetry1` | `org.example.Gateway1` |
| Methods | `SetStreaming(b)` | `Sleep()`, `Wake()` |
| Properties | `Streaming`, `Ready`, `ActiveFaults` | `State`, `StateReason` |
| Signals | `FaultRaised`, `FaultCleared`, `PropertiesChanged` for `Ready` | `PropertiesChanged` for `State` |

`Ready` becomes true once **every** signal has had a valid frame since streaming was turned on. Without it, the system would report `Active` at startup before receiving any data.

Replace `org.example` with a name you control. Use the session bus for development and tests, and the system bus with a policy file for installation.

All calls between daemons are **asynchronous with a timeout**. A blocking call would freeze the event loop.

### Transitions

| From | To | Trigger |
|---|---|---|
| `Init` | `Sleep` | Only when the manager starts: the telemetry daemon reports `Streaming = false` |
| `Init` | `Active` | Telemetry daemon is present, `Ready`, and has no active fault |
| `Init` | `Degraded` | The `Active` conditions are not met after 5 s |
| `Active` | `Degraded` | Any fault raised, or telemetry daemon lost or unresponsive |
| `Degraded` | `Active` | Telemetry daemon present, `Ready` and fault-free for 2 s |
| `Init`, `Active`, `Degraded` | `Sleep` | `Sleep()`; streaming is turned off |
| `Sleep` | `Init` | `Wake()`; streaming is turned on |

Supervision:
- **Process gone:** the bus sends `NameOwnerChanged`.
- **Process frozen:** it still owns its bus name, so the manager also sends `Ping` every second with a 2 s limit.
- **Resync:** signals can be missed. After a restart, the manager reads the telemetry daemon's properties:
  - **Telemetry daemon restarted:** the manager keeps its state and applies the matching `Streaming` value again.
  - **Manager restarted:** it reads `Streaming` first, so a sleeping system stays asleep, then `Ready` and `ActiveFaults`.
  - **Both restarted:** the system starts in `Init` with streaming on. `Sleep` is not saved to disk; this is an accepted limit.

Faults do not change the state during `Sleep`. Section 3 defines how each fault behaves while streaming is off.

The state machine is pure logic: `(state, event, time) → (state, actions)`. It has no D-Bus or timer code, so tests need no sleeping.

---

## 6. Failure Behaviour

This table is the specification for the fault tests.

| Fault injected | Expected result |
|---|---|
| No CAN traffic at startup | State never becomes `Active`; it becomes `Degraded` after 5 s |
| CAN traffic stops | `SENSOR_TIMEOUT`, state becomes `Degraded` |
| CAN traffic returns | Fault clears, state becomes `Active` after 2 s |
| `vcan0` goes down or is deleted | `CAN_DOWN`; the daemon stays alive, retries with backoff and reopens the socket |
| Malformed frames, wrong CRC or repeated counter | Rejected and counted; good signals are unaffected |
| Bus-off (fake `CL_Can_Source`) | `BUS_OFF` is raised, then clears after the controller restarts |
| CLI killed (`SIGKILL`) | No effect on the daemons |
| CLI frozen (`SIGSTOP`) for 3 s during `burst`, then resumed | Writer is unaffected; the CLI reports missed samples and continues |
| Telemetry daemon killed, then restarted | CLI shows `STALE`, state is `Degraded`; both recover without being restarted |
| Telemetry daemon frozen | `Ping` times out, state becomes `Degraded` |
| Manager killed, then restarted | Telemetry keeps flowing; state is rebuilt from `Streaming`, `Ready` and `ActiveFaults` |
| Manager killed during `Sleep`, then restarted | State is still `Sleep`; streaming stays off |
| D-Bus connection lost | Telemetry keeps flowing; daemons reconnect with backoff |
| `SIGTERM` | Clean exit: shared memory unlinked, exit code 0 |

The frozen CLI test needs `burst` (at least 1,000 samples/s). Normal traffic is about 102 samples/s, so 1,024 slots hold about 10 s and a short freeze would miss nothing.

In V1 the test script restarts killed processes. In V2 systemd does it.

---

## 7. Repository Structure

```text
telemetry-gateway/
├── .github/workflows/ci.yml
├── .clang-tidy               # Naming and partial MISRA checks
├── CLAUDE.md                 # Instructions for Claude Code
├── CMakeLists.txt
├── cmake/                    # Warnings, sanitizers, GoogleTest
├── dbus/                     # Interface XML, bus policy file
├── docs/
│   ├── architecture.md       # Diagrams and sequences
│   ├── can.md                # CAN, SocketCAN and can-utils in this project
│   ├── hardware.md           # V3 parts, wiring and bring-up
│   ├── coding-standard.md    # MISRA C++:2023 base, naming, deviations
│   ├── decisions.md          # Design decisions and trade-offs
│   └── benchmark.md          # Method, machine, results
├── src/                      # Headers (.h) and sources (.cpp) sit together
│   ├── core/                 # Decoder, fault detector, state machine (no OS calls)
│   ├── hal/                  # CL_Can_Source, CL_Can_Socket, CL_Event_Loop, CL_Timer, CL_Unique_Fd
│   ├── ipc/                  # Broadcast ring writer and reader, CL_Shm_Segment, D-Bus wrapper
│   ├── app/                  # Telemetry pipeline and daemon, later the manager
│   ├── telemetry_main.cpp
│   ├── manager_main.cpp
│   └── monitor_main.cpp
├── tools/                    # can-watch and can-sim. Scenarios: normal, overheat, silence, malformed, bad-crc, burst
├── bench/                    # Shared memory vs Unix socket
├── scripts/                  # setup_vcan.sh, run_integration.sh
├── tests/
│   ├── data/                 # Recorded candump logs for replay
│   ├── unit/
│   ├── allocation/           # Counts operator new while frames are handled
│   ├── process/              # Ring stress test with real processes
│   └── integration/
├── LICENSE
└── README.md
```

`core/` must not include any Linux header. It uses its own `ST_Can_Frame` type, and `hal/` converts from `struct can_frame`.

---

## 8. Engineering Rules

Code follows **MISRA C++:2023** as a guideline, plus the naming rules and recorded deviations in [docs/coding-standard.md](docs/coding-standard.md). `clang-tidy` checks the names and some of the MISRA rules.

- **RAII for every resource:** file descriptors, mappings and D-Bus handles use move-only wrappers.
- **No heap allocation per CAN frame** after startup, checked by a test that counts `operator new` calls.
- **Time is a parameter.** Core logic receives `now`; it never reads a clock.
- **Interfaces only where a fake is needed.** `CL_Can_Source` is one. Do not wrap every system call.
- **Every drop is counted:** kernel socket drops (`SO_RXQ_OVFL`), rejected frames and samples missed by a reader.
- **Warnings are errors** in CI: `-Wall -Wextra -Wpedantic -Wconversion`.

---

## 9. Testing

| Level | What | Needs |
|---|---|---|
| Unit | Decoder, fault detector, state machine, ring edge cases | Nothing, no root |
| Concurrency | One writer and several readers as **threads**, under TSan | Nothing |
| Multi-process | Ring stress test with real processes; readers verify a checksum | Nothing |
| Integration | Section 6, every row except bus-off, which is a unit test | `vcan`, D-Bus session |
| Replay | A recorded `candump -l` log played with `canplayer`, compared with expected values | `vcan` |

- **TSan cannot see races between processes.** The thread test covers memory ordering; the process test covers mapping and lifecycle.
- ASan and TSan cannot be combined, so they need separate builds.
- GCC warns that TSan does not support `atomic_thread_fence` (`-Wtsan`). The payload is atomic, so the test is still useful, but exclude that warning from `-Werror` in the TSan build.
- Coverage *target*: 90% of lines in `core/` and `ipc/`. Do not chase coverage in `main` files.

CI jobs: GCC build and tests, Clang build and tests, ASan + UBSan, TSan, `clang-tidy`, integration. The integration job needs the `vcan` module. Kernel 7.0 on the CI runner includes it; for older kernels the job installs the extra kernel modules package.

---

## 10. Benchmark

**Question:** is shared memory worth its complexity compared with a Unix socket?

- Same sample, same machine: broadcast ring vs `SOCK_SEQPACKET` Unix socket.
- Measure write-to-read latency (p50, p99, max), writer cost per sample, CPU use and missed samples.
- Test 1 and 4 readers, plus one frozen reader.
- Test at 4,000 samples/s and at the maximum rate.
- Record CPU, kernel, compiler, flags, and whether readers busy-poll. Busy-polling gives low latency but uses a full core, so state it clearly.

A classic CAN bus at 500 kbit/s carries only about 4,000 full frames per second. **Throughput alone does not justify shared memory.** The expected advantage is isolation: a slow reader cannot affect the writer. Report the result even if the socket is good enough.

---

## 11. Roadmap

### V1

Write each section 6 test in the same milestone as the feature it checks. Do not leave them for the end.

| Milestone | Build | Done when |
|---|---|---|
| **M0** Skeleton | CMake, one test, sanitizers, CI | CI is green on an empty project |
| **M1** Shared memory | `CL_Unique_Fd`, `CL_Shm_Segment`, `CL_Broadcast_Ring_Writer`, `CL_Broadcast_Ring_Reader` | TSan is clean; the multi-process stress test passes; killing a reader changes nothing |
| **M2** CAN to CLI | `can-sim`, decoder, event loop, telemetry daemon, CLI | Two CLIs show correct live values; allocation and replay tests pass; section 6 tests pass for malformed frames, a killed or frozen CLI, and CLI recovery after a daemon restart |
| **M3** Control | Fault detector, D-Bus, state machine, manager | Stopping `can-sim` gives `Degraded`, restarting it gives `Active`; all remaining section 6 tests pass |
| **M4** Proof | Benchmark, README, demo recording | Every section 6 test runs in one command; results are in `docs/benchmark.md` |

### V2

| Feature | Done when |
|---|---|
| **systemd** | `Type=notify`, watchdog and restart policy work; daemons run as a non-root user with a sandboxed unit |
| **DBC support** | A small `.dbc` file replaces the hardcoded table; unsupported syntax gives a clear error |
| **MQTT forwarder** | Samples reach a local broker; stopping the broker or killing the forwarder does not affect the other processes |
| **Fuzzing** | libFuzzer runs on the CAN decoder and DBC parser; every crash found becomes a unit test |
| **uevents** | The manager reports interfaces added or removed. Test with `sudo ip link add vcan1 type vcan`, which needs no USB hardware |

### V3 (pick one for the target job)

- **UDS over ISO-TP**, for automotive diagnostics roles: `0x22` (read data) and `0x19` (read fault codes), using the kernel `can-isotp` module.
- **Yocto recipe on QEMU**, for BSP and platform roles: the image boots and the services start automatically.
- **Real CAN hardware**, for a physical demo: an ESP32 sensor node sends the section 3 signals to a Raspberry Pi running the gateway. Causing a real bus-off raises `BUS_OFF` and the system recovers. See section 15.

---

## 12. Quick Start

These commands describe the intended workflow. **Build and test**, `can-sim`, `can-watch` and `can-telemetry-daemon` work now. The rest will work once M1–M3 exist.

### Prerequisites

Ubuntu 22.04 or later, native or WSL2 (GCC 11+, CMake 3.22+):

```bash
sudo apt install build-essential cmake pkg-config libsystemd-dev \
                 libgtest-dev libgmock-dev can-utils dbus clang-tidy
```

WSL2 notes:
- Check CAN support first: `sudo modprobe vcan`. If it fails, run `wsl --update` in Windows. If it still fails, use a Linux VM or a custom WSL kernel.
- Enable systemd: add `systemd=true` under `[boot]` in `/etc/wsl.conf`, then run `wsl --shutdown` in Windows.
- Keep the repository in the Linux filesystem (`~/`), not `/mnt/c`. It is much faster.
- `dummy_hcd` needs USB gadget support, which WSL kernels may not include. This project does not use it.

### Build and test

```bash
cmake -B build -DCMAKE_BUILD_TYPE=Debug -DENABLE_ASAN=ON
cmake --build build -j"$(nproc)"
ctest --test-dir build --output-on-failure

cmake -B build-tsan -DCMAKE_BUILD_TYPE=Debug -DENABLE_TSAN=ON
cmake --build build-tsan -j"$(nproc)"
ctest --test-dir build-tsan --output-on-failure
```

Integration tests use `vcan0` if it exists and are skipped otherwise. Tests that take an interface down need root, and create their own interface:

```bash
sudo ctest --test-dir build -L integration --output-on-failure
```

If GoogleTest is not installed, CMake downloads a pinned version. Add `-DENABLE_WERROR=ON` to treat warnings as errors, as CI does.

### Create the virtual CAN interface

```bash
sudo modprobe vcan
sudo ip link add dev vcan0 type vcan
sudo ip link set vcan0 up
```

### Run

Use one terminal for each command:

```bash
./build/can-telemetry-daemon --can vcan0 --verbose    # counters every second
./build/connectivity-manager-daemon
./build/can-sim --can vcan0 --scenario normal
./build/diag-cli-monitor
```

---

## 13. Design Decisions to Defend

Write the full answers in `docs/decisions.md` as you build.

| Question | Short answer |
|---|---|
| Why several processes? | Fault isolation: a crash in one does not stop the others |
| Why shared memory and not D-Bus for samples? | D-Bus routes every message through a broker; samples are continuous and can be dropped |
| Why lock-free? | Not for speed. A reader that dies or freezes can never block the writer |
| Why overwrite old samples? | For live telemetry, fresh data matters more than complete data |
| Why are faults not only in shared memory? | Faults must not be overwritten, and clients need to be notified |
| Why a single-threaded event loop? | The load is low, and it removes locking inside each process |
| What are the limits? | One host, one writer, trusted local readers, no history, not real-time certified |

---

## 14. Portfolio Checklist

- [ ] README starts with a short demo recording: normal → kill daemon → recovery
- [ ] Architecture diagram and measured results are on the first screen
- [ ] CI badge is green
- [ ] No claim in the README lacks a test or a measurement
- [ ] Small commits that show how the design developed
- [ ] You can explain the ring protocol on a whiteboard, including each memory order

CV line, to fill in with **your own measured numbers**:

> Built a multi-process vehicle telemetry gateway in C++17 (SocketCAN, POSIX shared memory, D-Bus) with **X µs** p99 latency at **Y** samples/s. Processes recover from crashes and freezes, verified by automated fault-injection tests and sanitizers in CI.

---

## 15. Hardware (optional, V3)

V1 and V2 need only a Linux PC. The gateway itself needs a Linux-capable board, because it depends on processes, SocketCAN, `mmap` and D-Bus. An ESP32 cannot run it, but it makes a good sensor node in place of `can-sim`.

```text
ESP32 + CAN transceiver ──CAN bus──► Raspberry Pi + CAN HAT (gateway)
```

| Role | Hardware |
|---|---|
| Gateway | Raspberry Pi 4, 5 or Zero 2 W with an MCP2515 or MCP2518FD CAN HAT, or a BeagleBone Black with a CAN transceiver |
| Sensor node | ESP32 with a 3.3 V transceiver such as SN65HVD230 |
| Wiring | Twisted pair with a 120 Ω resistor at each end, and a common ground |

- Do not connect a 5 V MCP2515 module directly to a Raspberry Pi. Its GPIO pins accept 3.3 V only.
- Use classic CAN at 500 kbit/s on both sides.
- Enable automatic bus-off recovery: `sudo ip link set can0 up type can bitrate 500000 restart-ms 100`.

Parts list, wiring, Pi and ESP32 setup, bring-up order and real-bus fault tests: [docs/hardware.md](docs/hardware.md).

---

## License

[MIT](LICENSE)
