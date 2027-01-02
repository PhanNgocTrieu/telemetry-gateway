# Telemetry Gateway

- Design and scope: `README.md`.
- All C/C++ code must follow `docs/coding-standard.md`. Read it before writing code.
- Base standard: MISRA C++:2023 for `src/`. Deviations only as listed in section 5 of that document.
- Type names: `CL_` class, `ST_` struct, `E_` enum (no unions), then `Word_Word`, for example `CL_Broadcast_Ring_Reader`.
- Headers (`.h`) and sources (`.cpp`) sit together in `src/core/`, `src/hal/`, `src/ipc/` and `src/app/`. Include them as `"core/can_decoder.h"`.
- When a rule changes, update both `docs/coding-standard.md` and `.clang-tidy`.
