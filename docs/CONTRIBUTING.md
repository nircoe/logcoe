# Contributing to logcoe

## Build and Test

You need CMake 3.22+ and a C++23 compiler with `<expected>` and `<format>`.\
Clang needs libc++, because libstdc++'s `<expected>` is incompatible with it.

```bash
cmake -B build -DLOGCOE_BUILD_TESTS=ON
cmake --build build
./build/tests/logcoe_tests
```

Tests use [testcoe](https://github.com/nircoe/testcoe), a [GoogleTest](https://github.com/google/googletest) wrapper
that CMake downloads.\
`--help` lists the suites, `--suite=` and `--test=` run one.

A stripped config builds only `logcoe_strip_tests.cpp`, which covers the stubs:

```bash
cmake -B build/strip -DLOGCOE_BUILD_TESTS=ON -DCMAKE_BUILD_TYPE=Release -DLOGCOE_STRIP_CONFIGS=Release
cmake --build build/strip
./build/strip/tests/logcoe_tests
```

`src/test_seams.hpp` holds test-only hooks, and shared test helpers are in `tests/support/`.

## Coverage

CI fails below these floors for `src/` and `include/`: lines 99%, functions 100%, branches 92%.\
Raise a floor when coverage improves.\
Check that the lines you add or change are covered by your tests, or say why not in the PR.

## Code Style

- `snake_case` for functions, variables, types and enumerators, `m_` prefix for class and struct members
- `.clang-format` holds the formatting rules, and CI checks them
- Includes in one block: `<logcoe.hpp>` first, then third-party (`<gtest/gtest.h>`), then std
- Trailing underscore for a parameter that would shadow another identifier in scope
- Warnings are errors in the library and the tests

## Tests

- Functional tests go in `logcoe_tests.cpp`, concurrency tests in `logcoe_thread_tests.cpp`
- A new `logger` member defined in `src/logcoe.cpp` needs a no-op stub in its `LOGCOE_STRIP` branch
- Every new `logger` member needs a case in `logcoe_strip_tests.cpp`
- Name test files `*_tests.cpp` and fixtures `*Tests`
- Describe a new fixture with `TESTCOE_DESCRIBE_SUITE` in its test file, `--help` shows it

## Thread Safety

- Anything that reads or changes logger state, the log file paths or the next sink id holds the global mutex
  (`get_globals().m_mutex`).
- A public member checks the in-sink flag (`g_is_in_sink`) before it locks, because a sink runs with the mutex held.
- A new member must define what it does inside a sink.\
  Getters work there, without locking again (`lock_unless_in_sink`).
- The mutex is not recursive, so internal helpers must not take it again.
- A new feature that touches shared state needs a thread safety test.

## Pull Requests

PRs target `main` and are squash-merged, with the PR title and description as the commit message.\
Update `README.next.md` (copy it from `README.md` if it doesn't exist) and the docs when behavior changes.

The title is `[Category]: <title>` and the description is bullet points of the major changes:

```
[Time Format]: Add custom time format validation

- Validate strftime format strings before applying
- Return error for invalid formats
- Add tests for format validation
```
