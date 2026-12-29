# logcoe

Thread-safe C++ logging library with named loggers, console, file and custom sink output and a configurable time format.

[![Windows](https://github.com/nircoe/logcoe/actions/workflows/ci-windows.yml/badge.svg)](https://github.com/nircoe/logcoe/actions/workflows/ci-windows.yml)
[![Linux](https://github.com/nircoe/logcoe/actions/workflows/ci-linux.yml/badge.svg)](https://github.com/nircoe/logcoe/actions/workflows/ci-linux.yml)
[![macOS](https://github.com/nircoe/logcoe/actions/workflows/ci-macos.yml/badge.svg)](https://github.com/nircoe/logcoe/actions/workflows/ci-macos.yml)

## What is logcoe?

Each logger has its own tag and writes to the console, to a file, to your own sinks or to any mix of them:

```
[06/07/2025__14:30:25] [INFO] [app]: Application started
[06/07/2025__14:30:25] [DEBUG] [net]: Connecting to server 192.168.1.100
[06/07/2025__14:30:26] [WARNING] [net]: Connection timeout, retrying...
[06/07/2025__14:30:27] [ERROR] [app]: Failed to open configuration file
```

## Quick Start

### 1. Add to your project (CMake)

```cmake
include(FetchContent)
FetchContent_Declare(
    logcoe
    # Use one of the two options below, not both.
    # Option 1: the release archive
    URL https://github.com/nircoe/logcoe/archive/refs/tags/v0.2.0.tar.gz
    # Option 2: git clone. Delete the URL line above and uncomment the next two lines
    # GIT_REPOSITORY https://github.com/nircoe/logcoe.git
    # GIT_TAG v0.2.0
)
FetchContent_MakeAvailable(logcoe)

target_link_libraries(your_target PRIVATE logcoe)
```

Linking `logcoe` turns on C++23 for `your_target`, so you don't have to set `CMAKE_CXX_STANDARD` yourself.\
On MinGW it also links `your_target` statically.

### 2. Use in your application

```cpp
#include <logcoe.hpp>

// A library's logger. It logs to the console only, which is the default
logcoe::logger net{"net"};

int main()
{
    // The application's logger logs to the console and to a file
    logcoe::logger app{"app"};
    if (!app.set_file_output("app.log"))
        return 1;

    app.info("Application started");
    app.info("Loaded {} files in {} ms", 12, 340);
    net.warning("Retry {} of {}", 1, 3);
    return 0;
}
```

### 3. Advanced configuration

```cpp
#include <logcoe.hpp>
#include <fstream>

int main()
{
    // A console stream must outlive the logging that uses it
    std::ofstream custom_log("custom.log");

    logcoe::logger app{"app"};
    app.set_console_output(custom_log);

    if (!app.set_time_format("%H:%M:%S"))
        return 1;

    // Change the log level at runtime
    app.set_log_level(logcoe::log_level::warning);

    // Set one output only: the console stays at WARNING, the file gets everything
    app.set_log_level(logcoe::log_level::debug, logcoe::log_output::file);

    if (!app.set_file_output("app.log"))
        return 1;

    // Two loggers can't share a log file
    logcoe::logger other{"other"};
    const auto result = other.set_file_output("app.log");
    if (!result && result.error() == logcoe::error_reason::file_in_use)
        other.warning("app.log is taken, logging to the console only");

    return 0;
}
```

## Features

- Named loggers, each with its own tag, log levels, outputs and time format
- Thread-safe
- Log levels debug, info, warning and error, filtered at runtime
- Console and file output at the same time, each with its own log level
- [Console colors](#console-colors) by log level
- [Custom sinks](#custom-sinks): callbacks that get each formatted line, with one log level per logger
- Log levels, console stream, log file, time format and sinks can change at runtime
- One public header, built as a static library
- Windows, Linux and macOS
- Can compile to no-op stubs for chosen build configs, see [Stripping Logging](#stripping-logging)

## API Reference

Everything is declared in [`include/logcoe.hpp`](include/logcoe.hpp).

- Create a `logcoe::logger` with its tag.\
  There is no default logger.
- A new logger logs to `std::cout` at `debug`, with automatic [colors](#console-colors), file output off and no sinks.
- `debug`, `info`, `warning` and `error` take either one message, or a `std::format` string and arguments.
- `set_file_output` and `set_time_format` return `std::expected<void, logcoe::error_reason>`.
- `add_sink` returns a `logcoe::sink_id`, pass it to `remove_sink` to remove the sink.\
  It returns 0 when nothing was added: an empty function, a moved-from logger or a call from inside a sink.
- `get_file_path` returns the absolute path of the open log file, for example to attach it to a bug report.\
  It is empty when file output is off.

Format checks, level filtering and error handling are described in [Architecture](docs/ARCHITECTURE.md).

## Log Levels

| Level | Value | Description |
|-------|-------|-------------|
| `debug` | 0 | Detailed diagnostic information |
| `info` | 1 | General application information |
| `warning` | 2 | Warning conditions that should be noted |
| `error` | 3 | Error conditions that affect functionality |
| `none` | 4 | Disable all logging |

## Console Colors

The `[LEVEL]` field of a console line is colored: debug gray, info green, warning yellow, error red.\
File and sink text get no level color.\
Color codes from the message or the time format stay in every output and mode, see [Security Notes](#security-notes).

`set_console_color()` sets the mode of one logger:

```cpp
logcoe::logger app{"app"};
app.set_console_color(logcoe::color_mode::never);
```

- `automatic` (default) colors only `std::cout`, `std::cerr` and `std::clog` on a terminal.
- `always` colors any console stream.
- `never` turns colors off.

In `automatic` mode:

- A non-empty `NO_COLOR` or `TERM=dumb` turns colors off.
- Web (Emscripten) builds and Git Bash (mintty) stay plain.
- The check runs when the logger is made and when the stream or the mode is set.\
  After `freopen`, `dup2` or a later `setenv`, call `set_console_output()` again.
- A `std::cout.rdbuf()` redirect still counts as a terminal, so use `never` there.

On Windows, logcoe enables virtual terminal mode on the console and leaves it enabled.

## Custom Sinks

A sink is a callback that gets a logger's lines:

```cpp
#include <logcoe.hpp>
#include <string>
#include <string_view>
#include <vector>

int main()
{
    // What a sink captures must stay valid until the sink is removed
    std::vector<std::string> lines;
    logcoe::logger app{"app"};

    // The text view is valid only during the call, so copy what you keep
    const logcoe::sink_id id =
        app.add_sink([&lines](logcoe::log_level, std::string_view line) { lines.emplace_back(line); });

    // The sinks get warnings and errors only
    app.set_log_level(logcoe::log_level::warning, logcoe::log_output::sink);
    app.warning("Low memory");

    app.remove_sink(id);
    return lines.size() == 1 ? 0 : 1;
}
```

- The line is the formatted line, without a trailing newline.
- All sinks of a logger share one level, `log_output::sink`.
- A sink runs on the thread that logs, which may not be the thread that added it.\
  A later version may call it from another thread.
- The text view a sink gets is valid only during the call.
- Sinks run under the one lock that all loggers share, so a slow sink blocks all logging.
- A sink is not called again once `remove_sink` returns.
- A sink also gets logcoe's own error messages, except `Sink threw an exception`.
- An exception thrown by a sink is caught and reported to the console and file, and the other sinks still run.

Inside a sink, for every logger on that thread:

- Log calls are dropped.
- `is_enabled` returns `false`.
- `add_sink`, `remove_sink` and the setters do nothing.
- `set_file_output` and `set_time_format` return `error_reason::called_from_sink`.
- Getters still work.

Limits:

- Don't destroy or move a logger from inside a sink.
- Don't wait inside a sink for a thread that logs.
- Don't log or remove a sink while holding a lock that the sink also takes.\
  For example, a GUI thread logs while holding its own mutex, and a sink running on another thread waits for that
  mutex, so both wait forever.

## Thread Safety

A logger can be shared between threads, and different loggers can be used from different threads.\
Don't move or destroy a logger while another thread uses it.\
Sinks have more rules, see [Custom Sinks](#custom-sinks).\
See [Architecture](docs/ARCHITECTURE.md) for how calls are locked.

## Requirements

- Compiler: C++23 with `<expected>` and `<format>`
  (GCC 13+, Clang 17+ with libc++, Apple Clang from Xcode 15.3+, MSVC 2022 17.3+)
- Build system: CMake 3.22+
- Platforms: Windows, Linux, macOS

## Stripping Logging

Every build type logs by default, Release included.

`LOGCOE_STRIP_CONFIGS` is a list of build configs where logcoe compiles to no-op stubs.\
It is empty by default:

```bash
cmake -B build -DCMAKE_BUILD_TYPE=Release -DLOGCOE_STRIP_CONFIGS=Release
cmake -B build -DLOGCOE_STRIP_CONFIGS="Release;MinSizeRel"
```

The option works per config, so a multi-config generator such as Visual Studio strips only the listed configs.\
In a stripped config every `logger` member is a no-op stub.\
Call sites compile unchanged, but nothing is logged, formatted or written to a file:

- Logging calls and setters do nothing.
- `add_sink` adds nothing and returns 0, and `remove_sink` does nothing.
- `error_reason::called_from_sink` is never returned.
- `is_enabled(level)` returns `false`, so format calls don't format.
- `get_log_level()` and `get_log_level(target)` return `log_level::none`.
- `set_file_output(...)` returns success and never creates a file, so it never returns `file_in_use`.
- `set_time_format(...)` returns success.
- `get_file_path()` returns an empty path.

## Security Notes

- Control characters in a message, tag or logged file name are written as text, such as `\x07`.\
  Color codes and tabs stay, and a line with a color code ends with a color reset.
- A new line in a message continues on an indented line, also in the file and the sinks.\
  One trailing newline is dropped.
- A raw byte from `0x80` to `0x9f` that is not valid UTF-8 passes through.
- The Unicode line separators `U+2028` and `U+2029` and the bidi controls pass through.
- Every color code passes through, also conceal (`ESC[8m`), which can hide the text after it in a terminal.
- `set_time_format` takes standard `strftime` specifiers except `%n`, color codes, tabs and plain text.\
  `%-d`, `%s` and other platform extras are rejected, so a format that used them now fails.
- A console stream that blocks also blocks all loggers, and one that logs from inside its own write deadlocks.
- A console stream that your app left in a failed state gets nothing until the app clears it.
- After failed writes, up to about 8 KB of old lines can appear later, and one may be cut off.
- A failed write clears the error state of the console stream, so your own check of `std::cout` no longer shows it.
- A very large message can throw `std::bad_alloc` out of a log call.
- Log files get the process's default mode, and child processes inherit the open file.
- A path you pass to `set_file_output` is truncated, and symlinks are followed.
- `set_file_output("")` picks a file name and creates the file exclusively.\
  The guarantee is weaker with libc++ before 18.\
  An MSVC without `std::ios::noreplace` only checks that the name is free.

## Documentation

- [Architecture](docs/ARCHITECTURE.md): how it works
- [Contributing](docs/CONTRIBUTING.md): build, test and PR rules
- [Roadmap](docs/ROADMAP.md): version history and planned features
- [Security](SECURITY.md): how to report a vulnerability

## License

MIT License, see [LICENSE](LICENSE).
