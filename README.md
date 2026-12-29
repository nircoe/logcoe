# logcoe

Thread-safe C++ logging library with named loggers that write to the console, a file and your own sinks.

[![Windows](https://github.com/nircoe/logcoe/actions/workflows/ci-windows.yml/badge.svg)](https://github.com/nircoe/logcoe/actions/workflows/ci-windows.yml)
[![Linux](https://github.com/nircoe/logcoe/actions/workflows/ci-linux.yml/badge.svg)](https://github.com/nircoe/logcoe/actions/workflows/ci-linux.yml)
[![macOS](https://github.com/nircoe/logcoe/actions/workflows/ci-macos.yml/badge.svg)](https://github.com/nircoe/logcoe/actions/workflows/ci-macos.yml)

```
[06/07/2025__14:30:25] [INFO] [app]: Application started
[06/07/2025__14:30:25] [DEBUG] [net]: Connecting to server 192.168.1.100
[06/07/2025__14:30:26] [WARNING] [net]: Connection timeout, retrying...
[06/07/2025__14:30:27] [ERROR] [app]: Failed to open configuration file
```

## Requirements

- C++23 compiler with `<expected>` and `<format>`
  (GCC 13+, Clang 17+ with libc++, Apple Clang from Xcode 15.3+, MSVC 2022 17.3+)
- CMake 3.22+
- Windows, Linux or macOS

## Install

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

## Example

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

## Features

- Named loggers, each with its own tag, log levels, outputs and time format
- A logger can be shared between threads
- `debug`, `info`, `warning` and `error` levels, set for each output and changeable at runtime
- `std::format` style arguments
- Custom sinks: callbacks that get each formatted line
- Console colors by level on a terminal
- All logging can be [compiled out](docs/ARCHITECTURE.md#build-stripping) of the build configs you choose

## Documentation

- [`include/logcoe.hpp`](include/logcoe.hpp): the API
- [Architecture](docs/ARCHITECTURE.md): behavior in detail
- [Contributing](docs/CONTRIBUTING.md): build, test and PR rules
- [Roadmap](docs/ROADMAP.md): version history and planned features
- [Security](SECURITY.md): how to report a vulnerability

## License

MIT License, see [LICENSE](LICENSE).
