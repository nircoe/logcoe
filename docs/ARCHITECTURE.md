# logcoe Architecture

## Overview

The public API is the `logcoe::logger` class, a few enums and the `sink_function` and `sink_id` aliases.

## Component Architecture

<div align="center"><table><tr><td align="left">

```
┌─────────────────────────────────────┐
│           User Application          │
└──────────────────┬──────────────────┘
                   │
┌──────────────────▼──────────────────┐
│           logcoe::logger            │
│ tag, levels, console, file, sinks,  │
│     time format, per logger         │
└──────────────────┬──────────────────┘
                   │
┌──────────────────▼──────────────────┐
│     Shared by all loggers           │
│  one mutex, log paths, next sink id │
└─────────────────────────────────────┘
```

</td></tr></table></div>

## Core Components

### Public API Layer (`include/logcoe.hpp`)

The one type in `logcoe::internal`, `checked_format`, checks format strings.\
Format calls are header templates, see [Format-style Calls](#format-style-calls).

### Implementation (`src/logcoe.cpp`)

Each logger holds its state as private members of `logger`: tag, console stream, file stream, reserved path,
sinks, a level for each kind of output, the time format, the color mode, a cached color flag, a moved-from flag and
the write state of the console and the file.\
Private members do the writing and the file handling.\
They expect the mutex to be held, except `log_format`, which locks it.\
Helpers that need no logger are free functions in an anonymous namespace.

Three things are shared by all loggers: a mutex, the set of log file paths in use and the next sink id.\
They are created on first use and never destroyed, so a logger destroyed late in program exit still has them.\
Each thread also has a flag that is set while it runs sinks, see [Sinks](#sinks).

### Logger Lifetime

- A new logger logs to `std::cout` at `debug`, with color mode `automatic`, file output off and no sinks.
- Copying is deleted.\
  Moving transfers the whole logger, including its file, its sinks and their level.\
  Move assignment destroys the target's old sinks after it unlocks.
- A moved-from logger does nothing.\
  `set_file_output` and `set_time_format` return success, `add_sink` returns 0,
  `get_log_level` returns `none`, `get_file_path` returns an empty path and `is_enabled` returns `false`.
- The destructor destroys the sinks with the mutex unlocked, then closes the file and releases its path.\
  A sink capture can still log or set a file from its destructor.\
  The destructor does not flush the console stream.\
  A sink capture that logs from its destructor needs the console stream alive.
- A stream passed to `set_console_output` is not owned.\
  It must outlive the logging that uses it.

## Data Flow

### 1. Logging Process

`debug`, `info`, `warning` and `error` with a plain message return at once on a moved-from logger or inside a sink.\
Otherwise they lock the mutex for the whole call.\
They build the line with its timestamp, level and tag, write it to the console and to the file,
then call the sinks in the order they were added.\
Last, they report [failed writes](#failed-writes).\
Each output gets the line only if it is enabled and the level passes.\
The console and the file are flushed after the write.

### 2. Setting a Log File
```
logger.set_file_output(filename) called
    ↓
Moved-from? yes: return success, nothing changes
    ↓
Inside a sink? yes: return called_from_sink, nothing changes
    ↓
Acquire mutex lock
    ↓
Name has a NUL or can't be converted? yes: close the current file, return file_open_failure
    ↓
Filename empty? yes: create a default file
    ↓
Resolve the path to its canonical form
    ↓
Another logger holds it? yes: return file_in_use, nothing changes
    ↓
Close the current file and release its path
    ↓
Filename not empty? yes: create missing parent directories and open the file
    ↓
Open failed? yes: return file_open_failure
    ↓
Resolve the path again
    ↓
Another logger holds it? yes: close the file, return file_open_failure
    ↓
Reserve the new path
    ↓
Release mutex lock
```

## Sinks

`add_sink` stores a `sink_function` in the logger and returns its id.\
It returns 0 for an empty function, on a moved-from logger and inside a sink.\
Ids are unique across all loggers.

A sink gets the level and the formatted line, without a trailing newline.\
The text view a sink gets is valid only during the call.\
A sink runs on the thread that logs, which may not be the thread that added it.\
A later version may call it from another thread.

Sinks run under the global mutex, so a slow sink blocks all logging.\
A sink is not called again once `remove_sink` returns.\
`remove_sink` destroys the sink after it unlocks, so a capture that logs from its destructor does not deadlock.

### Inside a Sink

These rules apply to every logger on the thread that runs the sink:

- Log calls are dropped
- `is_enabled` returns `false`
- `add_sink`, `remove_sink` and the setters do nothing
- `set_file_output` and `set_time_format` return `error_reason::called_from_sink`
- Getters still work, without locking again

A moved-from logger behaves as described in [Logger Lifetime](#logger-lifetime), also inside a sink.

### Limits

- Don't destroy or move a logger from inside a sink
- Don't wait inside a sink for a thread that logs
- Don't log or remove a sink while holding a lock that the sink also takes.\
  For example, a GUI thread logs while holding its own mutex, and a sink running on another thread waits for that
  mutex.\
  The GUI thread waits for the logger mutex, which the sink's thread holds, so both wait forever

## Console Color

`update_color()` decides whether console lines are colored and caches the result in the logger.\
It runs in the constructor, `set_console_output` and `set_console_color`, so a log line does not read the
environment or ask the system about the terminal.

In `automatic` mode a line is colored only when all of these hold:

- The console stream is `std::cout`, `std::cerr` or `std::clog`.\
  The check compares the stream object, so a `rdbuf()` redirect is not seen
- `NO_COLOR` is unset or empty, and `TERM` is not `dumb`
- The build is not Emscripten
- `stdout` or `stderr` is a terminal (`isatty`), or on Windows a console that accepts virtual terminal mode

The level color is added around the `[LEVEL]` field only at the console write, so the file and the sinks don't get
it.\
The line is written in one go, so other output can't land inside the color.\
Color codes from the message or the time format stay in every output, see [Control Characters](#control-characters).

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
If that name is in use or already exists, also as a symlink with no target, `_2`, `_3` and so on is added before
`.log`.\
Characters in the tag other than letters, digits, `-` and `_` become `_`, and an empty tag is left out.\
The time in the name does not depend on `set_time_format`.

A default file is created exclusively, and the stream that created it is the one that is used:

- With `std::ios::noreplace`, the stream is opened with it.
- Without it (libc++ before 18), `fopen` with `"wx"` creates the file, which is then closed and opened again.\
  In a shared directory without the sticky bit, the file can be replaced in between.
- On an MSVC without it, there is only the check that the name is free.

A path you pass is truncated, and symlinks are followed.\
Log files get the process's default mode, and child processes inherit the open file.

## Thread Safety Implementation

- One global mutex covers all loggers, so their lines do not interleave on a shared console stream
- Calls that read or change logger state hold it while they do.\
  Inside a sink the thread already holds it, so getters don't lock and the other members return early.\
  A format call that is not filtered locks twice, see [Format-style Calls](#format-style-calls)
- Moving or destroying a logger while another thread uses that logger is not safe
- The console is written under the mutex.\
  A console stream that blocks also blocks all loggers, and one that logs from inside its own write deadlocks

## Cross-Platform Considerations

### Time Formatting
Local time comes from `localtime_s` on Windows and `localtime_r` on Linux and macOS, the thread-safe variants.

### Console Color
- On Windows, `automatic` and `always` enable virtual terminal mode on a standard stream that is a console.\
  The mode is not restored, other loggers and the application may still write colors to the same console
- Under Emscripten `automatic` is always plain, `isatty` can be true while the output goes to the web console

### File System Operations
- `set_file_output` creates missing parent directories for a path you pass and truncates an existing file

### Build System Integration
- The `logcoe` target requires `cxx_std_23` as an `INTERFACE` compile feature, so consumers that link it get C++23
- Library type: static
- On MinGW, consumers that link `logcoe` are linked with `-static`

## Build Stripping

For each config in `LOGCOE_STRIP_CONFIGS`, CMake defines `LOGCOE_STRIP` privately on the `logcoe` target.\
It uses a per-config generator expression, so multi-config generators strip only the listed configs.

Under `LOGCOE_STRIP` the implementation is compiled out, so a stripped build carries none of its code or shared state.\
The data members stay, because `logcoe.hpp` is the same in every config.\
The `logger` members switch to no-op stubs, so call sites compile unchanged.\
What each member returns is listed in the [README](../README.md#stripping-logging).

## Log Level Filtering

- Console, file and sinks each have a level, compared by enum order (`debug` lowest, `none` highest)
- `log_output::sink` is one level per logger, shared by its sinks
- `set_log_level(level)` sets all three, `set_log_level(level, target)` sets one
- `get_log_level()` returns the lowest level
- `get_log_level()` and `is_enabled` count the sink level only while there is a sink
- `is_enabled(log_level::none)` is `false`
- Filtering happens after the message line is built, each output drops what is below its level

### Format-style Calls
```
logger.info(fmt, args...)  (header template)
    ↓
log_format(log_level::info, ...)
    ↓
!is_enabled(log_level::info)?  yes: return, formatting is skipped
    ↓
std::vformat, without the mutex
    ↓
Acquire mutex lock
    ↓
std::vformat threw?  yes: log the reason as a logcoe error
    ↓ no
Write the message  (see Logging Process)
```

- The `debug`, `info`, `warning` and `error` overloads that take arguments are templates in `logcoe.hpp`
- A message passed alone is logged as is, braces included, and can be built at runtime
- Their first parameter is `internal::checked_format`.\
  It holds a `std::format_string`, which checks the format string at compile time, and it also rejects a string
  that leaves an argument unused.\
  Without that, `info("connected", "net")` would compile and drop `"net"`
- A `checked_format` can also be built from a `std::format_string`, which is not checked again.\
  That lets a wrapper forward its own format string
- `is_enabled` and the write each lock the mutex, one after the other, never nested
- `std::vformat` runs in the caller's thread outside the mutex, so a user `std::formatter` may log
- If it throws, the call does not.\
  `Failed to format message: <reason>` is logged at `error` instead of the message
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

- Timestamp: `strftime` format, set per logger, `%d/%m/%Y__%H:%M:%S` by default.\
  If its result doesn't fit in 255 bytes or is empty, the line uses the default format
- Level: string form of `log_level`
- Tag: the string given to the logger's constructor, left out with its brackets when empty
- Message: the text passed by the caller, with [control characters](#control-characters) escaped

### Control Characters

`make_line` builds every line, so the console, the file and the sinks get the same text:

- Control characters in the message and the tag are written as text, such as `\x07`, including the UTF-8 C1 codes.\
  Tabs and color codes stay.
- A new line in the message is followed by four spaces, and `\r\n` counts as one new line.\
  A lone `\r` is written as `\r`.
- One trailing newline of the message is dropped.
- In the tag, and in file names and time formats that logcoe's errors quote, a new line is written as `\n`.
- A line that contains a color code ends with a color reset.
- A raw byte from `0x80` to `0x9f` that is not valid UTF-8 passes through.
- The Unicode line separators `U+2028` and `U+2029` and the bidi controls pass through.
- Every color code passes through, also conceal (`ESC[8m`), which can hide the text after it in a terminal.

### Time Formats

`set_time_format` accepts standard `strftime` specifiers (with `E` and `O` where they apply), color codes, tabs and
text without control characters.\
`%n` and platform extras such as `%-d` and `%s` are rejected.\
A format with an empty result, or one over 255 bytes, is rejected too.

## Error Handling

- `file_open_failure`: the file could not be opened, its name has a NUL or can't be converted to a path (Windows),
  or another logger holds the path that it resolves to after the open.\
  File output is disabled, the previous file is already closed, and the error is logged
- `file_in_use`: another logger holds the file.\
  The logger keeps its current outputs and logs the error
- `invalid_time_format`: the current format is kept and the error is logged, see [Time Formats](#time-formats)
- `called_from_sink`: `set_file_output` or `set_time_format` was called inside a sink, nothing changes and
  nothing is logged
- A sink that throws is caught and reported, and the other sinks still run.\
  The "Sink threw an exception" report goes to the console and file only
- logcoe's own errors are logged as `[timestamp] [ERROR] [logcoe]: <message>` to the outputs of the logger
  that failed, sinks included (except the sink exception report and the output that failed to write)

### Failed Writes

- A failed console or file write, stream exceptions included, does not throw.\
  The stream is cleared and the next line tries again
- A thread cancelled with `pthread_cancel` inside a write, a flush or a formatter still unwinds out of the call
- The failure is reported once per outage to the other outputs.\
  A failure during that report is reported on the next line
- Up to about 8 KB of old lines can appear later, and one may be cut off
- A console stream that is already failed was left that way by the app.\
  It gets nothing until the app clears it
- A failed write clears the error state of the console stream, so your own check of `std::cout` no longer shows it.\
  A failed flush, when the logger lets go of the stream, leaves the state as it is
- Building a line needs memory, so a very large message can throw `std::bad_alloc` out of a log call

## Performance Characteristics

- One global mutex serializes the calls of all loggers.\
  Building the log line, I/O and sinks run under it, the `std::format` of a format call does not
- Every line written to the console or file is flushed
