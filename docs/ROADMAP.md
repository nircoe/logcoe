# logcoe Roadmap

## Version History

### [v0.2.0 - Named loggers](https://github.com/nircoe/logcoe/releases/tag/v0.2.0)
- Breaking: the free functions and `initialize`/`shutdown` are replaced by `logcoe::logger` objects
- Breaking: names are now snake_case, such as `set_log_level` and `log_level::info`
- Breaking: the per-call `source` and `flush` arguments and `flush()` are removed
- Breaking: C++23 and CMake 3.22 are required
- Breaking: the file output and time format setters return `std::expected`
- Breaking: each logger needs its own log file
- Breaking: time formats reject `%n`, platform extras and control characters other than tab
- Breaking: the CMake install rules are removed
- Breaking: on MinGW, anything linking `logcoe` is linked with `-static`
- Breaking: a new logger prints to `std::cout` at `debug` with no setup, so library loggers print too
- Breaking: multi-line messages are indented, control characters other than tabs and color codes are written as text and one trailing newline is dropped
- Format-style calls such as `info("{} files", 12)`, where an unused argument fails to compile
- A log level for each output, and `is_enabled(level)` to skip building costly messages
- Custom sinks
- Console colors, and color codes in time formats
- Opt-in stripping of all logging with `LOGCOE_STRIP_CONFIGS`
- `get_file_path()` returns the path of the open log file
- `set_file_output` creates missing parent directories
- Console and file write failures are reported to the other outputs

### [v0.1.1 - Fixes and Polish](https://github.com/nircoe/logcoe/releases/tag/v0.1.1)

### [v0.1.0 - Initial Release](https://github.com/nircoe/logcoe/releases/tag/v0.1.0)

## Future Plans

- Asynchronous logging
- Log file rotation

## Feature Requests

Open an issue on GitHub with the "enhancement" label, or write to games@nircoe.com.

## Versioning

logcoe follows [Semantic Versioning](https://semver.org/).
