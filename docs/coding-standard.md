# C/C++ Coding Standard

**Base standard: [MISRA C++:2023](https://misra.org.uk/product/misra-cpp2023/)**, which targets C++17. Any C code added later follows MISRA C:2025.

MISRA covers safety, not naming style, so this document adds the project's naming rules. They are chosen so that they do not conflict with MISRA.

## 1. Which rule applies

| | `src/` | `tests/`, `tools/`, `bench/` |
|---|---|---|
| MISRA C++:2023 | Yes | No, because GoogleTest macros and test hooks break it |
| Naming and file rules | Yes | Yes |

If two rules ever seem to conflict, use this order:

1. MISRA C++:2023, with the deviations in section 5
2. This document
3. [README section 8](../README.md#8-engineering-rules)

Then fix the lower document in the same change, so the conflict does not stay.

MISRA categories:
- **Mandatory:** never break.
- **Required:** break only with a deviation recorded in section 5.
- **Advisory:** follow by default. Exceptions are listed in section 5 too.

The project follows MISRA as a guideline. Do not call it "MISRA compliant": that needs the licensed MISRA text, a full checking tool and a compliance report.

## 2. Names

### Types

Pattern: `<PREFIX>_<Word>_<Word>...`. Each word starts with a capital letter.

| Type | Prefix | Example | Check |
|---|---|---|---|
| Class, including interfaces | `CL_` | `CL_Broadcast_Ring_Reader`, `CL_Can_Source` | auto |
| Struct | `ST_` | `ST_Can_Frame` | auto |
| Enum | `E_` | `E_System_State` | auto |

- Write acronyms as words: `CL_Can_Socket`, not `CL_CAN_Socket` (checked in review).
- Use a class when the type protects a rule about its data or owns a resource. Use a struct for plain data with public members.
- There is no union prefix because unions are not allowed (Rule 12.3.1). Use `std::variant`.

### Everything else

| Item | Style | Example | Check |
|---|---|---|---|
| Function, method | `snake_case` | `read_frame()` | auto |
| Variable, parameter | `snake_case` | `frame_count` | auto |
| Class data member (always private) | `snake_case_` | `write_index_` | auto |
| Struct member (always public) | `snake_case` | `timestamp_ns` | auto |
| `constexpr` or global constant | `UPPER_CASE` | `SLOT_COUNT` | auto |
| Enum value | `CamelCase` | `E_System_State::Degraded` | auto |
| Namespace | `snake_case` | `gateway::ipc` | auto |
| Macro (include guards and build flags only) | `TG_UPPER_CASE` | `TG_BROADCAST_RING_READER_H` | auto |
| File | `snake_case`, without the type prefix | `broadcast_ring_reader.h` | review |

- GoogleTest fixtures need `protected` data. Name it like struct members, without the final `_`.
- Never start a name with `_` or use `__` in it (Rule 5.10.1). One `_` at the end is allowed.
- Put the unit in the name when the type does not show it: `timeout_ms`, `speed_kmh`.
- Names required by a library or the C++ standard, such as `value_type` or `struct can_frame`, keep their original form. If `clang-tidy` reports one, add `// NOLINT(readability-identifier-naming)` on that line.

## 3. Files

- C++ headers are `.h` and sources are `.cpp`. Both are in the same folder, for example `src/core/crc8.h` and `src/core/crc8.cpp`.
- Include project headers by their path from `src/`: `#include "core/crc8.h"`.
- Every header uses an include guard named `TG_<FILE>_H`. Do not use `#pragma once` (Rules 19.2.1 and 19.6.1).
- Each main type has its own header and source file.
- Put everything except `main` and `extern "C"` declarations in a namespace (Rule 6.0.3).
- Never write `using namespace` in a header.

## 4. MISRA rules that matter most here

This is a short guide in our own words, not the full rule set.

| Rule | Category | In this project |
|---|---|---|
| 0.1.2 | Required | Use every return value, especially from system calls |
| 6.9.2 | Advisory | Use `std::uint32_t` and similar, not `unsigned` or `long` |
| 7.0.4 | Required | No `\|` or `&` on signed values; combine POSIX flags with `hal::combine_flags` |
| 8.2.2 | Required | No C-style or `T(x)` casts; use `static_cast` |
| 8.2.5 | Required | No `reinterpret_cast` |
| 10.2.1, 10.2.2 | Required, Advisory | Use `enum class` with an explicit type: `enum class E_X : std::uint8_t` |
| 11.3.1 | Advisory | Use `std::array`, not C arrays |
| 12.3.1 | Required | No `union` |
| 14.1.1 | Advisory | Data members are all private (class) or all public (struct); never `protected` |
| 15.0.1 | Required | Define or delete copy and move operations correctly for every owning type |
| 19.0.2 | Required | No function-like macros; use `constexpr` functions or attributes such as `[[maybe_unused]]` |
| 21.6.2 | Required | No manual `new` or `delete` |
| 24.5.2 | Required | No `memcpy`, `memmove` or `memcmp`; use `std::copy` or assignment |
| 30.0.1 | Required | No `printf` or other `<cstdio>` functions; the CLI uses `<iostream>` |

Because 8.2.5, 12.3.1 and 24.5.2 together rule out reinterpreting the bits of a `double`, store ring values as scaled integers (fixed-point), not floating point.

## 5. Deviations and exceptions

Linux APIs make a few rules impossible to follow. Each deviation is allowed **only in the named place**. Add `// MISRA deviation D1` on the line, plus the matching `NOLINT` if the tool reports it.

| ID | Rule | Only in | Reason |
|---|---|---|---|
| D1 | 8.2.6 (Required) | `CL_Shm_Segment` | `mmap` returns `void*`, which must become a typed pointer. Check size and alignment first |
| D2 | 21.6.3 (Required) | `CL_Shm_Segment` | Placement `new` starts the lifetime of the atomics in shared memory |
| D3 | 8.2.5 (Required) | SocketCAN socket code in `hal/` | `bind` needs a `sockaddr*`, and the kernel drop counter arrives as raw bytes |
| D4 | 21.10.3 (Required) | `CL_Event_Loop` | `signalfd` needs a signal mask. No signal handlers are installed |
| D5 | 8.2.6 (Required) | D-Bus wrapper in `ipc/` | `sd-bus` callbacks pass the object as `void*` |

Advisory exceptions:

| Rule | Exception |
|---|---|
| 6.9.2 | `int` is allowed for `main`, file descriptors and system call results |
| 21.6.1 | Dynamic memory is allowed during startup, never per CAN frame |

A new deviation needs a new row here, in the same commit as the code.

## 6. Example

```cpp
#ifndef TG_SPEED_DECODER_H
#define TG_SPEED_DECODER_H

#include <array>
#include <cstddef>
#include <cstdint>

namespace gateway::core {

constexpr std::size_t MAX_CAN_DATA = 8U;

enum class E_Decode_Result : std::uint8_t { Ok, WrongLength, BadCrc };

struct ST_Can_Frame {
    std::uint32_t id{0U};
    std::uint8_t length{0U};
    std::array<std::uint8_t, MAX_CAN_DATA> data{};
};

class CL_Speed_Decoder {
public:
    E_Decode_Result decode(const ST_Can_Frame& frame);
    std::uint32_t rejected_count() const { return rejected_count_; }

private:
    std::uint32_t rejected_count_{0U};
};

}  // namespace gateway::core

#endif  // TG_SPEED_DECODER_H
```

## 7. Checking

```bash
cmake -B build -DCMAKE_EXPORT_COMPILE_COMMANDS=ON
git ls-files '*.cpp' | xargs -r clang-tidy -p build
```

- `clang-tidy` checks the names marked **auto** and only some MISRA rules. Any violation fails CI.
- Code review covers the rest. For wider automatic coverage, add the open-source [CodeQL coding standards](https://github.com/github/codeql-coding-standards), which include MISRA C++:2023 queries, once there is code to scan.
