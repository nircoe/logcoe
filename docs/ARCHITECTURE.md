# logcoe Architecture

How logcoe behaves beyond what the comments in [`include/logcoe.hpp`](../include/logcoe.hpp) say.

## Threads and Shared State

Each logger owns its tag, levels, console stream, log file, time format, color mode and sinks.\
All loggers share one mutex, the set of log file paths in use and the next sink id.\
These are never destroyed, so a logger destroyed late in program exit still has them.

- A line is built, written and passed to the sinks under the mutex, so lines don't interleave.
- The console and the file are flushed after every line.
- A slow sink or a blocking console stream blocks all loggers.
- A console stream that logs from inside its own write deadlocks.
- Don't move or destroy a logger while another thread uses it.

## Logger Lifetime

- A new logger logs to `std::cout` at `debug`, with color mode `automatic`, file output off and no sinks.
- A stream passed to `set_console_output` is not owned.\
  It must outlive the logging that uses it.
- Moving transfers the whole logger, including its file and sinks.
- A moved-from logger does nothing: the setters that return a result report success, `add_sink` returns 0,
  `get_log_level` returns `none`, `get_file_path` is empty and `is_enabled` is `false`.
- Sinks are destroyed with the mutex unlocked, so a capture can log from its destructor.\
  The console stream must still be alive then.

## Levels and Format Calls

Console, file and sinks each have a level, and all sinks of a logger share one.\
`set_log_level(level)` sets all three.

- A message passed alone is logged as is, braces included.
- A format call that no output accepts is not formatted.
- `std::format` runs outside the mutex, so your `std::formatter` may log.
- If formatting throws, `Failed to format message: <reason>` is logged at `error` instead.
- A filtered call still evaluates its arguments, so use `is_enabled` to skip building expensive ones:
  ```cpp
  if (log.is_enabled(logcoe::log_level::debug))
      log.debug(dump_state());
  ```

## Sinks

- A sink gets the formatted line without a trailing newline.
- Sinks run after the console and file writes, in the order they were added.
- A later version may call a sink from another thread.
- Getters work inside a sink.
- A sink that throws is reported to the console and file, and the other sinks still run.

## Message Text

Lines are `[timestamp] [LEVEL] [tag]: message`, and an empty tag is left out with its brackets.\
The timestamp is local time, `%d/%m/%Y__%H:%M:%S` by default.

- Control characters are written as text, such as `\x07`.\
  Tabs and color codes stay, and a line with a color code ends with a color reset.
- A new line in a message continues on an indented line.\
  One trailing newline is dropped.
- Raw bytes `0x80` to `0x9f` that are not valid UTF-8, `U+2028`, `U+2029` and the bidi controls pass through.
- Every color code passes through, also conceal (`ESC[8m`), which can hide the text after it in a terminal.
- `set_time_format` rejects `%n`, platform extras such as `%-d` and `%s`, and a result that is empty or over
  255 bytes.

## Console Colors

Only the `[LEVEL]` field is colored: debug gray, info green, warning yellow, error red.

- `automatic` mode also stays plain in Git Bash (mintty).
- After `freopen`, `dup2` or a later `setenv`, call `set_console_output()` again.
- A `std::cout.rdbuf()` redirect still counts as a terminal, so use `color_mode::never` there.
- On Windows, logcoe enables virtual terminal mode on the console and leaves it enabled.

## Log Files

- Paths are compared in canonical form, so a relative path, an absolute path and a symlink to one file match.
- A path is released when its logger is destroyed, disables file output or switches to another file.
- A path you pass is truncated, and symlinks are followed.
- Log files get the process's default mode, and child processes inherit the open file.

`set_file_output("")` creates `logcoe_<tag>_<time>.log`, such as `logcoe_net_2026-10-09_14-30-00.log`,
and adds `_2`, `_3` and so on if the name is taken.\
The file is created exclusively.\
The guarantee is weaker with libc++ before 18, and an MSVC without `std::ios::noreplace` only checks that the name
is free.

## Errors

| `error_reason` | What happens |
|----------------|--------------|
| `file_open_failure` | File output is turned off, the previous file is already closed |
| `file_in_use` | Another logger holds the file, current outputs are kept |
| `invalid_time_format` | The current format is kept |
| `called_from_sink` | Nothing changes and nothing is logged |

logcoe logs its own errors as `[timestamp] [ERROR] [logcoe]: <message>` to the outputs of the logger that failed.

A failed console or file write does not throw, and the next line tries again.

- The failure is reported once per outage to the other outputs.
- Up to about 8 KB of old lines can appear later, and one may be cut off.
- A console stream that your app left in a failed state gets nothing until the app clears it.
- A failed write clears the error state of the console stream, so your own check of `std::cout` no longer shows it.
- A very large message can throw `std::bad_alloc` out of a log call.

## Build Stripping

Every build type logs by default, Release included.\
`LOGCOE_STRIP_CONFIGS` lists the build configs where logcoe compiles to no-op stubs:

```bash
cmake -B build -DCMAKE_BUILD_TYPE=Release -DLOGCOE_STRIP_CONFIGS=Release
cmake -B build -DLOGCOE_STRIP_CONFIGS="Release;MinSizeRel"
```

It works per config, also with multi-config generators such as Visual Studio.\
In a stripped config, call sites compile unchanged, but nothing is logged, formatted or written to a file:

- Logging calls and setters do nothing, and the setters that return a result report success.
- `add_sink` returns 0.
- `is_enabled` returns `false` and `get_log_level` returns `log_level::none`.
- `get_file_path` returns an empty path.
