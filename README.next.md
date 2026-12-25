> [!IMPORTANT]
> **This is the README of the next version, which is not released yet.**\
> For the latest release, read [README.md](README.md).

# logcoe

Thread-safe C++ logging library with named loggers, console and file output and a configurable time format.

[![Windows](https://github.com/nircoe/logcoe/actions/workflows/ci-windows.yml/badge.svg)](https://github.com/nircoe/logcoe/actions/workflows/ci-windows.yml)
[![Linux](https://github.com/nircoe/logcoe/actions/workflows/ci-linux.yml/badge.svg)](https://github.com/nircoe/logcoe/actions/workflows/ci-linux.yml)
[![macOS](https://github.com/nircoe/logcoe/actions/workflows/ci-macos.yml/badge.svg)](https://github.com/nircoe/logcoe/actions/workflows/ci-macos.yml)

## What is logcoe?

Each logger has its own tag and writes to the console, to a file or to both:

```
[06/07/2025__14:30:25] [INFO] [game]: Application started
[06/07/2025__14:30:25] [DEBUG] [net]: Connecting to server 192.168.1.100
[06/07/2025__14:30:26] [WARNING] [net]: Connection timeout, retrying...
[06/07/2025__14:30:27] [ERROR] [game]: Failed to open configuration file
```

## Quick Start

### 1. Add to your project (CMake)

```cmake
include(FetchContent)
FetchContent_Declare(
    logcoe
    GIT_REPOSITORY https://github.com/nircoe/logcoe.git
    GIT_TAG v0.1.1
)
FetchContent_MakeAvailable(logcoe)

target_link_libraries(your_target PRIVATE logcoe)
```

Linking `logcoe` turns on C++23 for `your_target`, so you don't have to set `CMAKE_CXX_STANDARD` yourself.

### 2. Use in your application

```cpp
#include <logcoe.hpp>

// A library's logger. It logs to the console only, which is the default
logcoe::logger net{"net"};

int main()
{
    // The game's logger logs to the console and to a file
    logcoe::logger game{"game"};
    if (!game.set_file_output("game.log"))
        return 1;

    game.info("Application started");
    game.info("Loaded {} files in {} ms", 12, 340);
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
- Log level, console stream, log file and time format can change at runtime
- One public header, built as a static library
- Windows, Linux and macOS
- Can compile to no-op stubs for chosen build configs, see [Stripping Logging](#stripping-logging)

## API Reference

Everything is declared in [`include/logcoe.hpp`](include/logcoe.hpp).

- Create a `logcoe::logger` with its tag.\
  There is no default logger.
- A new logger logs to `std::cout` at `debug`, with file output off.
- `debug`, `info`, `warning` and `error` take either one message, or a `std::format` string and arguments.
- `set_file_output` and `set_time_format` return `std::expected<void, logcoe::error_reason>`.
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

## Thread Safety

A logger can be shared between threads, and different loggers can be used from different threads.\
Don't move or destroy a logger while another thread uses it.\
See [Architecture](docs/ARCHITECTURE.md) for how calls are locked.

## Requirements

- Compiler: C++23 with `<expected>` and `<format>`
  (GCC 13+, Clang 17+ with libc++, Apple Clang from Xcode 15.3+, MSVC 2022 17.3+)
- Build system: CMake 3.22+
- Platforms: Windows, Linux, macOS

## Stripping Logging

Every build type logs by default, Release included.\
Older versions stripped logging from any build that defined `NDEBUG`, so a Release build now logs where it used
to log nothing.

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
- `is_enabled(level)` returns `false`, so format calls don't format.
- `get_log_level()` and `get_log_level(target)` return `log_level::none`.
- `set_file_output(...)` returns success and never creates a file, so it never returns `file_in_use`.
- `set_time_format(...)` returns success.
- `get_file_path()` returns an empty path.

## Documentation

- [Architecture](docs/ARCHITECTURE.md): how it works
- [Contributing](docs/CONTRIBUTING.md): build, test and PR rules
- [Roadmap](docs/ROADMAP.md): version history and planned features

## License

MIT License, see [LICENSE](LICENSE).
