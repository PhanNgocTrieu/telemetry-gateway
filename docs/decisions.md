# Design Decisions

The questions in README section 13 are answered here as the code for them is written.

## CAN timestamps: `CLOCK_MONOTONIC` at read time

**Decision:** `CL_Can_Socket` reads `CLOCK_MONOTONIC` right after it receives a frame.

**Alternative:** `SO_TIMESTAMPING` gives the time at which the kernel received the frame.

**Why:**
- Timeouts and ages are compared with `CLOCK_MONOTONIC` everywhere. Kernel software timestamps use `CLOCK_REALTIME`, which jumps when the system time is changed.
- It needs no extra parsing for each frame.

**Cost:** the timestamp includes the time a frame waited in the socket buffer. If the daemon was frozen, old frames get a new timestamp after it resumes. The benchmark measures from this timestamp, so it does not include the wait.

## Reopening the CAN socket after an interface failure

**Decision:** on any read error the daemon closes the socket and opens it again with backoff.

**Why:** a deleted and recreated interface has a new index, so the old socket would never receive frames again. One path handles both that and an interface that was only down.

`bind` succeeds on an interface that is down, so `CL_Can_Socket::open` also checks `SO_ERROR`. Otherwise `CAN_DOWN` would clear for a moment on every retry.

## CAN frame counters in the shared memory header

**Decision:** the daemon writes its rejected, lost and dropped counters to the header with every heartbeat.

**Why:** the CLI must be able to show why data is missing. The counters are continuous data, so they belong in shared memory and not on D-Bus. A reader may see counters from two different updates, which does not matter for display.
