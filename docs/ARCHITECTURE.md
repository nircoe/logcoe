# logcoe Architecture

## Overview

logcoe is a thread-safe logging library. The public API is a set of free functions. The implementation is free
functions and static state inside an anonymous namespace, so the header exposes none of them.

## Component Architecture

```
                                        ┌─────────────────────────────────────┐
                                        │           User Application          │
                                        │            (Client Code)            │
                                        └──────────────────┬──────────────────┘
                                                           │
                                        ┌──────────────────▼──────────────────┐
                                        │              logcoe API             │
                                        │     (Public Interface Functions)    │
                                        └──────────────────┬──────────────────┘
                                                           │
                                        ┌──────────────────▼──────────────────┐
                                        │    Anonymous Namespace (Internal)   │
                                        │       (Free Functions & State)      │
                                        │                                     │
                                        │  ┌─────────────┬─────────────────┐  │
                                        │  │    Mutex    │  Output Streams │  │
                                        │  │ Protection  │   Management    │  │
                                        │  └─────────────┴─────────────────┘  │
                                        │  ┌─────────────┬─────────────────┐  │
                                        │  │  Log Level  │   Timestamp     │  │
                                        │  │  Filtering  │   Formatting    │  │
                                        │  └─────────────┴─────────────────┘  │
                                        └─────────────────────────────────────┘
```

## Core Components

