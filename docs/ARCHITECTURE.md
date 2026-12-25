# logcoe Architecture

## Overview

The public API is the `logcoe::logger` class and a few enums.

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

The one type in `logcoe::internal`, `checked_format`, checks format strings.\
Format calls are header templates, see [Format-style Calls](#format-style-calls).

### Implementation (`src/logcoe.cpp`)

Each logger holds its state as private members of `logger`: tag, console stream, file stream, reserved path,
a level per output, the time format and a moved-from flag.\
Private members do the writing and the file handling, and expect the mutex to be held.\
Helpers that need no logger are free functions in an anonymous namespace.

Two things are shared by all loggers: a mutex and the set of log file paths in use.\
Both are created on first use and never destroyed, so a logger destroyed late in program exit still has them.

### Logger Lifetime

- A new logger logs to `std::cout` at `debug`, with file output off.
- Copying is deleted.\
  Moving transfers the whole logger, including its file.
- A moved-from logger does nothing.\
  `set_file_output` and `set_time_format` return success,
  `get_log_level` returns `none`, `get_file_path` returns an empty path and `is_enabled` returns `false`.
- The destructor closes the file and releases its path.\
  It does not touch the console stream.
- A stream passed to `set_console_output` is not owned.\
  It must outlive the logging that uses it.

## Data Flow

### 1. Logging Process

`debug`, `info`, `warning` and `error` with a plain message lock the mutex for the whole call.\
They build the line with its timestamp, level and tag, then write it to the console and to the file.\
Each output gets the line only if it is enabled and the level passes, and is flushed after the write.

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

`get_file_path` returns the canonical form of the open file, so it stays valid if the current directory changes.\
It is empty when file output is off.

An empty filename gives `logcoe_<tag>_<time>.log`, for example `logcoe_net_2026-10-09_14-30-00.log`.\
If that name is in use or the file already exists, `_2`, `_3` and so on is added before `.log`.\
Characters in the tag other than letters, digits, `-` and `_` become `_`, and an empty tag is left out.\
The time in the name does not depend on `set_time_format`.

## Thread Safety Implementation

- One global mutex covers all loggers, so their lines do not interleave on a shared console stream
- Calls that read or change logger state hold it for their whole duration.\
  A format call that is not filtered locks twice, see [Format-style Calls](#format-style-calls)
- Moving or destroying a logger while another thread uses that logger is not safe

## Cross-Platform Considerations

### Time Formatting
Local time comes from `localtime_s` on Windows and `localtime_r` on Linux and macOS, the thread-safe variants.

### File System Operations
- `set_file_output` creates missing parent directories and truncates an existing file

### Build System Integration
- The `logcoe` target requires `cxx_std_23` as an `INTERFACE` compile feature, so consumers that link it get C++23
- Library type: static

## Build Stripping

For each config in `LOGCOE_STRIP_CONFIGS`, CMake defines `LOGCOE_STRIP` privately on the `logcoe` target.\
It uses a per-config generator expression, so multi-config generators strip only the listed configs.

Under `LOGCOE_STRIP` the implementation is compiled out, so a stripped build carries none of its code or shared state.\
The data members stay, because `logcoe.hpp` is the same in every config.\
The `logger` members switch to no-op stubs, so call sites compile unchanged.\
What each member returns is listed in the [README](../README.next.md#stripping-logging).

## Log Level Filtering

- Console and file each have a level, compared by enum order (`debug` lowest, `none` highest)
- `set_log_level(level)` sets both, `set_log_level(level, target)` sets one
- `is_enabled(log_level::none)` is `false`
- Filtering happens after the message line is built, each output drops what is below its level

### Format-style Calls
```
logger.info(fmt, args...)  (header template)
    ↓
!is_enabled(log_level::info)?  yes: return, std::format is skipped
    ↓
std::format(fmt, args...)
    ↓
info(message)  (see Logging Process)
```

- The `debug`, `info`, `warning` and `error` overloads that take arguments are templates in `logcoe.hpp`
- A message passed alone is logged as is, braces included, and can be built at runtime
- Their first parameter is `internal::checked_format`.\
  It holds a `std::format_string`, which checks the format string at compile time, and it also rejects a string
  that leaves an argument unused.\
  Without that, `info("connected", "net")` would compile and drop `"net"`
- A `checked_format` can also be built from a `std::format_string`, which is not checked again.\
  That lets a wrapper forward its own format string
- `is_enabled` and the plain-string function each lock the mutex, one after the other, never nested
- `std::format` runs in the caller's thread outside the mutex.\
  A user `std::formatter` that throws propagates out of the call
- The levels or outputs can change between the two locks.\
  A message can then be formatted and still filtered in `write_to_outputs()`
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

- `file_open_failure`: the file could not be opened.\
  File output is disabled, the previous file is already closed, and the error is logged to the console
- `file_in_use`: another logger holds the file.\
  The logger keeps its current outputs and logs the error
- `invalid_time_format`: the current format is kept and the error is logged.\
  A format that formats to an empty string is invalid
- Write failures: ignored silently
- `[logcoe] ERROR` messages are logged at `error` to the outputs of the logger that failed

## Performance Characteristics

- One global mutex serializes the calls of all loggers.\
  Building the log line and I/O run under it, the `std::format` of a format call does not
- Every logged message is flushed
