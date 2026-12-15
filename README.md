# logcoe

Thread-safe C++ logging library with console and file output and a configurable time format.

[![Windows](https://github.com/nircoe/logcoe/actions/workflows/ci-windows.yml/badge.svg)](https://github.com/nircoe/logcoe/actions/workflows/ci-windows.yml)
[![Linux](https://github.com/nircoe/logcoe/actions/workflows/ci-linux.yml/badge.svg)](https://github.com/nircoe/logcoe/actions/workflows/ci-linux.yml)
[![macOS](https://github.com/nircoe/logcoe/actions/workflows/ci-macos.yml/badge.svg)](https://github.com/nircoe/logcoe/actions/workflows/ci-macos.yml)

## What is logcoe?

logcoe is a small thread-safe C++ logging library. It writes to the console, to a file or to both:

```
[06/07/2025__14:30:25] [INFO] [server]: Application started successfully
[06/07/2025__14:30:25] [DEBUG] [server]: Connecting to server 192.168.1.100
[06/07/2025__14:30:26] [WARNING] [server]: Connection timeout, retrying...
[06/07/2025__14:30:27] [ERROR] [server]: Failed to open configuration file
```

## Dependencies

No third-party libraries. Building the tests fetches [testcoe](https://github.com/nircoe/testcoe) from source.
Toolchain versions are under [Requirements](#requirements).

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

int main()
{
    // Initialize with INFO level, no default source (empty string), console enabled, file disabled
    // logs will be printed as [timestamp] [log_level]: <log_message>
    logcoe::initialize(logcoe::log_level::info, std::string{}, true, false);

    logcoe::info("Application started");
    logcoe::info("Loaded {} files in {} ms", 12, 340);
    logcoe::warning("This is a warning message");
    logcoe::error("Critical error occurred");

    logcoe::shutdown();
    return 0;
}
```

### 3. Advanced configuration

```cpp
#include <logcoe.hpp>
#include <fstream>

int main()
{
    // Enable both console and file output with DEBUG level and default source as logcoe
    // logs will be printed as [timestamp] [log_level] [logcoe]: <log_message>
    logcoe::initialize(logcoe::log_level::debug, "logcoe", true, true, "app.log");

    // Customize time format
    if (!logcoe::set_time_format("%H:%M:%S"))
        return 1;

    logcoe::debug("Debugging network connection");
    logcoe::info("User {} logged in", 42);

    // Redirect console to custom stream
    std::ofstream custom_log("custom.log");
    logcoe::set_console_output(custom_log);

    // Change log level at runtime
    logcoe::set_log_level(logcoe::log_level::warning);

    // Set one output only: the console stays at WARNING, the file gets everything
    logcoe::set_log_level(logcoe::log_level::debug, logcoe::log_output::file);

    logcoe::shutdown();
    return 0;
}
```

## Features

- Thread-safe, one mutex guards every call
- Log levels debug, info, warning and error, filtered at runtime
- Console and file output at the same time, each with its own log level
- Log level, console stream, log file and time format can change at runtime
- One public header, built as a static library
- Windows, Linux and macOS
- Can compile to no-op stubs for chosen build configs, see [Stripping Logging](#stripping-logging)

## API Reference

All functions are declared in `include/logcoe.hpp`, with their default arguments.

- `initialize` can be called more than once. Later calls ignore their arguments and only raise a counter.
  Logging stops after the matching number of `shutdown` calls.
- The logging functions and the setters do nothing before `initialize`.
- Console and file each have a level. `initialize` and `set_log_level(level)` set both,
  `set_log_level(level, target)` sets one. `get_log_level(target)` returns that output's level,
  `get_log_level()` the lower of the two.
- `debug`, `info`, `warning` and `error` take either one message, or a `std::format` string and arguments.
- A message passed alone is logged as is, braces included, and can be built at runtime.
- A format string is checked at compile time. It must be a compile-time constant that uses every argument,
  so `info("connected", "net")` does not build. A wrapper can forward its own `std::format_string` parameter.
- A format call that no enabled output accepts is not formatted, including before `initialize`.
  A `std::formatter` that throws propagates out of the call.
- The source tag is the `default_source` passed to `initialize`.
- Every logged message is flushed right away.
- `is_enabled(level)` returns `true` if the library is initialized and at least one enabled output accepts the level.
  It is `false` for `log_level::none`. A filtered format call still evaluates its arguments,
  so use `is_enabled` to skip building expensive ones:
  ```cpp
  if (logcoe::is_enabled(logcoe::log_level::debug))
      logcoe::debug(dump_state());
  ```
- The public header includes `<format>`.
- `set_file_output` and `set_time_format` return `std::expected<void, logcoe::error_reason>`.
- `set_file_output`, `set_time_format`, `is_initialized`, `get_log_level` and `is_enabled` are `[[nodiscard]]`.
- `error_reason` is `file_open_failure`, `invalid_time_format` or `not_initialized`.
  Both functions return `not_initialized` when called before `initialize`.
- Time formats use `strftime` syntax.

## Log Levels

| Level | Value | Description |
|-------|-------|-------------|
| `debug` | 0 | Detailed diagnostic information |
| `info` | 1 | General application information |
| `warning` | 2 | Warning conditions that should be noted |
| `error` | 3 | Error conditions that affect functionality |
| `none` | 4 | Disable all logging |

## Thread Safety

All functions can be called from any thread. A single mutex is held for the whole of each call,
see [Architecture](docs/ARCHITECTURE.md).

## Requirements

- Compiler: C++23 with `<expected>` and `<format>`
  (GCC 13+, Clang 17+ with libc++, Apple Clang from Xcode 15.3+, MSVC 2022 17.3+)
- Build system: CMake 3.22+
- Platforms: Windows, Linux, macOS

## Stripping Logging

Every build type logs by default, Release included. Older versions stripped logging from any build that defined
`NDEBUG`, so a Release build now logs where it used to log nothing.

`LOGCOE_STRIP_CONFIGS` is a list of build configs where logcoe compiles to no-op stubs. It is empty by default:

```bash
cmake -B build -DCMAKE_BUILD_TYPE=Release -DLOGCOE_STRIP_CONFIGS=Release
cmake -B build -DLOGCOE_STRIP_CONFIGS="Release;MinSizeRel"
```

The option works per config, so a multi-config generator such as Visual Studio strips only the listed configs.
In a stripped config every function is a no-op stub. Call sites compile unchanged, but nothing is logged,
formatted or written to a file:

- `initialize`, `debug`/`info`/`warning`/`error`, `shutdown` and the other setters do nothing.
  Format calls return early because `is_enabled` returns `false`, so they do not format.
- `is_initialized()` and `is_enabled(level)` return `false`.
- `get_log_level()` and `get_log_level(target)` return `log_level::none`.
- `set_file_output(...)` returns success and never creates a file.
- `set_time_format(...)` returns success.

## Documentation

- [Architecture](docs/ARCHITECTURE.md): how it works
- [Contributing](docs/CONTRIBUTING.md): build, test and PR rules
- [Roadmap](docs/ROADMAP.md): version history and planned features

## License

MIT License, see [LICENSE](LICENSE).