### Public API Layer
- File: `include/logcoe.hpp`
- Purpose: the interface client code calls
- Function-based API. The one type in `logcoe::internal`, `checked_format`, checks format strings
- Single public header
- Format calls are header templates, see [Format-style Calls](#format-style-calls)
- The other functions forward to the anonymous-namespace implementation

### Internal Implementation (Anonymous Namespace)
- File: `src/logcoe.cpp` (anonymous namespace)
- Purpose: all logging logic and state
- Free functions with internal linkage through namespace scope

#### Thread Safety Manager
```cpp
std::mutex g_mutex;
```
- Guards all state variables and operations

#### State Management
```cpp
log_level g_console_level = log_level::none;
log_level g_file_level = log_level::none;
bool g_use_file = false;
bool g_use_console = true;
std::string g_time_format = "%d/%m/%Y__%H:%M:%S";
```
- Current logger configuration, can be changed at runtime
- The block above is partial. `g_init_counter` (`unsigned int`) counts `initialize` calls and
  `g_default_source` (`std::string`) holds the default source

#### Output Stream Management
```cpp
std::string g_filename = "logcoe.log";
std::ofstream g_file_stream;
std::ostream *g_console_stream = &std::cout;
```
- File output: the `std::ofstream` is opened and closed by `initialize`, `set_file_output`, `disable_file_output` and
  `shutdown`
- Console output: configurable stream, `std::cout` by default

## Data Flow

### 1. Initialization Process

Each `initialize` call raises `g_init_counter`. Only the first call runs the steps below, later calls log
`[logcoe] Already initialized, ignoring new configurations`. `shutdown` lowers the counter and only the call that
brings it to 0 closes the streams and resets the state.

```
initialize() called
    ↓
Acquire mutex lock
    ↓
Set configuration parameters
    ↓
Set console stream pointer
    ↓
Open file stream (if enabled)
    ↓
Write initialization message
    ↓
Release mutex lock
```

### 2. Logging Process
```
debug/info/warning/error() called
    ↓
log() internal function
    ↓
Acquire mutex lock
    ↓
Generate timestamp
    ↓
Format message with metadata
    ↓
write_to_outputs()
    ↓
Write to console (if enabled and the level passes)
    ↓
Write to file (if enabled and the level passes)
    ↓
Flush each stream written to
    ↓
Release mutex lock
```

### 3. Configuration Changes
```
set_log_level/set_file_output/etc() called
    ↓
Acquire mutex lock
    ↓
Flush existing streams (output changes only)
    ↓
Update configuration
    ↓
Reinitialize streams (if needed)
    ↓
Release mutex lock
```

## Thread Safety Implementation

- Single global mutex: `std::mutex g_mutex`
- Lock scope: every compiled function holds the lock for its entire duration. A format call that is not filtered
  locks twice, see [Format-style Calls](#format-style-calls)

### Thread Safety Guarantees
1. Configuration consistency: all threads see consistent logger state
2. Message integrity: log messages are not interleaved
3. Stream safety: no concurrent access to output streams
4. Atomic updates: configuration changes are atomic

## Cross-Platform Considerations

### Time Formatting
```cpp
std::time_t time_t_now = std::chrono::system_clock::to_time_t(now);
std::tm tm_now;
#ifdef _WIN32
    localtime_s(&tm_now, &time_t_now);
#else
    localtime_r(&time_t_now, &tm_now);
#endif
```
- Windows: `localtime_s`
- Linux and macOS: `localtime_r`
- Both are the thread-safe variants

### File System Operations
- Paths are handled with `std::filesystem`
- `initialize` creates missing parent directories and deletes an existing file at the path
- `set_file_output` opens the file for writing, which truncates an existing file
- With the default filename `logcoe.log`, `initialize` uses a timestamped name like `logcoe_2026-10-09_14-30-00.log`
- An empty filename does the same, in `initialize` and in `set_file_output`
- The timestamped name does not depend on `set_time_format`
- File permissions are the OS defaults

### Build System Integration
- CMake: usable through FetchContent
- Language standard: C++23
- The `logcoe` target requires `cxx_std_23` as an `INTERFACE` compile feature, so consumers that link it get C++23
- Library type: static
- Warnings are errors (`-Werror -Wall -Wextra -Wpedantic`, `/W4 /WX` on MSVC)

## Build Stripping

Stripping is opt-in. `LOGCOE_STRIP_CONFIGS` is a CMake list of configs, empty by default. For each listed config
CMake defines `LOGCOE_STRIP` privately on the `logcoe` target, using a per-config generator expression, so
multi-config generators strip only the listed configs.

Under `LOGCOE_STRIP`, the whole anonymous-namespace implementation is compiled out with `#ifndef LOGCOE_STRIP`, so a
stripped build carries none of its code or state. The public `logcoe::` functions in `src/logcoe.cpp` switch to a
separate `#ifdef LOGCOE_STRIP` branch of no-op stubs, so call sites compile unchanged.

Six stubs return a fixed value because there is no state left to report:
- `is_initialized()` and `is_enabled(level)` return `false`
- `get_log_level()` and `get_log_level(target)` return `log_level::none`
- `set_file_output()` and `set_time_format()` return success, and no file is ever created

In a stripped build the `std::expected` setters always return success. `is_initialized()` and `is_enabled()` return
`false`, so code inside `if (is_enabled(level))` does not run, and code inside `if (!is_initialized())` does.

## Memory Management

### Static Storage
- Lifetime: all state is stored in static variables
- Activation: state becomes live on the first `initialize()`
- Cleanup: `shutdown()` closes the file and resets the state when the init counter reaches 0

### Resource Management
- File streams: RAII through `std::ofstream`

## Log Level Filtering

### Level Hierarchy
```
debug (0) < info (1) < warning (2) < error (3) < none (4)
```

```cpp
bool console_accepts(log_level level) { return g_use_console && g_console_stream && level >= g_console_level; }
bool file_accepts(log_level level) { return g_use_file && level >= g_file_level; }
```

- Console and file each have their own level, compared by enum order
- `write_to_outputs()` and `is_enabled` share these two checks
- `write_to_outputs()` runs them after the message is formatted. Each output drops what is below its level

### Format-style Calls
```
info(fmt, args...)  (header template)
    ↓
!is_enabled(log_level::info)?  yes: return, std::format is skipped
    ↓
std::format(fmt, args...)
    ↓
info(message)  (the Logging Process above)
```

- The `debug`, `info`, `warning` and `error` overloads that take arguments are templates in `logcoe.hpp`
- Their first parameter is `internal::checked_format`. It holds a `std::format_string`, which checks the format string
  at compile time, and it also rejects a string that leaves an argument unused. Without that, `info("msg", "source")`
  would compile and drop `"source"`
- A `checked_format` can also be built from a `std::format_string`, which is not checked again. That lets a wrapper
  forward its own format string
- `is_enabled` is `true` only after `initialize`, when an enabled output accepts the level
- `is_enabled` and the plain-string function each lock `g_mutex`, one after the other, never nested
- `std::format` runs in the caller's thread outside `g_mutex`. A user `std::formatter` that throws propagates out of
  the call, the only way the API can throw
- The levels or outputs can change between the two locks. A message can then be formatted and still filtered in
  `write_to_outputs()`

## Message Formatting

### Format Structure
```
[timestamp] [LEVEL] [source]: <message>
```

- Timestamp: `strftime` format, configurable
- Level: string form of `log_level`
- Source: the default source from `initialize`, left out with its brackets when empty
- Message: the text passed by the caller

## Error Handling

### Stream Failures
- File open errors: logged to the outputs and file output is disabled.
  `set_file_output` returns `error_reason::file_open_failure`
- Write failures: ignored silently
- Invalid time format: the current format is kept and an error is logged.
  `set_time_format` returns `error_reason::invalid_time_format`. A format that formats to an empty string
  is invalid
- Not initialized: `set_file_output` and `set_time_format` do nothing and return
  `error_reason::not_initialized`
- `[logcoe] ERROR` messages are logged at `error`, other `[logcoe]` messages at `info`

### Exception Safety
- The API reports failures through return values and does not throw by design
- The mutex keeps state consistent when an operation fails

## Performance Characteristics

- One global mutex serializes all calls. Building the log line and I/O run under it, the `std::format` of a
  format call does not
- Every logged message is flushed
