# Contributing to logcoe

## Development Setup

### Prerequisites
- CMake 3.22+
- C++23 compiler with `<expected>` and `<format>` (GCC 13+, Clang 17+ with libc++, Xcode 15.3+, MSVC 2022 17.3+)
- Git.\
  When `LOGCOE_BUILD_TESTS` is ON, CMake downloads [testcoe](https://github.com/nircoe/testcoe), a test runner
  library, which fetches [GoogleTest](https://github.com/google/googletest) with Git

### Building from Source

```bash
git clone https://github.com/nircoe/logcoe.git
cd logcoe
mkdir build && cd build
cmake -DLOGCOE_BUILD_TESTS=ON ..
cmake --build .
```

### Running Tests

Tests use [testcoe](https://github.com/nircoe/testcoe), a [GoogleTest](https://github.com/google/googletest) wrapper.\
There is one executable, `logcoe_tests`.\
Its sources depend on the config:

- A normal config builds the functional and thread suites
- A stripped config (listed in `LOGCOE_STRIP_CONFIGS`) builds only `logcoe_strip_tests.cpp`, which covers the stubs

```bash
# Normal build
./tests/logcoe_tests

# Stripped build, run the same way
cmake -DLOGCOE_BUILD_TESTS=ON -DCMAKE_BUILD_TYPE=Release -DLOGCOE_STRIP_CONFIGS=Release ..
cmake --build .
./tests/logcoe_tests
```

`--help` lists the suites of the build.

```bash
./tests/logcoe_tests --help
./tests/logcoe_tests --suite=LogcoeThreadTests
./tests/logcoe_tests --test=LogcoeThreadTests.ConcurrentFileLogging
```

## Project Structure

```
logcoe/
├── .clang-format                       # Formatting rules
├── cmake/
│   ├── logcoe_config.cmake             # Includes the other cmake files
│   ├── testcoe.cmake                   # Fetches testcoe from source
│   └── utils.cmake                     # Warning flags, MinGW static runtime
├── include/
│   └── logcoe.hpp                      # Public API header
├── src/
│   ├── logcoe.cpp                      # Implementation
│   └── test_seams.hpp                  # Test-only hooks
├── tests/
│   ├── CMakeLists.txt
│   ├── main.cpp                        # Test runner
│   ├── logcoe_tests.cpp                # Functional tests
│   ├── logcoe_thread_tests.cpp         # Thread safety tests
│   ├── logcoe_strip_tests.cpp          # Stub tests, stripped configs only
│   └── support/
│       ├── console_guard.hpp           # Restores the console and forces terminal detection
│       └── counted_value.hpp           # Counts how often a value is formatted
├── docs/
└── .github/workflows/
```

## Continuous Integration

GitHub Actions runs on pushes to `main` and on pull requests to `main`, skipping draft PRs.\
Compilers are the ones on the GitHub runners, versions are not pinned, except Linux Clang (22).\
The Linux jobs run on `ubuntu-26.04`.\
The Linux Clang job builds with libc++, because libstdc++'s `<expected>` is incompatible with Clang.

- Windows: MSVC, MinGW (GCC)
- Linux: GCC, Clang with libc++, Code Coverage (GCC, Debug), Format Check,
  Sanitizers (GCC, Debug, ASan and UBSan)
- macOS: Apple Clang

The Release jobs also build a second dir with `-DLOGCOE_STRIP_CONFIGS=Release` for the stub tests, and check that
the stub suite is in the binary.\
CI does not run benchmarks.

### Coverage

The Linux coverage job builds with GCC Debug and `--coverage`,
and reports with [`gcovr`](https://github.com/gcovr/gcovr).\
It covers `src/` and `include/` only.\
The job fails below a floor: lines 99%, functions 100%, branches 92%.\
The floor sits just under the current numbers, raise it when coverage improves.\
The report uses `--merge-lines`, which sums the counts of template instantiations of the same line.

- The job summary has a per-file table of line, function and branch coverage.
- The full HTML report is one file with per-line detail and opens in the browser.
- On PRs from this repo, a comment shows the totals and links the report.\
  It updates in place on each push.\
  PRs from forks and from Dependabot get no comment, their token is read-only.

Check that the lines you add or change are covered by your tests, or say why not in the PR.

## Making Changes

### Code Style
- `snake_case` for functions, variables, types, and enumerators
- `m_` prefix for class and struct members
- Allman braces (opening brace on its own line), 4-space indent
- Includes in one block: `<logcoe.hpp>` first, then third-party (`<gtest/gtest.h>`), then std
- `.clang-format` encodes the formatting rules, the CI format check enforces them
- Trailing underscore for a parameter that would shadow another identifier in scope
- Lines under 120 characters
- Warnings are errors in the library and the tests (`-Werror -Wall -Wextra -Wpedantic`, `/W4 /WX` on MSVC)

### Testing Guidelines
- Put functional tests in `logcoe_tests.cpp` and concurrency tests in `logcoe_thread_tests.cpp`
- A new `logger` member defined in `src/logcoe.cpp` needs a no-op stub in its `LOGCOE_STRIP` branch
- Every new `logger` member needs a case in `logcoe_strip_tests.cpp`
- Name test files `*_tests.cpp` and fixtures `*Tests`
- Add a new fixture to the suite list in the help text of `tests/main.cpp`

### Pull Request Process

PRs target `main` and are squash-merged.\
Update `README.next.md` (copy it from `README.md` if it doesn't exist) and the docs when behavior changes.

### Commit Messages
- PR title: `[Category]: <title>`
- PR description: the major changes as bullet points
- The squashed commit uses the PR title as its title and the PR description as its message

Example:
```
[Time Format]: Add custom time format validation

- Validate strftime format strings before applying
- Return error for invalid formats
- Add tests for format validation
```

## Thread Safety Guidelines

1. Every function that accesses logger state, the log file registry or the next sink id holds the global mutex
   (`get_globals().m_mutex`) while it does.
2. A public member checks the in-sink flag (`g_is_in_sink`) before it locks.\
   A sink runs with the mutex already held.
3. A new member must define what it does inside a sink.\
   Getters work there, without locking again (`lock_unless_in_sink`).
4. Do not nest locks.\
   The single mutex is not recursive, so internal helpers must not take it again.
5. Add a thread safety test for new features that touch shared state.
