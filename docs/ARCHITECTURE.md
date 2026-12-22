# logcoe Architecture

## Overview

logcoe is a thread-safe logging library.\
The public API is the `logcoe::logger` class and a few enums.\
A logger holds a pointer to its implementation, so the header exposes none of the state.

## Component Architecture

<div align="center"><table><tr><td align="left">

```
┌─────────────────────────────────────┐
│           User Application          │
└──────────────────┬──────────────────┘
                   │
┌──────────────────▼──────────────────┐
│           logcoe::logger            │
│  tag, levels, console, file, time   │
│          format per logger          │
└──────────────────┬──────────────────┘
                   │
┌──────────────────▼──────────────────┐
│     Shared by all loggers           │
│     one mutex, log file paths       │
└─────────────────────────────────────┘
```

</td></tr></table></div>

## Core Components

### Public API Layer (`include/logcoe.hpp`)

The single public header.\
The one type in `logcoe::internal`, `checked_format`, checks format strings.\
Format calls are header templates, see [Format-style Calls](#format-style-calls).

### Implementation (`src/logcoe.cpp`)

The logic is free functions with internal linkage in an anonymous namespace.\
They work on a per-logger state: tag, console stream, file stream, a level per output and the time format.\
The log file path check and reservation are in `logger::set_file_output`.

Two things are shared by all loggers: a mutex and the set of log file paths in use.\
Both are created on first use and never destroyed, so a logger destroyed late in program exit still has them.

### Logger Lifetime

- A new logger logs to `std::cout` at `debug`, with file output off.
- Copying is deleted.\
  Moving transfers the whole logger, including its file.
- A moved-from logger does nothing.\
  `set_file_output` and `set_time_format` return success,
  `get_log_level` returns `none` and `is_enabled` returns `false`.
- The destructor closes the file and releases its path.\
  It does not touch the console stream.
- A stream passed to `set_console_output` is not owned.\
  It must outlive the logging that uses it.

## Data Flow

### 1. Logging Process
```
logger.debug/info/warning/error() called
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

### 2. Setting a Log File
```
logger.set_file_output(filename) called
    ↓
Acquire mutex lock
    ↓
Build a default name if filename is empty
    ↓
Resolve the path to its canonical form
    ↓
Another logger holds it? yes: return file_in_use, nothing changes
    ↓
Close the current file
    ↓
Create missing parent directories and open the new file
    ↓
Release the old path, reserve the new one
    ↓
Release mutex lock
```

## Log File Paths

No two loggers can write to the same file.\
Paths are compared in canonical form, so a relative path, an absolute path and a symlink to one file match.\
A relative path is resolved against the current directory at the time of the call.

The check misses hard links, and names that differ only in case on a case-insensitive file system.

A path is released when its logger is destroyed, calls `disable_file_output` or switches to another file,
also when opening the new one fails.\
Setting a logger's own path again is allowed and truncates the file.

An empty filename gives `logcoe_<tag>_<time>.log`, for example `logcoe_net_2026-10-09_14-30-00.log`.\
Characters in the tag other than letters, digits, `-` and `_` become `_`, and an empty tag is left out.\
The time in the name does not depend on `set_time_format`.

## Thread Safety Implementation

- One global mutex, shared by all loggers
- Calls that read or change logger state hold it for their whole duration.
  A format call that is not filtered locks twice, see [Format-style Calls](#format-style-calls)
- Moving or destroying a logger while another thread uses that logger is not safe

### Thread Safety Guarantees
1. Configuration consistency: all threads see consistent logger state
2. Message integrity: log messages are not interleaved, also when loggers share a console stream
3. Stream safety: no concurrent access to output streams through logcoe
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
- `set_file_output` creates missing parent directories and truncates an existing file
- File permissions are the OS defaults

### Build System Integration
- CMake: usable through FetchContent
- Language standard: C++23
- The `logcoe` target requires `cxx_std_23` as an `INTERFACE` compile feature, so consumers that link it get C++23
- Library type: static
- Warnings are errors (`-Werror -Wall -Wextra -Wpedantic`, `/W4 /WX` on MSVC)

## Build Stripping

Stripping is opt-in.\
`LOGCOE_STRIP_CONFIGS` is a CMake list of configs, empty by default.\
For each listed config CMake defines `LOGCOE_STRIP` privately on the `logcoe` target, using a per-config generator
expression, so multi-config generators strip only the listed configs.

Under `LOGCOE_STRIP` the anonymous-namespace implementation is compiled out, so a stripped build carries none of its
code or state.\
The `logger` members switch to no-op stubs, so call sites compile unchanged.

Some stubs return a fixed value because there is no state to report:
- `is_enabled(level)` returns `false`
- `get_log_level()` and `get_log_level(target)` return `log_level::none`
- `set_file_output()` and `set_time_format()` return success, and no file is ever created

Code inside `if (is_enabled(level))` does not run in a stripped build.

## Log Level Filtering

### Level Hierarchy
```
debug (0) < info (1) < warning (2) < error (3) < none (4)
```

- Console and file each have a level, compared by enum order
- `set_log_level(level)` sets both, `set_log_level(level, target)` sets one
- `get_log_level(target)` returns that output's level, `get_log_level()` the lower of the two
- `is_enabled(level)` is `true` when at least one enabled output accepts the level, and `false` for `none`
- Filtering happens after the message line is built, each output drops what is below its level

### Format-style Calls
```
logger.info(fmt, args...)  (header template)
    ↓
!is_enabled(log_level::info)?  yes: return, std::format is skipped
    ↓
std::format(fmt, args...)
    ↓
info(message)  (the Logging Process above)
```

- The `debug`, `info`, `warning` and `error` overloads that take arguments are templates in `logcoe.hpp`
- A message passed alone is logged as is, braces included, and can be built at runtime
- Their first parameter is `internal::checked_format`.\
  It holds a `std::format_string`, which checks the format string
  at compile time, and it also rejects a string that leaves an argument unused.
  Without that, `info("connected", "net")` would compile and drop `"net"`
- A `checked_format` can also be built from a `std::format_string`, which is not checked again.\
  That lets a wrapper
  forward its own format string
- `is_enabled` and the plain-string function each lock the mutex, one after the other, never nested
- `std::format` runs in the caller's thread outside the mutex.\
  A user `std::formatter` that throws propagates out of
  the call
- The levels or outputs can change between the two locks.\
  A message can then be formatted and still filtered in
  `write_to_outputs()`
- A filtered call still evaluates its arguments, so use `is_enabled` to skip building expensive ones:
  ```cpp
  if (log.is_enabled(logcoe::log_level::debug))
      log.debug(dump_state());
  ```

## Message Formatting

### Format Structure
```
[timestamp] [LEVEL] [tag]: <message>
```

- Timestamp: `strftime` format, set per logger, `%d/%m/%Y__%H:%M:%S` by default
- Level: string form of `log_level`
- Tag: the string given to the logger's constructor, left out with its brackets when empty
- Message: the text passed by the caller

## Error Handling

### Errors
- `file_open_failure`: the file could not be opened.\
  File output is disabled, the previous file is already closed,
  and the error is logged to the console
- `file_in_use`: another logger holds the file.\
  The logger keeps its current outputs and logs the error
- `invalid_time_format`: the current format is kept and the error is logged.\
  A format that formats to an empty
  string is invalid
- Write failures: ignored silently
- `[logcoe] ERROR` messages are logged at `error` to the outputs of the logger that failed

### Exception Safety
- The API reports failures through return values and does not throw by design
- The mutex keeps state consistent when an operation fails

## Performance Characteristics

- One global mutex serializes the calls of all loggers.\
  Building the log line and I/O run under it,
  the `std::format` of a format call does not
- Every logged message is flushed
