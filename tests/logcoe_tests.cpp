#include <logcoe.hpp>
#include <gtest/gtest.h>
#include <support/console_guard.hpp>
#include <support/counted_value.hpp>
#include <test_seams.hpp>
#include <testcoe.hpp>
#include <algorithm>
#include <atomic>
#include <chrono>
#include <cstddef>
#include <ctime>
#include <expected>
#include <filesystem>
#include <format>
#include <fstream>
#include <ios>
#include <iostream>
#include <iterator>
#include <memory>
#include <optional>
#include <ostream>
#include <regex>
#include <sstream>
#include <stdexcept>
#include <streambuf>
#include <string>
#include <string_view>
#include <system_error>
#include <thread>
#include <utility>
#include <vector>
#ifndef _WIN32
    #include <sys/resource.h>
    #include <csignal>
#endif
#if defined(__GLIBCXX__) && !defined(_WIN32)
    #include <pthread.h>
#endif

using namespace test_utils;

//==============================================================================
//                        Test Helpers
//==============================================================================

namespace
{
    class sync_counting_buf : public std::streambuf
    {
        int m_sync_count = 0;

    public:
        int sync_count() const { return m_sync_count; }
        void reset() { m_sync_count = 0; }

    protected:
        int_type overflow(int_type ch) override { return traits_type::not_eof(ch); }
        int sync() override
        {
            ++m_sync_count;
            return 0;
        }
    };

    template <typename... args_t>
    void forward_info(logcoe::logger &log, std::format_string<args_t...> fmt, args_t &&...args)
    {
        log.info(fmt, std::forward<args_t>(args)...);
    }

    logcoe::logger g_namespace_logger("namespace");

    std::string read_file(const std::string &filename)
    {
        std::ifstream file(filename);
        return std::string(std::istreambuf_iterator<char>(file), std::istreambuf_iterator<char>());
    }

    bool is_in_use(const std::expected<void, logcoe::error_reason> &result)
    {
        return !result.has_value() && result.error() == logcoe::error_reason::file_in_use;
    }

    logcoe::sink_function record_to(std::vector<std::string> &lines)
    {
        return [&lines](logcoe::log_level, std::string_view text) { lines.emplace_back(text); };
    }

    class logs_on_destroy
    {
        logcoe::logger &m_log;

    public:
        explicit logs_on_destroy(logcoe::logger &log) : m_log(log) { }
        ~logs_on_destroy() { m_log.info("capture destroyed"); }
        logs_on_destroy(const logs_on_destroy &) = delete;
        logs_on_destroy &operator=(const logs_on_destroy &) = delete;
    };
    // Fails every write while m_is_failing is set
    class failing_buf : public std::stringbuf
    {
    public:
        bool m_is_failing = false;

    protected:
        std::streamsize xsputn(const char *text, std::streamsize count) override
        {
            return m_is_failing ? 0 : std::stringbuf::xsputn(text, count);
        }
        int_type overflow(int_type ch) override
        {
            return m_is_failing ? traits_type::eof() : std::stringbuf::overflow(ch);
        }
    };

    class unflushable_buf : public std::stringbuf
    {
    protected:
        int sync() override { return -1; }
    };

#if defined(__GLIBCXX__) && !defined(_WIN32)
    void cancel_this_thread()
    {
        pthread_cancel(pthread_self());
        pthread_testcancel();
    }

    // Cancels the thread that writes or flushes
    class cancelling_buf : public std::stringbuf
    {
    protected:
        std::streamsize xsputn(const char *, std::streamsize count) override
        {
            cancel_this_thread();
            return count;
        }
        int sync() override
        {
            cancel_this_thread();
            return 0;
        }
    };

    struct cancelling
    {
    };
#endif

    // Fails only the writes that hold m_text
    class rejecting_buf : public std::stringbuf
    {
    public:
        std::string m_text;

    protected:
        std::streamsize xsputn(const char *text, std::streamsize count) override
        {
            if (std::string_view(text, static_cast<std::size_t>(count)).contains(m_text)) return 0;
            return std::stringbuf::xsputn(text, count);
        }
    };

    struct unformattable
    {
    };

    class time_guard
    {
    public:
        explicit time_guard(std::time_t time) { logcoe::internal::force_time(time); }
        ~time_guard() { logcoe::internal::force_time(std::nullopt); }
        time_guard(const time_guard &) = delete;
        time_guard &operator=(const time_guard &) = delete;
    };

#ifndef _WIN32
    // Makes every write past the limit fail. Only the soft limit changes, so it can be raised back
    class file_size_guard
    {
        rlimit m_old_limit{};
        void (*m_old_handler)(int) = std::signal(SIGXFSZ, SIG_IGN);

    public:
        explicit file_size_guard(rlim_t limit)
        {
            getrlimit(RLIMIT_FSIZE, &m_old_limit);
            const rlimit new_limit{limit, m_old_limit.rlim_max};
            setrlimit(RLIMIT_FSIZE, &new_limit);
        }
        ~file_size_guard()
        {
            setrlimit(RLIMIT_FSIZE, &m_old_limit);
            std::signal(SIGXFSZ, m_old_handler);
        }
        file_size_guard(const file_size_guard &) = delete;
        file_size_guard &operator=(const file_size_guard &) = delete;
    };
#endif

    std::size_t count_of(std::string_view text, std::string_view part)
    {
        std::size_t count = 0;
        for (auto at = text.find(part); at != std::string_view::npos; at = text.find(part, at + part.size()))
            ++count;
        return count;
    }
} // namespace

// Throws something that is not a std::exception
template <> struct std::formatter<unformattable> : std::formatter<std::string_view>
{
    auto format(unformattable, std::format_context &) const -> std::format_context::iterator { throw 7; }
};

#if defined(__GLIBCXX__) && !defined(_WIN32)
template <> struct std::formatter<cancelling> : std::formatter<std::string_view>
{
    auto format(cancelling, std::format_context &context) const -> std::format_context::iterator
    {
        cancel_this_thread();
        return context.out();
    }
};
#endif

//==============================================================================
//                    LogcoeTests - Functional behavior
//==============================================================================

TESTCOE_DESCRIBE_SUITE(LogcoeTests, "Functional tests");

class LogcoeTests : public ::testing::Test
{
protected:
    std::stringstream m_test_stream;
    std::vector<std::string> m_files;

    std::string unique_file()
    {
        static std::atomic<int> counter = 0;
        m_files.push_back("test_logger_" + std::to_string(std::chrono::system_clock::now().time_since_epoch().count()) +
                          "_" + std::to_string(counter++) + ".log");
        return m_files.back();
    }

    void TearDown() override
    {
        for (const auto &file : m_files)
            std::filesystem::remove_all(file);
    }
};

//==============================================================================
//                        Tags And Defaults
//==============================================================================

TEST_F(LogcoeTests, TagsAndDefaults)
{
    // Test 1: a new logger is enabled for every level
    {
        logcoe::logger log("lib");

        EXPECT_EQ(log.get_log_level(), logcoe::log_level::debug);
        EXPECT_EQ(log.get_log_level(logcoe::log_output::console), logcoe::log_level::debug);
        EXPECT_TRUE(log.is_enabled(logcoe::log_level::debug));
        EXPECT_FALSE(log.is_enabled(logcoe::log_level::none));
    }

    // Test 2: the tag shows in brackets after the level
    {
        logcoe::logger log("lib");
        log.set_console_output(m_test_stream);

        log.info("hello");

        EXPECT_TRUE(m_test_stream.str().contains("[INFO] [lib]: hello"));
    }

    // Test 3: an empty tag drops its brackets
    {
        std::stringstream stream;
        logcoe::logger log("");
        log.set_console_output(stream);

        log.warning("hello");

        EXPECT_TRUE(stream.str().contains("[WARNING]: hello"));
        EXPECT_FALSE(stream.str().contains("[]"));
    }

    // Test 4: a logger at namespace scope works
    {
        g_namespace_logger.set_console_output(m_test_stream);
        m_test_stream.str("");

        g_namespace_logger.error("late");

        EXPECT_TRUE(m_test_stream.str().contains("[ERROR] [namespace]: late"));
        g_namespace_logger.disable_console_output();
    }
}

//==============================================================================
//                        Levels
//==============================================================================

TEST_F(LogcoeTests, Levels)
{
    logcoe::logger log("lib");
    log.set_console_output(m_test_stream);

    // Test 1: set_log_level filters lower levels
    {
        log.set_log_level(logcoe::log_level::warning);

        log.info("hidden");
        log.warning("shown");

        EXPECT_FALSE(m_test_stream.str().contains("hidden"));
        EXPECT_TRUE(m_test_stream.str().contains("shown"));
        EXPECT_FALSE(log.is_enabled(logcoe::log_level::info));
        EXPECT_TRUE(log.is_enabled(logcoe::log_level::error));
    }

    // Test 2: the per output form and both getters
    {
        log.set_log_level(logcoe::log_level::error, logcoe::log_output::console);
        log.set_log_level(logcoe::log_level::info, logcoe::log_output::file);

        EXPECT_EQ(log.get_log_level(logcoe::log_output::console), logcoe::log_level::error);
        EXPECT_EQ(log.get_log_level(logcoe::log_output::file), logcoe::log_level::info);
        EXPECT_EQ(log.get_log_level(), logcoe::log_level::info);
    }

    // Test 3: another logger keeps its own level
    {
        logcoe::logger other("other");

        EXPECT_EQ(other.get_log_level(), logcoe::log_level::debug);
    }

    // Test 4: get_log_level returns the lower level whichever output has it
    {
        log.set_log_level(logcoe::log_level::error, logcoe::log_output::console);
        log.set_log_level(logcoe::log_level::debug, logcoe::log_output::file);
        EXPECT_EQ(log.get_log_level(), logcoe::log_level::debug);

        log.set_log_level(logcoe::log_level::info, logcoe::log_output::console);
        log.set_log_level(logcoe::log_level::error, logcoe::log_output::file);
        EXPECT_EQ(log.get_log_level(), logcoe::log_level::info);
    }

    // Test 5: set_log_level without a target overrides both
    {
        log.set_log_level(logcoe::log_level::warning);

        EXPECT_EQ(log.get_log_level(logcoe::log_output::console), logcoe::log_level::warning);
        EXPECT_EQ(log.get_log_level(logcoe::log_output::file), logcoe::log_level::warning);
    }
}

//==============================================================================
//                        Per Output Log Level
//==============================================================================

TEST_F(LogcoeTests, PerOutputFiltering)
{
    // Test 1: console at warning, file at debug
    {
        const auto file = unique_file();
        logcoe::logger log("lib");
        log.set_console_output(m_test_stream);
        ASSERT_TRUE(log.set_file_output(file).has_value());
        log.set_log_level(logcoe::log_level::warning, logcoe::log_output::console);

        log.debug("Debug message");
        log.warning("Warning message");

        EXPECT_FALSE(m_test_stream.str().contains("Debug message"));
        EXPECT_TRUE(m_test_stream.str().contains("[WARNING] [lib]: Warning message"));
        EXPECT_TRUE(read_file(file).contains("[DEBUG] [lib]: Debug message"));
        EXPECT_TRUE(read_file(file).contains("[WARNING] [lib]: Warning message"));
    }

    // Test 2: console at debug, file at warning
    {
        m_test_stream.str("");
        const auto file = unique_file();
        logcoe::logger log("lib");
        log.set_console_output(m_test_stream);
        ASSERT_TRUE(log.set_file_output(file).has_value());
        log.set_log_level(logcoe::log_level::warning, logcoe::log_output::file);

        log.debug("Debug message");
        log.warning("Warning message");

        EXPECT_TRUE(m_test_stream.str().contains("[DEBUG] [lib]: Debug message"));
        EXPECT_TRUE(m_test_stream.str().contains("[WARNING] [lib]: Warning message"));
        EXPECT_FALSE(read_file(file).contains("Debug message"));
        EXPECT_TRUE(read_file(file).contains("[WARNING] [lib]: Warning message"));
    }

    // Test 3: console at none is silent while the file still logs
    {
        m_test_stream.str("");
        const auto file = unique_file();
        logcoe::logger log("lib");
        log.set_console_output(m_test_stream);
        ASSERT_TRUE(log.set_file_output(file).has_value());
        log.set_log_level(logcoe::log_level::none, logcoe::log_output::console);

        log.error("Error message");

        EXPECT_TRUE(m_test_stream.str().empty());
        EXPECT_TRUE(read_file(file).contains("[ERROR] [lib]: Error message"));
    }

    // Test 4: a file level set before set_file_output applies once the file is on
    {
        const auto file = unique_file();
        logcoe::logger log("lib");
        log.set_console_output(m_test_stream);
        log.set_log_level(logcoe::log_level::error, logcoe::log_output::file);

        ASSERT_TRUE(log.set_file_output(file).has_value());
        log.warning("Warning message");
        log.error("Error message");

        EXPECT_FALSE(read_file(file).contains("Warning message"));
        EXPECT_TRUE(read_file(file).contains("[ERROR] [lib]: Error message"));
    }

    // Test 5: format calls format only what at least one output accepts
    {
        m_test_stream.str("");
        const auto file = unique_file();
        logcoe::logger log("lib");
        log.set_console_output(m_test_stream);
        ASSERT_TRUE(log.set_file_output(file).has_value());
        log.set_log_level(logcoe::log_level::error, logcoe::log_output::console);
        log.set_log_level(logcoe::log_level::warning, logcoe::log_output::file);
        g_format_count = 0;

        log.info("info {}", counted_value{});
        EXPECT_EQ(g_format_count, 0);

        log.warning("warning {}", counted_value{});
        EXPECT_EQ(g_format_count, 1);

        EXPECT_TRUE(m_test_stream.str().empty());
        EXPECT_TRUE(read_file(file).contains("[WARNING] [lib]: warning"));
    }

    // Test 6: the level of a disabled console doesn't trigger formatting
    {
        logcoe::logger log("lib");
        ASSERT_TRUE(log.set_file_output(unique_file()).has_value());
        log.set_log_level(logcoe::log_level::debug, logcoe::log_output::console);
        log.set_log_level(logcoe::log_level::error, logcoe::log_output::file);
        log.disable_console_output();
        g_format_count = 0;

        log.info("{}", counted_value{});

        EXPECT_EQ(g_format_count, 0);
    }
}

//==============================================================================
//                        Is Enabled
//==============================================================================

TEST_F(LogcoeTests, IsEnabled)
{
    logcoe::logger log("lib");
    log.set_console_output(m_test_stream);

    // Test 1: false below the log level, true at and above it
    {
        log.set_log_level(logcoe::log_level::warning);

        EXPECT_FALSE(log.is_enabled(logcoe::log_level::debug));
        EXPECT_FALSE(log.is_enabled(logcoe::log_level::info));
        EXPECT_TRUE(log.is_enabled(logcoe::log_level::warning));
        EXPECT_TRUE(log.is_enabled(logcoe::log_level::error));
    }

    // Test 2: false for none, also when the output levels are none
    {
        EXPECT_FALSE(log.is_enabled(logcoe::log_level::none));

        log.set_log_level(logcoe::log_level::none);

        EXPECT_FALSE(log.is_enabled(logcoe::log_level::none));
        EXPECT_FALSE(log.is_enabled(logcoe::log_level::error));
    }

    // Test 3: true when only one of two outputs accepts the level
    {
        ASSERT_TRUE(log.set_file_output(unique_file()).has_value());
        log.set_log_level(logcoe::log_level::error, logcoe::log_output::console);
        log.set_log_level(logcoe::log_level::info, logcoe::log_output::file);

        EXPECT_TRUE(log.is_enabled(logcoe::log_level::info));

        log.set_log_level(logcoe::log_level::info, logcoe::log_output::console);
        log.set_log_level(logcoe::log_level::error, logcoe::log_output::file);

        EXPECT_TRUE(log.is_enabled(logcoe::log_level::info));
    }

    // Test 4: the level of a disabled output doesn't count
    {
        log.disable_console_output();

        EXPECT_FALSE(log.is_enabled(logcoe::log_level::info));
        EXPECT_TRUE(log.is_enabled(logcoe::log_level::error));
    }

    // Test 5: false with both outputs disabled
    {
        log.disable_file_output();

        EXPECT_FALSE(log.is_enabled(logcoe::log_level::error));
    }

    // Test 6: a console turned back on counts again with its level
    {
        m_test_stream.str("");
        log.set_console_output(m_test_stream);

        log.debug("low");
        log.info("high");

        EXPECT_FALSE(log.is_enabled(logcoe::log_level::debug));
        EXPECT_TRUE(log.is_enabled(logcoe::log_level::info));
        EXPECT_FALSE(m_test_stream.str().contains("low"));
        EXPECT_TRUE(m_test_stream.str().contains("high"));
    }

    // Test 7: a failed file open leaves file output off, so its level stops counting
    {
        ASSERT_TRUE(log.set_file_output(unique_file()).has_value());
        log.set_log_level(logcoe::log_level::debug, logcoe::log_output::file);
        EXPECT_TRUE(log.is_enabled(logcoe::log_level::debug));

        EXPECT_FALSE(log.set_file_output(".").has_value());

        EXPECT_FALSE(log.is_enabled(logcoe::log_level::debug));
        EXPECT_TRUE(log.is_enabled(logcoe::log_level::info));
    }

    // Test 8: the sink level counts from add_sink to remove_sink, and follows set_log_level
    {
        std::vector<std::string> lines;
        log.set_log_level(logcoe::log_level::debug, logcoe::log_output::sink);
        EXPECT_FALSE(log.is_enabled(logcoe::log_level::debug));

        const auto id = log.add_sink([&lines](logcoe::log_level, std::string_view line) { lines.emplace_back(line); });
        EXPECT_TRUE(log.is_enabled(logcoe::log_level::debug));

        log.set_log_level(logcoe::log_level::error, logcoe::log_output::sink);
        EXPECT_FALSE(log.is_enabled(logcoe::log_level::debug));

        log.set_log_level(logcoe::log_level::debug, logcoe::log_output::sink);
        log.debug("to the sink");
        EXPECT_EQ(lines.size(), 1u);

        log.remove_sink(id);
        EXPECT_FALSE(log.is_enabled(logcoe::log_level::debug));
    }

    // Test 9: a move brings the levels of the source with it
    {
        m_test_stream.str("");
        log.set_log_level(logcoe::log_level::error);

        logcoe::logger moved(std::move(log));

        EXPECT_FALSE(moved.is_enabled(logcoe::log_level::warning));
        EXPECT_TRUE(moved.is_enabled(logcoe::log_level::error));

        logcoe::logger target("target");
        target = std::move(moved);
        target.warning("low");
        target.error("high");

        EXPECT_FALSE(target.is_enabled(logcoe::log_level::warning));
        EXPECT_TRUE(target.is_enabled(logcoe::log_level::error));
        EXPECT_FALSE(m_test_stream.str().contains("low"));
        EXPECT_TRUE(m_test_stream.str().contains("high"));
    }
}

//==============================================================================
//                        Format Calls
//==============================================================================

TEST_F(LogcoeTests, FormatCalls)
{
    logcoe::logger log("lib");
    log.set_console_output(m_test_stream);

    // Test 1: every level formats its arguments
    {
        log.debug("a {}", 1);
        log.info("b {}", 2);
        log.warning("c {}", 3);
        log.error("d {}", 4);

        const auto text = m_test_stream.str();
        EXPECT_TRUE(text.contains("[DEBUG] [lib]: a 1"));
        EXPECT_TRUE(text.contains("[INFO] [lib]: b 2"));
        EXPECT_TRUE(text.contains("[WARNING] [lib]: c 3"));
        EXPECT_TRUE(text.contains("[ERROR] [lib]: d 4"));
    }

    // Test 2: a filtered level doesn't format its arguments
    {
        log.set_log_level(logcoe::log_level::error);
        g_format_count = 0;

        log.debug("{}", counted_value{});
        log.info("{}", counted_value{});
        log.warning("{}", counted_value{});
        EXPECT_EQ(g_format_count, 0);

        log.error("{}", counted_value{});
        EXPECT_EQ(g_format_count, 1);
    }

    // Test 3: an enabled level formats its arguments once per call
    {
        log.set_log_level(logcoe::log_level::warning);
        g_format_count = 0;

        log.warning("{}", counted_value{});
        log.error("{}", counted_value{});

        EXPECT_EQ(g_format_count, 2);
    }

    // Test 4: warning and error skip std::format when their level is disabled
    {
        g_format_count = 0;

        log.set_log_level(logcoe::log_level::error);
        log.warning("{}", counted_value{});
        EXPECT_EQ(g_format_count, 0);

        log.set_log_level(logcoe::log_level::none);
        log.error("{}", counted_value{});
        EXPECT_EQ(g_format_count, 0);
    }
}

TEST_F(LogcoeTests, FormatFields)
{
    logcoe::logger log("lib");
    log.set_console_output(m_test_stream);

    // Test 1: several arguments, no arguments and a width
    {
        log.info("{} and {}", "a", 2.5);
        log.warning("no arguments");
        log.error("{:>4}|", 7);

        const auto text = m_test_stream.str();
        EXPECT_TRUE(text.contains("[INFO] [lib]: a and 2.5"));
        EXPECT_TRUE(text.contains("[WARNING] [lib]: no arguments"));
        EXPECT_TRUE(text.contains("[ERROR] [lib]:    7|"));
    }

    // Test 2: every argument must be named, in any field form
    {
        m_test_stream.str("");

        static_assert(logcoe::internal::uses_every_argument<1>("x {}"));
        static_assert(logcoe::internal::uses_every_argument<2>("{1} {0}"));
        static_assert(logcoe::internal::uses_every_argument<2>("{:>{}}"));
        static_assert(logcoe::internal::uses_every_argument<1>("{{}} {:x}"));
        static_assert(!logcoe::internal::uses_every_argument<1>("no field"));
        static_assert(!logcoe::internal::uses_every_argument<1>("{{}}"));
        static_assert(!logcoe::internal::uses_every_argument<2>("x {}"));
        static_assert(!logcoe::internal::uses_every_argument<2>("{1} {1}"));
        static_assert(!logcoe::internal::uses_every_argument<3>("{:>{}}"));

        log.info("{1} {0}", "a", "b");
        log.info("{:>{}}|", 7, 4);
        log.info("{{}} {}", 5);

        const auto text = m_test_stream.str();
        EXPECT_TRUE(text.contains("[INFO] [lib]: b a"));
        EXPECT_TRUE(text.contains("[INFO] [lib]:    7|"));
        EXPECT_TRUE(text.contains("[INFO] [lib]: {} 5"));
    }

    // Test 3: a wrapper can forward its own std::format_string
    {
        m_test_stream.str("");

        forward_info(log, "x = {}, y = {}", 1, "two");

        EXPECT_TRUE(m_test_stream.str().contains("[INFO] [lib]: x = 1, y = two"));
    }
}

//==============================================================================
//                        String View Parameters
//==============================================================================

TEST_F(LogcoeTests, StringViewParameters)
{
    logcoe::logger log("lib");
    log.set_console_output(m_test_stream);

    // Test 1: the message is read by its length, not up to a null terminator
    {
        const std::string buffer = "HelloWorld";
        const std::string_view view = buffer;

        log.info(view.substr(0, 5));

        EXPECT_TRUE(m_test_stream.str().ends_with("[lib]: Hello\n"));
    }

    // Test 2: literal and std::string callers log the same text
    {
        m_test_stream.str("");

        log.warning("literal message");
        log.error(std::string("owned message"));

        EXPECT_TRUE(m_test_stream.str().contains("[WARNING] [lib]: literal message"));
        EXPECT_TRUE(m_test_stream.str().contains("[ERROR] [lib]: owned message"));
    }

    // Test 3: braces in a message with no arguments are logged as is
    {
        m_test_stream.str("");
        const std::string runtime_message = "runtime {} {0} }{";

        log.info("{}");
        log.info("{{}}");
        log.info(runtime_message);

        const auto text = m_test_stream.str();
        EXPECT_TRUE(text.contains(": {}\n"));
        EXPECT_TRUE(text.contains(": {{}}\n"));
        EXPECT_TRUE(text.contains(": " + runtime_message + "\n"));
    }
}

//==============================================================================
//                        Outputs
//==============================================================================

TEST_F(LogcoeTests, Outputs)
{
    // Test 1: console and file are separate per logger
    {
        std::stringstream stream_a;
        std::stringstream stream_b;
        const auto file_b = unique_file();
        logcoe::logger a("a");
        logcoe::logger b("b");
        a.set_console_output(stream_a);
        b.set_console_output(stream_b);
        ASSERT_TRUE(b.set_file_output(file_b).has_value());

        a.info("from a");
        b.info("from b");
        b.disable_file_output();

        EXPECT_TRUE(stream_a.str().contains("from a"));
        EXPECT_FALSE(stream_a.str().contains("from b"));
        EXPECT_TRUE(stream_b.str().contains("from b"));
        EXPECT_TRUE(read_file(file_b).contains("from b"));
        EXPECT_FALSE(read_file(file_b).contains("from a"));
    }

    // Test 2: disable_console_output stops console output
    {
        logcoe::logger log("lib");
        log.set_console_output(m_test_stream);
        log.disable_console_output();
        log.disable_console_output();

        log.error("nothing");

        EXPECT_TRUE(m_test_stream.str().empty());
        EXPECT_FALSE(log.is_enabled(logcoe::log_level::error));

        log.set_console_output(m_test_stream);
        log.error("back");

        EXPECT_TRUE(m_test_stream.str().contains("[ERROR] [lib]: back"));
    }

    // Test 3: set_file_output truncates an existing file
    {
        const auto file = unique_file();
        std::ofstream(file) << "old content\n";
        logcoe::logger log("lib");
        log.disable_console_output();

        ASSERT_TRUE(log.set_file_output(file).has_value());
        log.info("new");

        EXPECT_FALSE(read_file(file).contains("old content"));
        EXPECT_TRUE(read_file(file).contains("new"));
    }

    // Test 4: a parent that is a file fails and leaves it alone
    {
        const auto parent = unique_file();
        std::ofstream(parent) << "keep\n";
        logcoe::logger log("lib");
        log.set_console_output(m_test_stream);

        auto result = log.set_file_output(parent + "/test.log");

        ASSERT_FALSE(result.has_value());
        EXPECT_EQ(result.error(), logcoe::error_reason::file_open_failure);
        EXPECT_EQ(read_file(parent), "keep\n");
        EXPECT_TRUE(m_test_stream.str().contains("[ERROR] [logcoe]: Failed to open log file"));
    }

    // Test 5: disable_file_output stops file output
    {
        const auto file = unique_file();
        logcoe::logger log("lib");
        log.disable_console_output();
        ASSERT_TRUE(log.set_file_output(file).has_value());
        log.info("before disable");

        log.disable_file_output();
        log.info("after disable");

        EXPECT_TRUE(read_file(file).contains("before disable"));
        EXPECT_FALSE(read_file(file).contains("after disable"));
    }

    // Test 6: set_file_output with a file already open closes it and opens the new one
    {
        const auto first_file = unique_file();
        const auto second_file = unique_file();
        logcoe::logger log("lib");
        log.disable_console_output();

        ASSERT_TRUE(log.set_file_output(first_file).has_value());
        log.info("Goes to the first file");
        ASSERT_TRUE(log.set_file_output(second_file).has_value());
        log.info("Goes to the second file");

        EXPECT_TRUE(read_file(first_file).contains("Goes to the first file"));
        EXPECT_FALSE(read_file(first_file).contains("Goes to the second file"));
        EXPECT_TRUE(read_file(second_file).contains("Goes to the second file"));
    }

    // Test 7: disable_file_output with no open file does nothing
    {
        m_test_stream.str("");
        logcoe::logger log("lib");
        log.set_console_output(m_test_stream);

        log.disable_file_output();
        log.info("Still logging to the console");

        EXPECT_TRUE(m_test_stream.str().contains("[INFO] [lib]: Still logging to the console"));
    }

    // Test 8: set_file_output creates missing parent directories
    {
        const std::filesystem::path dir = unique_file();
        const auto file = (dir / "nested" / "test.log").string();
        logcoe::logger log("lib");
        log.disable_console_output();

        ASSERT_TRUE(log.set_file_output(file).has_value());
        log.info("in a new dir");

        EXPECT_TRUE(read_file(file).contains("in a new dir"));
    }
}

//==============================================================================
//                        Internal Error Messages
//==============================================================================

TEST_F(LogcoeTests, InternalErrorLevel)
{
    const auto parent = unique_file();
    std::ofstream(parent) << '\n';
    const std::string bad_path = parent + "/test.log";
    const std::string bad_format(300, 'x');
    logcoe::logger log("lib");
    log.set_console_output(m_test_stream);

    // Test 1: a console at warning still shows the setter errors
    {
        log.set_log_level(logcoe::log_level::warning);

        EXPECT_FALSE(log.set_file_output(bad_path).has_value());
        EXPECT_FALSE(log.set_time_format(bad_format).has_value());

        EXPECT_TRUE(m_test_stream.str().contains("[ERROR] [logcoe]: Failed to open log file"));
        EXPECT_TRUE(m_test_stream.str().contains("[ERROR] [logcoe]: Invalid time format"));
    }

    // Test 2: a console at none shows none of them
    {
        m_test_stream.str("");
        log.set_log_level(logcoe::log_level::none);

        EXPECT_FALSE(log.set_file_output(bad_path).has_value());
        EXPECT_FALSE(log.set_time_format(bad_format).has_value());

        EXPECT_TRUE(m_test_stream.str().empty());
    }
}

//==============================================================================
//                        Flush
//==============================================================================

TEST_F(LogcoeTests, Flush)
{
    // Test 1: every level flushes the console once per call
    {
        sync_counting_buf buf;
        std::ostream stream(&buf);
        logcoe::logger log("lib");
        log.set_console_output(stream);

        buf.reset();
        log.debug("m");
        EXPECT_EQ(buf.sync_count(), 1);

        buf.reset();
        log.info("m");
        EXPECT_EQ(buf.sync_count(), 1);

        buf.reset();
        log.warning("m");
        EXPECT_EQ(buf.sync_count(), 1);

        buf.reset();
        log.error("m");
        EXPECT_EQ(buf.sync_count(), 1);
    }
}

//==============================================================================
//                        Time Format
//==============================================================================

TEST_F(LogcoeTests, TimeFormat)
{
    logcoe::logger log("lib");
    log.set_console_output(m_test_stream);

    // Test 1: a valid format is used
    {
        EXPECT_TRUE(log.set_time_format("TIME").has_value());

        log.info("x");

        EXPECT_TRUE(m_test_stream.str().contains("[TIME] [INFO] [lib]: x"));
    }

    // Test 2: an invalid format fails and keeps the old one
    {
        m_test_stream.str("");

        auto result = log.set_time_format("");

        ASSERT_FALSE(result.has_value());
        EXPECT_EQ(result.error(), logcoe::error_reason::invalid_time_format);
        EXPECT_TRUE(m_test_stream.str().contains("Invalid time format"));

        log.info("y");
        EXPECT_TRUE(m_test_stream.str().contains("[TIME] [INFO] [lib]: y"));
    }

    // Test 3: a custom time format applies to the output
    {
        m_test_stream.str("");
        EXPECT_TRUE(log.set_time_format("%H:%M:%S").has_value());

        log.info("z");

        EXPECT_TRUE(std::regex_search(m_test_stream.str(), std::regex("\\[\\d{2}:\\d{2}:\\d{2}\\] \\[INFO\\]")));
    }

    // Test 4: a format that overflows the buffer fails
    {
        auto result = log.set_time_format(std::string(300, 'x'));

        ASSERT_FALSE(result.has_value());
        EXPECT_EQ(result.error(), logcoe::error_reason::invalid_time_format);
    }

    // Test 5: a new format applies within the same second, and the next second gets new text
    {
        const time_guard guard(1000);
        m_test_stream.str("");

        ASSERT_TRUE(log.set_time_format("first %S").has_value());
        log.info("a");
        ASSERT_TRUE(log.set_time_format("second %S").has_value());
        log.info("b");
        logcoe::internal::force_time(1001);
        log.info("c");

        EXPECT_TRUE(m_test_stream.str().contains("[first 40] [INFO] [lib]: a"));
        EXPECT_TRUE(m_test_stream.str().contains("[second 40] [INFO] [lib]: b"));
        EXPECT_TRUE(m_test_stream.str().contains("[second 41] [INFO] [lib]: c"));
    }

    // Test 6: a moved logger uses its own format within a second the target already logged in
    {
        const time_guard guard(1000);
        m_test_stream.str("");
        logcoe::logger source("source");
        source.set_console_output(m_test_stream);
        ASSERT_TRUE(source.set_time_format("source %S").has_value());
        log.info("a");
        source.info("b");

        log = std::move(source);
        log.info("c");

        EXPECT_TRUE(m_test_stream.str().contains("[source 40] [INFO] [source]: c"));
    }
}

//==============================================================================
//                        Default File Name
//==============================================================================

TEST_F(LogcoeTests, DefaultFileName)
{
    auto find_files = [](const std::string &prefix)
    {
        std::vector<std::filesystem::path> found;
        for (const auto &entry : std::filesystem::directory_iterator("."))
            if (entry.path().filename().string().starts_with(prefix)) found.push_back(entry.path());
        return found;
    };
    auto expect_default_log = [](const std::filesystem::path &path, const std::string &tag_part)
    {
        const std::regex shape("logcoe_" + tag_part + "\\d{4}-\\d{2}-\\d{2}_\\d{2}-\\d{2}-\\d{2}\\.log");
        EXPECT_TRUE(std::filesystem::is_regular_file(path)) << path;
        EXPECT_TRUE(std::regex_match(path.filename().string(), shape)) << path;
    };

    // Test 1: two tags in the same second both get their own file
    {
        logcoe::logger a("name_a");
        logcoe::logger b("name_b");
        a.disable_console_output();
        b.disable_console_output();

        EXPECT_TRUE(a.set_file_output("").has_value());
        EXPECT_TRUE(b.set_file_output("").has_value());

        EXPECT_EQ(find_files("logcoe_name_a_").size(), 1u);
        EXPECT_EQ(find_files("logcoe_name_b_").size(), 1u);
        for (const auto &path : find_files("logcoe_name_a_"))
            expect_default_log(path, "name_a_");
        for (const auto &path : find_files("logcoe_name_b_"))
            expect_default_log(path, "name_b_");

        // Close the files before deleting them. A leftover log would let a later block pass without creating its own.
        a.disable_file_output();
        b.disable_file_output();
        for (const auto &path : find_files("logcoe_name_"))
            std::filesystem::remove(path);
    }

    // Test 2: unsafe characters in the tag become underscores
    {
        logcoe::logger log("my lib/x:1-y_Z{}~");
        log.disable_console_output();

        EXPECT_TRUE(log.set_file_output("").has_value());

        EXPECT_TRUE(log.get_file_path().filename().string().starts_with("logcoe_my_lib_x_1-y_"));
        EXPECT_EQ(find_files("logcoe_my_lib_x_1-y_Z____").size(), 1u);
        for (const auto &path : find_files("logcoe_my_lib_x_1-y_Z____"))
            expect_default_log(path, "my_lib_x_1-y_Z____");
        log.disable_file_output();
        for (const auto &path : find_files("logcoe_my_lib_x_1-y_Z____"))
            std::filesystem::remove(path);
    }

    // Test 3: an empty tag keeps the plain name
    {
        logcoe::logger log("");
        log.disable_console_output();

        EXPECT_TRUE(log.set_file_output("").has_value());

        const auto found = find_files("logcoe_2");
        EXPECT_EQ(found.size(), 1u);
        for (const auto &path : found)
            expect_default_log(path, "");
        log.disable_file_output();
        for (const auto &path : found)
            std::filesystem::remove(path);
    }

    // Test 4: the default file name ignores the time format
    {
        logcoe::logger log("");
        log.disable_console_output();
        EXPECT_TRUE(log.set_time_format("%H:%M:%S").has_value());

        EXPECT_TRUE(log.set_file_output("").has_value());

        const auto found = find_files("logcoe_2");
        EXPECT_EQ(found.size(), 1u);
        for (const auto &path : found)
            expect_default_log(path, "");
        log.disable_file_output();
        for (const auto &path : found)
            std::filesystem::remove(path);
    }

    // Test 5: a default name that is held or already on disk is not used again
    {
        {
            logcoe::logger first("dup");
            logcoe::logger second("dup");
            first.disable_console_output();
            second.disable_console_output();

            EXPECT_TRUE(first.set_file_output("").has_value());
            EXPECT_TRUE(second.set_file_output("").has_value());
            first.info("from first");
            second.info("from second");
        }
        {
            logcoe::logger third("dup");
            third.disable_console_output();

            EXPECT_TRUE(third.set_file_output("").has_value());
            third.info("from third");
        }

        const auto found = find_files("logcoe_dup_");
        EXPECT_EQ(found.size(), 3u);
        std::string content;
        for (const auto &path : found)
        {
            content += read_file(path.string());
            std::filesystem::remove(path);
        }
        EXPECT_TRUE(content.contains("from first"));
        EXPECT_TRUE(content.contains("from second"));
        EXPECT_TRUE(content.contains("from third"));
    }
}

//==============================================================================
//                        File Path
//==============================================================================

TEST_F(LogcoeTests, FilePath)
{
    auto resolved = [](const std::string &file)
    { return std::filesystem::weakly_canonical(std::filesystem::absolute(file)); };

    // Test 1: empty until a file is open, then the absolute path, empty again once disabled
    {
        const auto file = unique_file();
        logcoe::logger log("lib");
        log.disable_console_output();
        EXPECT_TRUE(log.get_file_path().empty());

        ASSERT_TRUE(log.set_file_output(file).has_value());
        EXPECT_EQ(log.get_file_path(), resolved(file));

        log.disable_file_output();
        EXPECT_TRUE(log.get_file_path().empty());
    }

    // Test 2: a refused path keeps the current one, a failed open leaves none
    {
        const auto file = unique_file();
        const auto held = unique_file();
        const auto parent = unique_file();
        std::ofstream(parent) << '\n';
        logcoe::logger owner("owner");
        logcoe::logger log("lib");
        owner.disable_console_output();
        log.disable_console_output();
        ASSERT_TRUE(owner.set_file_output(held).has_value());
        ASSERT_TRUE(log.set_file_output(file).has_value());

        EXPECT_TRUE(is_in_use(log.set_file_output(held)));
        EXPECT_EQ(log.get_file_path(), resolved(file));

        EXPECT_FALSE(log.set_file_output(parent + "/test.log").has_value());
        EXPECT_TRUE(log.get_file_path().empty());
    }

    // Test 3: the path moves with the logger
    {
        const auto file = unique_file();
        logcoe::logger source("source");
        source.disable_console_output();
        ASSERT_TRUE(source.set_file_output(file).has_value());

        logcoe::logger target(std::move(source));

        EXPECT_EQ(target.get_file_path(), resolved(file));
        EXPECT_TRUE(source.get_file_path().empty());
    }
}

//==============================================================================
//                        Move
//==============================================================================

TEST_F(LogcoeTests, Move)
{
    // Test 1: a moved-from logger is a no-op and not enabled
    {
        logcoe::logger from("from");
        from.set_console_output(m_test_stream);
        logcoe::logger to(std::move(from));

        from.error("ignored");
        from.set_log_level(logcoe::log_level::debug);
        from.set_log_level(logcoe::log_level::debug, logcoe::log_output::file);
        from.set_console_output(m_test_stream);
        from.debug("ignored");
        from.info("ignored");
        from.warning("ignored");
        from.disable_console_output();
        from.disable_file_output();

        EXPECT_TRUE(m_test_stream.str().empty());
        EXPECT_FALSE(from.is_enabled(logcoe::log_level::error));
        EXPECT_EQ(from.get_log_level(), logcoe::log_level::none);
        EXPECT_EQ(from.get_log_level(logcoe::log_output::console), logcoe::log_level::none);
        EXPECT_TRUE(from.set_file_output(unique_file()).has_value());
        EXPECT_TRUE(from.set_time_format("%H").has_value());
        EXPECT_FALSE(std::filesystem::exists(m_files.back()));

        to.info("kept");
        EXPECT_TRUE(m_test_stream.str().contains("[INFO] [from]: kept"));
    }

    // Test 2: move assignment takes the state and closes the old file
    {
        const auto old_file = unique_file();
        logcoe::logger target("target");
        target.disable_console_output();
        ASSERT_TRUE(target.set_file_output(old_file).has_value());
        logcoe::logger source("source");
        source.set_console_output(m_test_stream);

        target = std::move(source);
        auto &same = target;
        target = std::move(same);
        target.info("moved");

        EXPECT_TRUE(m_test_stream.str().contains("[INFO] [source]: moved"));
        EXPECT_TRUE(read_file(old_file).empty());
    }

    // Test 3: assigning into a moved-from logger revives it, and each logger keeps its own file
    {
        const auto first_file = unique_file();
        const auto second_file = unique_file();
        logcoe::logger other("other");
        other.disable_console_output();
        logcoe::logger kept("kept");
        {
            logcoe::logger first("first");
            logcoe::logger second("second");
            first.disable_console_output();
            second.disable_console_output();
            ASSERT_TRUE(first.set_file_output(first_file).has_value());
            ASSERT_TRUE(second.set_file_output(second_file).has_value());

            kept = std::move(first);
            first = std::move(second);
            kept.info("from kept");
            first.info("from revived");

            EXPECT_TRUE(is_in_use(other.set_file_output(first_file)));
            EXPECT_TRUE(is_in_use(other.set_file_output(second_file)));
        }

        EXPECT_TRUE(read_file(first_file).contains("[first]: from kept"));
        EXPECT_TRUE(read_file(second_file).contains("[second]: from revived"));
        EXPECT_TRUE(other.set_file_output(second_file).has_value());
        EXPECT_TRUE(is_in_use(other.set_file_output(first_file)));
    }

    // Test 4: moving a moved-from logger makes the target a no-op and releases its file
    {
        const auto file = unique_file();
        logcoe::logger from("from");
        logcoe::logger to(std::move(from));
        logcoe::logger target("target");
        target.disable_console_output();
        ASSERT_TRUE(target.set_file_output(file).has_value());

        target = std::move(from);
        logcoe::logger constructed(std::move(from));

        EXPECT_FALSE(target.is_enabled(logcoe::log_level::error));
        EXPECT_FALSE(constructed.is_enabled(logcoe::log_level::error));
        EXPECT_TRUE(to.set_file_output(file).has_value());
    }

    // Test 5: the time format and both levels move with the logger
    {
        m_test_stream.str("");
        logcoe::logger source("source");
        source.set_console_output(m_test_stream);
        ASSERT_TRUE(source.set_time_format("moved-format").has_value());
        source.set_log_level(logcoe::log_level::warning);
        source.set_log_level(logcoe::log_level::error, logcoe::log_output::file);

        logcoe::logger target(std::move(source));
        target.warning("kept");

        EXPECT_EQ(target.get_log_level(logcoe::log_output::console), logcoe::log_level::warning);
        EXPECT_EQ(target.get_log_level(logcoe::log_output::file), logcoe::log_level::error);
        EXPECT_TRUE(m_test_stream.str().contains("[moved-format] [WARNING] [source]: kept"));
    }
}

//==============================================================================
//                        Console Color
//==============================================================================

TEST_F(LogcoeTests, ConsoleColor)
{
    // Test 1: always colors only the [LEVEL] field, each level its own color
    {
        m_test_stream.str("");
        logcoe::logger log("lib");
        log.set_console_output(m_test_stream);
        ASSERT_TRUE(log.set_time_format("TIME").has_value());
        log.set_console_color(logcoe::color_mode::always);

        log.debug("[d]");
        log.info("[i]");
        log.warning("[w]");
        log.error("[e]");

        EXPECT_EQ(m_test_stream.str(), "[TIME] \x1b[90m[DEBUG]\x1b[0m [lib]: [d]\n"
                                       "[TIME] \x1b[32m[INFO]\x1b[0m [lib]: [i]\n"
                                       "[TIME] \x1b[33m[WARNING]\x1b[0m [lib]: [w]\n"
                                       "[TIME] \x1b[31m[ERROR]\x1b[0m [lib]: [e]\n");
    }

    // Test 2: the default and never write plain text on a string stream
    {
        m_test_stream.str("");
        logcoe::logger log("");
        log.set_console_output(m_test_stream);
        ASSERT_TRUE(log.set_time_format("TIME").has_value());

        log.info("default");
        log.set_console_color(logcoe::color_mode::always);
        log.set_console_color(logcoe::color_mode::never);
        log.info("never");

        EXPECT_EQ(m_test_stream.str(), "[TIME] [INFO]: default\n[TIME] [INFO]: never\n");
    }

    // Test 3: file and sink text stay plain
    {
        m_test_stream.str("");
        const auto file = unique_file();
        std::vector<std::string> lines;
        logcoe::logger log("lib");
        log.set_console_output(m_test_stream);
        ASSERT_TRUE(log.set_time_format("TIME").has_value());
        ASSERT_TRUE(log.set_file_output(file).has_value());
        log.add_sink(record_to(lines));
        log.set_console_color(logcoe::color_mode::always);

        log.info("hello");

        EXPECT_TRUE(m_test_stream.str().contains('\x1b'));
        EXPECT_EQ(read_file(file), "[TIME] [INFO] [lib]: hello\n");
        EXPECT_EQ(lines, std::vector<std::string>{"[TIME] [INFO] [lib]: hello"});
    }

    // Test 4: the level field is colored, not the same text inside the time
    {
        m_test_stream.str("");
        logcoe::logger log("lib");
        log.set_console_output(m_test_stream);
        ASSERT_TRUE(log.set_time_format("x] [INFO").has_value());
        log.set_console_color(logcoe::color_mode::always);

        log.info("hello");

        EXPECT_EQ(m_test_stream.str(), "[x] [INFO] \x1b[32m[INFO]\x1b[0m [lib]: hello\n");
    }

    // Test 5: a move carries the mode, a moved-from logger ignores the setter
    {
        m_test_stream.str("");
        logcoe::logger source("lib");
        source.set_console_output(m_test_stream);
        ASSERT_TRUE(source.set_time_format("TIME").has_value());
        source.set_console_color(logcoe::color_mode::always);

        logcoe::logger target(std::move(source));
        source.set_console_color(logcoe::color_mode::never);
        target.info("moved");

        EXPECT_EQ(m_test_stream.str(), "[TIME] \x1b[32m[INFO]\x1b[0m [lib]: moved\n");
    }

    // Test 6: the setter inside a sink changes nothing
    {
        m_test_stream.str("");
        logcoe::logger log("lib");
        log.set_console_output(m_test_stream);
        ASSERT_TRUE(log.set_time_format("TIME").has_value());
        log.add_sink([&log](logcoe::log_level, std::string_view)
        { log.set_console_color(logcoe::color_mode::always); });

        log.info("first");
        log.info("second");

        EXPECT_EQ(m_test_stream.str(), "[TIME] [INFO] [lib]: first\n[TIME] [INFO] [lib]: second\n");
    }

    // Test 7: logcoe's own error lines have a red [ERROR] field
    {
        m_test_stream.str("");
        logcoe::logger log("lib");
        log.set_console_output(m_test_stream);
        ASSERT_TRUE(log.set_time_format("TIME").has_value());
        log.set_console_color(logcoe::color_mode::always);

        EXPECT_FALSE(log.set_time_format("").has_value());

        EXPECT_EQ(m_test_stream.str(), "[TIME] \x1b[31m[ERROR]\x1b[0m [logcoe]: Invalid time format provided: \"\". "
                                       "Keeping the current format\n");
    }
}

//==============================================================================
//                        Automatic Color
//==============================================================================

TEST_F(LogcoeTests, AutomaticColor)
{
    console_guard console;
    const std::string colored = "[TIME] \x1b[32m[INFO]\x1b[0m [lib]: x\n";
    const std::string plain = "[TIME] [INFO] [lib]: x\n";

    auto expect_on_standard_streams = [&](const std::string &expected)
    {
        for (auto *stream : {&std::cout, &std::cerr, &std::clog})
        {
            console.clear();
            logcoe::logger log("lib");
            ASSERT_TRUE(log.set_time_format("TIME").has_value());
            log.set_console_output(*stream);

            log.info("x");

            EXPECT_EQ(console.text(*stream), expected);
        }
    };

    // Test 1: a terminal gets color on cout, cerr and clog
    {
        expect_on_standard_streams(colored);
    }

    // Test 2: NO_COLOR and a dumb terminal stay plain, an empty NO_COLOR doesn't count
    {
        set_env("NO_COLOR", "1");
        expect_on_standard_streams(plain);

        set_env("NO_COLOR", std::nullopt);
        set_env("TERM", "dumb");
        expect_on_standard_streams(plain);

        set_env("TERM", "xterm");
        set_env("NO_COLOR", "");
        expect_on_standard_streams(colored);
    }

    // Test 3: a custom stream stays plain
    {
        m_test_stream.str("");
        logcoe::logger log("lib");
        ASSERT_TRUE(log.set_time_format("TIME").has_value());
        log.set_console_output(m_test_stream);

        log.info("x");

        EXPECT_EQ(m_test_stream.str(), plain);
    }

    // Test 4: a new logger and set_console_color check again, always and never ignore the environment
    {
        set_env("NO_COLOR", std::nullopt);
        console.clear();
        logcoe::logger log("lib");
        ASSERT_TRUE(log.set_time_format("TIME").has_value());
        log.info("x");
        EXPECT_EQ(console.text(std::cout), colored);

        set_env("NO_COLOR", "1");
        console.clear();
        log.set_console_color(logcoe::color_mode::automatic);
        log.info("x");
        EXPECT_EQ(console.text(std::cout), plain);

        console.clear();
        log.set_console_color(logcoe::color_mode::always);
        log.info("x");
        EXPECT_EQ(console.text(std::cout), colored);

        set_env("NO_COLOR", std::nullopt);
        console.clear();
        log.set_console_color(logcoe::color_mode::never);
        log.info("x");
        EXPECT_EQ(console.text(std::cout), plain);
    }

    // Test 5: a move keeps the cached result
    {
        set_env("NO_COLOR", std::nullopt);
        console.clear();
        logcoe::logger colored_source("lib");
        ASSERT_TRUE(colored_source.set_time_format("TIME").has_value());
        set_env("NO_COLOR", "1");
        logcoe::logger colored_target(std::move(colored_source));
        colored_target.info("x");
        EXPECT_EQ(console.text(std::cout), colored);

        console.clear();
        logcoe::logger plain_source("lib");
        ASSERT_TRUE(plain_source.set_time_format("TIME").has_value());
        set_env("NO_COLOR", std::nullopt);
        logcoe::logger plain_target("other");
        plain_target = std::move(plain_source);
        plain_target.info("x");
        EXPECT_EQ(console.text(std::cout), plain);
    }
}

//==============================================================================
//                        Sinks
//==============================================================================

TEST_F(LogcoeTests, SinkOutput)
{
    // Test 1: a sink gets the level and the same text as the console, without the newline
    {
        std::vector<logcoe::log_level> levels;
        std::vector<std::string> lines;
        logcoe::logger log("lib");
        log.set_console_output(m_test_stream);
        ASSERT_TRUE(log.set_time_format("TIME").has_value());
        const auto id = log.add_sink([&](logcoe::log_level level, std::string_view text)
        {
            levels.push_back(level);
            lines.emplace_back(text);
        });
        EXPECT_NE(id, 0u);

        log.debug("a");
        log.info("b {}", 2);
        log.warning("c");
        log.error("d");

        const std::vector<logcoe::log_level> expected_levels = {logcoe::log_level::debug, logcoe::log_level::info,
                                                                logcoe::log_level::warning, logcoe::log_level::error};
        const std::vector<std::string> expected_lines = {"[TIME] [DEBUG] [lib]: a", "[TIME] [INFO] [lib]: b 2",
                                                         "[TIME] [WARNING] [lib]: c", "[TIME] [ERROR] [lib]: d"};
        EXPECT_EQ(levels, expected_levels);
        EXPECT_EQ(lines, expected_lines);
        EXPECT_EQ(m_test_stream.str(), lines[0] + '\n' + lines[1] + '\n' + lines[2] + '\n' + lines[3] + '\n');
    }

    // Test 2: sinks run after the console and the file, in the order they were added
    {
        m_test_stream.str("");
        const auto file = unique_file();
        std::vector<int> order;
        logcoe::logger log("lib");
        log.set_console_output(m_test_stream);
        ASSERT_TRUE(log.set_file_output(file).has_value());
        log.add_sink([&](logcoe::log_level, std::string_view)
        {
            EXPECT_TRUE(m_test_stream.str().contains("hello"));
            EXPECT_TRUE(read_file(file).contains("hello"));
            order.push_back(1);
        });
        log.add_sink([&order](logcoe::log_level, std::string_view) { order.push_back(2); });
        log.add_sink([&order](logcoe::log_level, std::string_view) { order.push_back(3); });

        log.info("hello");

        EXPECT_EQ(order, (std::vector<int>{1, 2, 3}));
    }

    // Test 3: a logger with only a sink is enabled and formats its calls
    {
        std::vector<std::string> lines;
        logcoe::logger log("lib");
        log.disable_console_output();
        EXPECT_FALSE(log.is_enabled(logcoe::log_level::info));
        log.add_sink(record_to(lines));
        g_format_count = 0;

        EXPECT_TRUE(log.is_enabled(logcoe::log_level::info));
        EXPECT_FALSE(log.is_enabled(logcoe::log_level::none));
        log.info("{}", counted_value{});

        EXPECT_EQ(g_format_count, 1);
        ASSERT_EQ(lines.size(), 1u);
        EXPECT_TRUE(lines[0].ends_with("[INFO] [lib]: counted"));
    }

    // Test 4: setter errors reach the sink
    {
        const auto held = unique_file();
        const auto parent = unique_file();
        std::ofstream(parent) << '\n';
        std::vector<std::string> lines;
        logcoe::logger owner("owner");
        logcoe::logger log("lib");
        owner.disable_console_output();
        log.disable_console_output();
        ASSERT_TRUE(owner.set_file_output(held).has_value());
        ASSERT_TRUE(log.set_time_format("TIME").has_value());
        log.add_sink(record_to(lines));

        EXPECT_FALSE(log.set_file_output(held).has_value());
        EXPECT_FALSE(log.set_file_output(parent + "/test.log").has_value());
        EXPECT_FALSE(log.set_time_format("").has_value());

        ASSERT_EQ(lines.size(), 3u);
        EXPECT_TRUE(lines[0].starts_with("[TIME] [ERROR] [logcoe]: Log file already in use"));
        EXPECT_TRUE(lines[1].starts_with("[TIME] [ERROR] [logcoe]: Failed to open log file"));
        EXPECT_TRUE(lines[2].starts_with("[TIME] [ERROR] [logcoe]: Invalid time format"));
    }

    // Test 5: console and file text is the same with and without a sink
    {
        const auto plain_file = unique_file();
        const auto sink_file = unique_file();
        std::stringstream plain_stream;
        std::stringstream sink_stream;
        std::vector<std::string> lines;
        logcoe::logger plain("lib");
        logcoe::logger with_sink("lib");
        plain.set_console_output(plain_stream);
        with_sink.set_console_output(sink_stream);
        ASSERT_TRUE(plain.set_file_output(plain_file).has_value());
        ASSERT_TRUE(with_sink.set_file_output(sink_file).has_value());
        with_sink.add_sink(record_to(lines));

        for (auto *log : {&plain, &with_sink})
        {
            ASSERT_TRUE(log->set_time_format("TIME").has_value());
            log->info("first");
            log->error("second {}", 2);
        }

        EXPECT_EQ(plain_stream.str(), "[TIME] [INFO] [lib]: first\n[TIME] [ERROR] [lib]: second 2\n");
        EXPECT_EQ(sink_stream.str(), plain_stream.str());
        EXPECT_EQ(read_file(plain_file), plain_stream.str());
        EXPECT_EQ(read_file(sink_file), plain_stream.str());
        EXPECT_EQ(lines.size(), 2u);
    }
}

TEST_F(LogcoeTests, SinkRemoval)
{
    // Test 1: removing one of several keeps the others
    {
        std::vector<std::string> first;
        std::vector<std::string> second;
        std::vector<std::string> third;
        logcoe::logger log("lib");
        log.disable_console_output();
        log.add_sink(record_to(first));
        const auto id = log.add_sink(record_to(second));
        log.add_sink(record_to(third));

        log.info("before");
        log.remove_sink(id);
        log.info("after");

        EXPECT_EQ(first.size(), 2u);
        EXPECT_EQ(second.size(), 1u);
        EXPECT_EQ(third.size(), 2u);
    }

    // Test 2: an unknown id is ignored, also one from another logger
    {
        std::vector<std::string> lines;
        logcoe::logger log("lib");
        logcoe::logger other("other");
        log.disable_console_output();
        const auto id = log.add_sink(record_to(lines));
        const auto other_id = other.add_sink(record_to(lines));

        EXPECT_NE(id, other_id);
        log.remove_sink(0);
        log.remove_sink(other_id);
        log.info("still here");

        EXPECT_EQ(lines.size(), 1u);
    }

    // Test 3: an empty function is not added
    {
        logcoe::logger log("lib");
        log.disable_console_output();

        EXPECT_EQ(log.add_sink({}), 0u);
        EXPECT_FALSE(log.is_enabled(logcoe::log_level::error));
    }
}

TEST_F(LogcoeTests, SinkLevels)
{
    // Test 1: the sink level filters only the sinks, and can be set before the first one
    {
        std::vector<std::string> lines;
        logcoe::logger log("lib");
        log.set_console_output(m_test_stream);
        log.set_log_level(logcoe::log_level::warning, logcoe::log_output::sink);
        log.add_sink(record_to(lines));

        log.info("low");
        log.warning("high");

        ASSERT_EQ(lines.size(), 1u);
        EXPECT_TRUE(lines[0].contains("high"));
        EXPECT_TRUE(m_test_stream.str().contains("low"));
        EXPECT_EQ(log.get_log_level(logcoe::log_output::sink), logcoe::log_level::warning);
        EXPECT_EQ(log.get_log_level(logcoe::log_output::console), logcoe::log_level::debug);
        EXPECT_EQ(log.get_log_level(logcoe::log_output::file), logcoe::log_level::debug);
    }

    // Test 2: get_log_level counts the sink level only while there is a sink
    {
        std::vector<std::string> lines;
        logcoe::logger log("lib");
        log.set_log_level(logcoe::log_level::error);
        log.set_log_level(logcoe::log_level::info, logcoe::log_output::sink);
        EXPECT_EQ(log.get_log_level(), logcoe::log_level::error);

        const auto id = log.add_sink(record_to(lines));
        EXPECT_EQ(log.get_log_level(), logcoe::log_level::info);

        log.remove_sink(id);
        EXPECT_EQ(log.get_log_level(), logcoe::log_level::error);
    }

    // Test 3: set_log_level without a target sets the sink level too
    {
        std::vector<std::string> lines;
        logcoe::logger log("lib");
        log.disable_console_output();
        log.add_sink(record_to(lines));

        log.set_log_level(logcoe::log_level::none);
        log.error("hidden");

        EXPECT_EQ(log.get_log_level(logcoe::log_output::sink), logcoe::log_level::none);
        EXPECT_FALSE(log.is_enabled(logcoe::log_level::error));
        EXPECT_TRUE(lines.empty());
    }
}

TEST_F(LogcoeTests, SinkExceptions)
{
    // Test 1: a throwing sink is reported to the console and the file only, and the next sink still runs
    {
        const auto file = unique_file();
        std::vector<std::string> before;
        std::vector<std::string> after;
        logcoe::logger log("lib");
        log.set_console_output(m_test_stream);
        ASSERT_TRUE(log.set_file_output(file).has_value());
        ASSERT_TRUE(log.set_time_format("TIME").has_value());
        log.add_sink(record_to(before));
        log.add_sink([](logcoe::log_level, std::string_view) { throw std::runtime_error("boom"); });
        log.add_sink([](logcoe::log_level, std::string_view) { throw 7; });
        log.add_sink(record_to(after));

        log.info("hello");

        const std::string line = "[TIME] [INFO] [lib]: hello";
        const std::string expected = line + "\n[TIME] [ERROR] [logcoe]: Sink threw an exception: boom\n" +
                                     "[TIME] [ERROR] [logcoe]: Sink threw an exception: unknown exception\n";
        EXPECT_EQ(m_test_stream.str(), expected);
        EXPECT_EQ(read_file(file), expected);
        EXPECT_EQ(before, std::vector<std::string>{line});
        EXPECT_EQ(after, std::vector<std::string>{line});

        log.info("again");
        EXPECT_EQ(after.size(), 2u);
    }
}

TEST_F(LogcoeTests, InsideSink)
{
    const auto file = unique_file();
    const auto other_file = unique_file();
    const auto refused_file = unique_file();
    std::stringstream other_stream;
    std::stringstream refused_stream;
    logcoe::logger log("lib");
    logcoe::logger other("other");
    log.set_console_output(m_test_stream);
    other.set_console_output(other_stream);
    ASSERT_TRUE(log.set_file_output(file).has_value());
    ASSERT_TRUE(other.set_file_output(other_file).has_value());
    for (auto *target : {&log, &other})
    {
        ASSERT_TRUE(target->set_time_format("TIME").has_value());
        target->set_log_level(logcoe::log_level::info, logcoe::log_output::file);
        target->set_log_level(logcoe::log_level::debug, logcoe::log_output::sink);
    }
    const auto log_path = log.get_file_path();
    const auto other_path = other.get_file_path();

    int log_calls = 0;
    int other_calls = 0;
    int refused_calls = 0;
    bool is_active = true;
    logcoe::sink_id log_id = 0;
    logcoe::sink_id other_id = 0;

    auto use_logger = [&](logcoe::logger &target, logcoe::sink_id id, const std::filesystem::path &path)
    {
        target.debug("dropped");
        target.info("dropped");
        target.warning("dropped");
        target.error("dropped");
        g_format_count = 0;
        target.debug("dropped {}", counted_value{});
        target.info("dropped {}", counted_value{});
        target.warning("dropped {}", counted_value{});
        target.error("dropped {}", counted_value{});
        EXPECT_EQ(g_format_count, 0);
        EXPECT_FALSE(target.is_enabled(logcoe::log_level::error));

        EXPECT_EQ(target.add_sink([&refused_calls](logcoe::log_level, std::string_view) { ++refused_calls; }), 0u);
        target.remove_sink(id);
        target.set_log_level(logcoe::log_level::none);
        target.set_log_level(logcoe::log_level::none, logcoe::log_output::console);
        target.set_console_output(refused_stream);
        target.disable_console_output();
        target.disable_file_output();
        const auto file_result = target.set_file_output(refused_file);
        const auto time_result = target.set_time_format("");
        ASSERT_FALSE(file_result.has_value());
        ASSERT_FALSE(time_result.has_value());
        EXPECT_EQ(file_result.error(), logcoe::error_reason::called_from_sink);
        EXPECT_EQ(time_result.error(), logcoe::error_reason::called_from_sink);
        EXPECT_FALSE(target.set_time_format("CHANGED").has_value());

        EXPECT_EQ(target.get_log_level(), logcoe::log_level::debug);
        EXPECT_EQ(target.get_log_level(logcoe::log_output::file), logcoe::log_level::info);
        EXPECT_EQ(target.get_file_path(), path);
    };

    log_id = log.add_sink([&](logcoe::log_level, std::string_view)
    {
        ++log_calls;
        if (!is_active) return;
        use_logger(log, log_id, log_path);
        use_logger(other, other_id, other_path);
    });
    other_id = other.add_sink([&other_calls](logcoe::log_level, std::string_view) { ++other_calls; });

    // Test 1: nothing a sink does to its own logger or another one has an effect
    {
        log.info("first");
        is_active = false;

        EXPECT_EQ(log_calls, 1);
        EXPECT_EQ(other_calls, 0);
        EXPECT_EQ(m_test_stream.str(), "[TIME] [INFO] [lib]: first\n");
        EXPECT_TRUE(other_stream.str().empty());
        EXPECT_FALSE(std::filesystem::exists(refused_file));
        EXPECT_EQ(log.get_file_path(), log_path);
        EXPECT_EQ(other.get_file_path(), other_path);
        for (const auto *target : {&log, &other})
        {
            EXPECT_EQ(target->get_log_level(logcoe::log_output::console), logcoe::log_level::debug);
            EXPECT_EQ(target->get_log_level(logcoe::log_output::file), logcoe::log_level::info);
            EXPECT_EQ(target->get_log_level(logcoe::log_output::sink), logcoe::log_level::debug);
        }
    }

    // Test 2: both loggers work again after the call, with the same outputs
    {
        log.info("second");
        other.info("second {}", 2);

        EXPECT_EQ(log_calls, 2);
        EXPECT_EQ(other_calls, 1);
        EXPECT_EQ(refused_calls, 0);
        EXPECT_EQ(m_test_stream.str(), "[TIME] [INFO] [lib]: first\n[TIME] [INFO] [lib]: second\n");
        EXPECT_EQ(other_stream.str(), "[TIME] [INFO] [other]: second 2\n");
        EXPECT_EQ(read_file(file), m_test_stream.str());
        EXPECT_EQ(read_file(other_file), other_stream.str());
        EXPECT_TRUE(refused_stream.str().empty());
        EXPECT_TRUE(log.is_enabled(logcoe::log_level::debug));
    }

    // Test 3: the setters of a moved-from logger still succeed there
    {
        logcoe::logger from("from");
        logcoe::logger to(std::move(from));
        bool was_called = false;
        to.disable_console_output();
        to.add_sink([&](logcoe::log_level, std::string_view)
        {
            was_called = true;
            EXPECT_TRUE(from.set_file_output(refused_file).has_value());
            EXPECT_TRUE(from.set_time_format("").has_value());
        });

        to.info("x");

        EXPECT_TRUE(was_called);
        EXPECT_FALSE(std::filesystem::exists(refused_file));
    }
}

TEST_F(LogcoeTests, SinkCaptureDestructor)
{
    auto sink_holding = [](std::shared_ptr<logs_on_destroy> guard)
    { return [guard = std::move(guard)](logcoe::log_level, std::string_view) { }; };

    // Test 1: remove_sink destroys the capture, which can log through the same logger
    {
        logcoe::logger log("lib");
        log.set_console_output(m_test_stream);
        const auto id = log.add_sink(sink_holding(std::make_shared<logs_on_destroy>(log)));
        EXPECT_TRUE(m_test_stream.str().empty());

        log.remove_sink(id);

        EXPECT_TRUE(m_test_stream.str().contains("[INFO] [lib]: capture destroyed"));
    }

    // Test 2: move assignment destroys the captures of the target
    {
        m_test_stream.str("");
        logcoe::logger target("target");
        logcoe::logger source("source");
        source.set_console_output(m_test_stream);
        target.add_sink(sink_holding(std::make_shared<logs_on_destroy>(target)));

        target = std::move(source);

        EXPECT_TRUE(m_test_stream.str().contains("[INFO] [source]: capture destroyed"));
    }

    // Test 3: destroying the logger, with captures that log through it and through another one
    {
        m_test_stream.str("");
        std::stringstream other_stream;
        logcoe::logger other("other");
        other.set_console_output(other_stream);
        {
            logcoe::logger log("lib");
            log.set_console_output(m_test_stream);
            log.add_sink(sink_holding(std::make_shared<logs_on_destroy>(log)));
            log.add_sink(sink_holding(std::make_shared<logs_on_destroy>(other)));
        }

        EXPECT_TRUE(m_test_stream.str().contains("[INFO] [lib]: capture destroyed"));
        EXPECT_TRUE(other_stream.str().contains("[INFO] [other]: capture destroyed"));
    }

    // Test 4: what a capture logs while the logger is destroyed still reaches the file
    {
        const std::string file = unique_file();
        {
            logcoe::logger log("lib");
            log.disable_console_output();
            EXPECT_TRUE(log.set_file_output(file).has_value());
            log.add_sink(sink_holding(std::make_shared<logs_on_destroy>(log)));
        }

        EXPECT_TRUE(read_file(file).contains("[INFO] [lib]: capture destroyed"));
    }

    // Test 5: a file that a capture sets while the logger is destroyed is released
    {
        const std::string file = unique_file();
        {
            logcoe::logger log("lib");
            log.disable_console_output();
            auto sets_file =
                std::shared_ptr<void>(nullptr, [&](void *) { EXPECT_TRUE(log.set_file_output(file).has_value()); });
            log.add_sink([guard = std::move(sets_file)](logcoe::log_level, std::string_view) { });
        }

        logcoe::logger other("other");
        EXPECT_TRUE(other.set_file_output(file).has_value());
    }
}

TEST_F(LogcoeTests, SinkMove)
{
    // Test 1: the sinks and their level go with the logger, the source has none
    {
        std::vector<std::string> lines;
        logcoe::logger source("source");
        source.disable_console_output();
        source.set_log_level(logcoe::log_level::warning, logcoe::log_output::sink);
        const auto id = source.add_sink(record_to(lines));

        logcoe::logger target(std::move(source));
        source.error("ignored");
        source.remove_sink(id);
        target.info("low");
        target.warning("high");

        EXPECT_EQ(source.add_sink(record_to(lines)), 0u);
        EXPECT_EQ(target.get_log_level(logcoe::log_output::sink), logcoe::log_level::warning);
        ASSERT_EQ(lines.size(), 1u);
        EXPECT_TRUE(lines[0].contains("[WARNING] [source]: high"));

        source = logcoe::logger("revived");
        source.disable_console_output();
        EXPECT_FALSE(source.is_enabled(logcoe::log_level::error));

        target.remove_sink(id);
        EXPECT_FALSE(target.is_enabled(logcoe::log_level::error));
    }

    // Test 2: move assignment drops the old sinks, and their ids don't match the new ones
    {
        std::vector<std::string> old_lines;
        std::vector<std::string> new_lines;
        logcoe::logger target("target");
        logcoe::logger source("source");
        source.disable_console_output();
        const auto old_id = target.add_sink(record_to(old_lines));
        const auto new_id = source.add_sink(record_to(new_lines));

        target = std::move(source);
        target.remove_sink(old_id);
        target.info("kept");

        EXPECT_TRUE(old_lines.empty());
        EXPECT_EQ(new_lines.size(), 1u);

        target.remove_sink(new_id);
        target.info("gone");
        EXPECT_EQ(new_lines.size(), 1u);
    }
}

//==============================================================================
//                        Independent Loggers
//==============================================================================

TEST_F(LogcoeTests, LibrariesAndGame)
{
    // Test 1: 2 library loggers and a game logger each keep their own tag, level, stream and file
    {
        std::stringstream stream_a;
        std::stringstream stream_b;
        std::stringstream stream_game;
        const auto file_a = unique_file();
        const auto file_b = unique_file();
        const auto file_game = unique_file();
        logcoe::logger lib_a("libA");
        logcoe::logger lib_b("libB");
        logcoe::logger game("game");
        lib_a.set_console_output(stream_a);
        lib_b.set_console_output(stream_b);
        game.set_console_output(stream_game);
        lib_a.set_log_level(logcoe::log_level::error);
        lib_b.set_log_level(logcoe::log_level::warning);
        game.set_log_level(logcoe::log_level::debug);
        ASSERT_TRUE(lib_a.set_file_output(file_a).has_value());
        ASSERT_TRUE(lib_b.set_file_output(file_b).has_value());
        ASSERT_TRUE(game.set_file_output(file_game).has_value());

        for (auto *log : {&lib_a, &lib_b, &game})
        {
            log->debug("d");
            log->warning("w");
            log->error("e");
        }
        lib_a.disable_file_output();
        lib_b.disable_file_output();
        game.disable_file_output();

        EXPECT_FALSE(stream_a.str().contains("[WARNING]"));
        EXPECT_TRUE(stream_a.str().contains("[ERROR] [libA]: e"));
        EXPECT_FALSE(stream_b.str().contains("[DEBUG]"));
        EXPECT_TRUE(stream_b.str().contains("[WARNING] [libB]: w"));
        EXPECT_TRUE(stream_game.str().contains("[DEBUG] [game]: d"));
        EXPECT_FALSE(stream_game.str().contains("libA"));
        EXPECT_FALSE(read_file(file_a).contains("[WARNING]"));
        EXPECT_TRUE(read_file(file_a).contains("[libA]"));
        EXPECT_TRUE(read_file(file_b).contains("[WARNING] [libB]: w"));
        EXPECT_FALSE(read_file(file_b).contains("[DEBUG]"));
        EXPECT_TRUE(read_file(file_game).contains("[DEBUG] [game]: d"));
        EXPECT_FALSE(read_file(file_game).contains("libB"));
    }
}

//==============================================================================
//                        File In Use
//==============================================================================

TEST_F(LogcoeTests, FileInUse)
{
    // Test 1: a held path is refused with an ERROR line, and both files keep their lines
    {
        const auto file_a = unique_file();
        const auto file_b = unique_file();
        logcoe::logger a("a");
        logcoe::logger b("b");
        a.disable_console_output();
        b.set_console_output(m_test_stream);
        ASSERT_TRUE(a.set_file_output(file_a).has_value());
        ASSERT_TRUE(b.set_file_output(file_b).has_value());
        a.info("from a");
        b.info("before");

        EXPECT_TRUE(is_in_use(b.set_file_output(file_a)));
        b.info("after");

        EXPECT_TRUE(m_test_stream.str().contains("[ERROR] [logcoe]: Log file already in use: " + file_a));
        EXPECT_TRUE(read_file(file_a).contains("from a"));
        EXPECT_FALSE(read_file(file_a).contains("already in use"));
        EXPECT_TRUE(read_file(file_b).contains("before"));
        EXPECT_TRUE(read_file(file_b).contains("after"));
    }

    // Test 2: a relative path taken before the file exists matches the absolute one
    {
        const auto file = unique_file();
        logcoe::logger a("a");
        logcoe::logger b("b");
        a.disable_console_output();
        b.disable_console_output();
        ASSERT_FALSE(std::filesystem::exists(file));
        ASSERT_TRUE(a.set_file_output(file).has_value());

        EXPECT_TRUE(is_in_use(b.set_file_output(std::filesystem::absolute(file).string())));
        EXPECT_TRUE(is_in_use(b.set_file_output("./" + file)));
    }
}

TEST_F(LogcoeTests, FileInUseThroughSymlink)
{
    // Test 1: a symlink to a held file is refused and the file keeps its lines
    {
        const auto file = unique_file();
        const auto link = unique_file();
        logcoe::logger a("a");
        logcoe::logger b("b");
        a.disable_console_output();
        b.disable_console_output();
        ASSERT_TRUE(a.set_file_output(file).has_value());
        a.info("from a");
        std::error_code ec;
        std::filesystem::create_symlink(file, link, ec);
        if (ec) GTEST_SKIP() << "Can't create symlinks here: " << ec.message();

        EXPECT_TRUE(is_in_use(b.set_file_output(link)));
        EXPECT_TRUE(read_file(file).contains("from a"));
    }

    // Test 2: a file opened through a symlink with no target yet holds the target
    {
        const auto file = unique_file();
        const auto link = unique_file();
        logcoe::logger a("a");
        logcoe::logger b("b");
        a.disable_console_output();
        b.disable_console_output();
        std::error_code ec;
        std::filesystem::create_symlink(file, link, ec);
        if (ec) GTEST_SKIP() << "Can't create symlinks here: " << ec.message();
        ASSERT_TRUE(a.set_file_output(link).has_value());

        EXPECT_TRUE(is_in_use(b.set_file_output(file)));
        EXPECT_TRUE(a.set_file_output(link).has_value());
    }

    // Test 3: a symlink that points at itself fails to open
    {
        const auto link = unique_file();
        logcoe::logger log("lib");
        log.disable_console_output();
        std::error_code ec;
        std::filesystem::create_symlink(link, link, ec);
        if (ec) GTEST_SKIP() << "Can't create symlinks here: " << ec.message();

        auto result = log.set_file_output(link);

        ASSERT_FALSE(result.has_value());
        EXPECT_EQ(result.error(), logcoe::error_reason::file_open_failure);
    }
}

//==============================================================================
//                        Releasing A File
//==============================================================================

TEST_F(LogcoeTests, ReleaseFile)
{
    logcoe::logger other("other");
    other.disable_console_output();

    // Test 1: setting the logger's own path again works and keeps it held
    {
        const auto file = unique_file();
        logcoe::logger log("lib");
        log.disable_console_output();
        ASSERT_TRUE(log.set_file_output(file).has_value());

        EXPECT_TRUE(log.set_file_output(file).has_value());
        EXPECT_TRUE(log.set_file_output(std::filesystem::absolute(file).string()).has_value());
        EXPECT_TRUE(is_in_use(other.set_file_output(file)));
    }

    // Test 2: destroying the logger releases the path
    {
        const auto file = unique_file();
        {
            logcoe::logger log("lib");
            log.disable_console_output();
            ASSERT_TRUE(log.set_file_output(file).has_value());
        }

        EXPECT_TRUE(other.set_file_output(file).has_value());
        other.disable_file_output();
    }

    // Test 3: move assignment releases the old path and keeps the moved one held
    {
        const auto old_file = unique_file();
        const auto new_file = unique_file();
        logcoe::logger target("target");
        logcoe::logger source("source");
        target.disable_console_output();
        source.disable_console_output();
        ASSERT_TRUE(target.set_file_output(old_file).has_value());
        ASSERT_TRUE(source.set_file_output(new_file).has_value());

        target = std::move(source);

        EXPECT_TRUE(is_in_use(other.set_file_output(new_file)));
        EXPECT_TRUE(other.set_file_output(old_file).has_value());
        other.disable_file_output();
    }

    // Test 4: a moved-from logger doesn't release the file it gave away
    {
        const auto file = unique_file();
        auto source = std::make_unique<logcoe::logger>("source");
        source->disable_console_output();
        ASSERT_TRUE(source->set_file_output(file).has_value());
        logcoe::logger target(std::move(*source));

        source->disable_file_output();
        source.reset();
        target.info("still open");

        EXPECT_TRUE(is_in_use(other.set_file_output(file)));
        EXPECT_TRUE(read_file(file).contains("still open"));
    }

    // Test 5: disable_file_output releases the path, and asking for it again is checked
    {
        const auto file = unique_file();
        logcoe::logger log("lib");
        log.disable_console_output();
        ASSERT_TRUE(log.set_file_output(file).has_value());

        log.disable_file_output();

        EXPECT_TRUE(other.set_file_output(file).has_value());
        EXPECT_TRUE(is_in_use(log.set_file_output(file)));
        other.disable_file_output();
    }

    // Test 6: changing the path releases the old one
    {
        const auto old_file = unique_file();
        const auto new_file = unique_file();
        logcoe::logger log("lib");
        log.disable_console_output();
        ASSERT_TRUE(log.set_file_output(old_file).has_value());

        ASSERT_TRUE(log.set_file_output(new_file).has_value());

        EXPECT_TRUE(other.set_file_output(old_file).has_value());
        EXPECT_TRUE(is_in_use(other.set_file_output(new_file)));
        other.disable_file_output();
    }

    // Test 7: an open failure releases the old path and doesn't hold the failed one
    {
        const auto file = unique_file();
        const auto parent = unique_file();
        std::ofstream(parent) << '\n';
        const std::string bad_path = parent + "/test.log";
        logcoe::logger log("lib");
        log.disable_console_output();
        ASSERT_TRUE(log.set_file_output(file).has_value());

        ASSERT_FALSE(log.set_file_output(bad_path).has_value());

        auto result = other.set_file_output(bad_path);
        ASSERT_FALSE(result.has_value());
        EXPECT_EQ(result.error(), logcoe::error_reason::file_open_failure);
        EXPECT_TRUE(other.set_file_output(file).has_value());
        EXPECT_TRUE(is_in_use(log.set_file_output(file)));
    }
}

//==============================================================================
//                        Hardened Log Files
//==============================================================================

TEST_F(LogcoeTests, DefaultFileNameSymlink)
{
    const time_guard time(0);

    // Test 1: a symlink with no target is not followed
    {
        const auto target = unique_file();
        logcoe::logger log("planted");
        log.disable_console_output();
        ASSERT_TRUE(log.set_file_output("").has_value());
        const auto name = log.get_file_path().filename().string();
        log.disable_file_output();
        std::filesystem::remove(name);
        std::error_code ec;
        std::filesystem::create_symlink(target, name, ec);
        if (ec) GTEST_SKIP() << "Can't create symlinks here: " << ec.message();
        m_files.push_back(name);

        ASSERT_TRUE(log.set_file_output("").has_value());
        m_files.push_back(log.get_file_path().filename().string());

        EXPECT_TRUE(m_files.back().ends_with("_2.log")) << m_files.back();
        EXPECT_FALSE(std::filesystem::exists(target));
    }
}

TEST_F(LogcoeTests, DefaultFileNameDeleted)
{
    const time_guard time(0);

    // Test 1: a deleted log that is still held keeps its name
    {
        logcoe::logger first("deleted");
        logcoe::logger second("deleted");
        first.disable_console_output();
        second.disable_console_output();
        ASSERT_TRUE(first.set_file_output("").has_value());
        m_files.push_back(first.get_file_path().filename().string());
        std::error_code ec;
        std::filesystem::remove(m_files.back(), ec);
        if (ec) GTEST_SKIP() << "Can't delete an open file here: " << ec.message();

        ASSERT_TRUE(second.set_file_output("").has_value());
        m_files.push_back(second.get_file_path().filename().string());

        EXPECT_TRUE(m_files.back().ends_with("_2.log")) << m_files.back();
    }
}

TEST_F(LogcoeTests, FileNameWithNul)
{
    // Test 1: nothing is created, the current file is closed and the name is escaped
    {
        const auto current = unique_file();
        const auto file = unique_file();
        logcoe::logger log("lib");
        log.set_console_output(m_test_stream);
        ASSERT_TRUE(log.set_file_output(current).has_value());

        const auto result = log.set_file_output(file + std::string("\0x", 2));

        ASSERT_FALSE(result.has_value());
        EXPECT_EQ(result.error(), logcoe::error_reason::file_open_failure);
        EXPECT_FALSE(std::filesystem::exists(file));
        EXPECT_TRUE(log.get_file_path().empty());
        EXPECT_TRUE(m_test_stream.str().contains("Failed to open log file: " + file + "\\x00x"));
    }
}

TEST_F(LogcoeTests, FileInUseAfterOpen)
{
    // Test 1: a link to the old name of a deleted log that is still held turns file output off
    {
        const auto file = unique_file();
        const auto link = unique_file();
        logcoe::logger owner("owner");
        logcoe::logger log("lib");
        owner.disable_console_output();
        log.set_console_output(m_test_stream);
        ASSERT_TRUE(owner.set_file_output(file).has_value());
        std::error_code ec;
        std::filesystem::remove(file, ec);
        if (ec) GTEST_SKIP() << "Can't delete an open file here: " << ec.message();
        std::filesystem::create_symlink(file, link, ec);
        if (ec) GTEST_SKIP() << "Can't create symlinks here: " << ec.message();

        const auto result = log.set_file_output(link);

        ASSERT_FALSE(result.has_value());
        EXPECT_EQ(result.error(), logcoe::error_reason::file_open_failure);
        EXPECT_TRUE(log.get_file_path().empty());
        EXPECT_TRUE(m_test_stream.str().contains("Log file already in use: " + link));
        EXPECT_TRUE(is_in_use(log.set_file_output(file)));
    }
}

//==============================================================================
//                        Time Format Safety
//==============================================================================

TEST_F(LogcoeTests, TimeFormatSafety)
{
    logcoe::logger log("lib");
    log.set_console_output(m_test_stream);

    // Test 1: anything but a standard specifier, a color code or a tab is rejected
    {
        for (const std::string format : {"%Q", "%", "abc %", "%E", "%O", "%Ea", "%Oc", "%-d", "%s", "%n", "a\nb",
                                         "\x1b[2J", "\x1b", "\x7f", "\xc2\x9b"})
        {
            const auto result = log.set_time_format(format);
            ASSERT_FALSE(result.has_value()) << format;
            EXPECT_EQ(result.error(), logcoe::error_reason::invalid_time_format);
        }
    }

    // Test 2: every allowed specifier, a color code and a tab are accepted
    {
        for (const char specifier : std::string_view("aAbBcCdDeFgGhHIjmMprRStTuUVwWxXyYzZ%"))
            EXPECT_TRUE(log.set_time_format(std::string("x%") + specifier).has_value()) << specifier;
        for (const char specifier : std::string_view("cCxXyY"))
            EXPECT_TRUE(log.set_time_format(std::string("%E") + specifier).has_value()) << specifier;
        for (const char specifier : std::string_view("deHImMSuUVwWy"))
            EXPECT_TRUE(log.set_time_format(std::string("%O") + specifier).has_value()) << specifier;
        EXPECT_TRUE(log.set_time_format("\x1b[1;38:5:2m%H\x1b[m\t").has_value());
    }

    // Test 3: a result that stops fitting later falls back to the default format
    {
        constexpr std::time_t SUNDAY_NOON = 1767528000;
        constexpr std::time_t WEDNESDAY_NOON = SUNDAY_NOON + 3 * 24 * 60 * 60;
        std::string format;
        for (int i = 0; i < 40; ++i)
            format += "%A";
        {
            const time_guard time(SUNDAY_NOON);
            ASSERT_TRUE(log.set_time_format(format).has_value());
        }
        const time_guard time(WEDNESDAY_NOON);
        m_test_stream.str("");

        log.info("x");

        EXPECT_TRUE(std::regex_match(m_test_stream.str(),
                                     std::regex("\\[0[78]/01/2026__\\d{2}:\\d{2}:00\\] \\[INFO\\] \\[lib\\]: x\n")));
    }
}

//==============================================================================
//                        Control Characters
//==============================================================================

TEST_F(LogcoeTests, ControlCharacters)
{
    std::vector<std::string> lines;
    logcoe::logger log("lib");
    log.set_console_output(m_test_stream);
    ASSERT_TRUE(log.set_time_format("TIME").has_value());
    log.add_sink(record_to(lines));

    auto expect_message = [&](std::string_view message, const std::string &expected)
    {
        m_test_stream.str("");
        lines.clear();

        log.info(message);

        const std::string line = "[TIME] [INFO] [lib]: " + expected;
        EXPECT_EQ(m_test_stream.str(), line + '\n');
        EXPECT_EQ(lines, std::vector<std::string>{line});
    };

    // Test 1: a new line can't pass as a new record
    {
        expect_message("a\n[TIME] [ERROR] forged", "a\n    [TIME] [ERROR] forged");
        expect_message("a\r\nb\n\nc", "a\n    b\n    \n    c");
        expect_message("a\rb", "a\\rb");
    }

    // Test 2: one trailing new line is dropped
    {
        expect_message("a\n", "a");
        expect_message("a\r\n", "a");
        expect_message("a\n\n", "a\n    ");
    }

    // Test 3: control characters and escape codes that are not colors show as text
    {
        expect_message(std::string_view("a\0b", 3), "a\\x00b");
        expect_message("\x01\x7f", "\\x01\\x7f");
        expect_message("\x1b[2J", "\\x1b[2J");
        expect_message("\x1b]0;title\x07", "\\x1b]0;title\\x07");
        expect_message("\x1b]52;c;eA==\x07", "\\x1b]52;c;eA==\\x07");
        expect_message("\x1b[31", "\\x1b[31");
        expect_message("\xc2\x9b"
                       "2J",
                       "\\x9b2J");
    }

    // Test 4: tabs, backslashes and other UTF-8 text are unchanged
    {
        expect_message("a\tb \\n \xc2\xa0 \xc3\xa9 \xf0\x9f\x99\x82 \xc2",
                       "a\tb \\n \xc2\xa0 \xc3\xa9 \xf0\x9f\x99\x82 \xc2");
    }

    // Test 5: a color code passes and the line ends with a reset
    {
        expect_message("\x1b[1;31mred", "\x1b[1;31mred\x1b[0m");
    }

    // Test 6: a sink's exception text is indented and escaped
    {
        logcoe::logger thrower("lib");
        thrower.set_console_output(m_test_stream);
        ASSERT_TRUE(thrower.set_time_format("TIME").has_value());
        thrower.add_sink([](logcoe::log_level, std::string_view) { throw std::runtime_error("a\n\x07"); });
        m_test_stream.str("");

        thrower.info("x");

        EXPECT_TRUE(m_test_stream.str().contains("Sink threw an exception: a\n    \\x07\n"));
    }
}

TEST_F(LogcoeTests, ControlCharactersInNames)
{
    // Test 1: a tag stays on one line
    {
        logcoe::logger log("a\nb\x1b");
        log.set_console_output(m_test_stream);
        ASSERT_TRUE(log.set_time_format("TIME").has_value());

        log.info("x");

        EXPECT_EQ(m_test_stream.str(), "[TIME] [INFO] [a\\nb\\x1b]: x\n");
    }

    // Test 2: file names and a rejected time format stay on one line in logcoe's errors
    {
        const auto parent = unique_file();
        std::ofstream(parent) << '\n';
        logcoe::logger log("lib");
        log.set_console_output(m_test_stream);
        ASSERT_TRUE(log.set_time_format("TIME").has_value());
        m_test_stream.str("");

        EXPECT_FALSE(log.set_file_output(parent + "/a\nb.log").has_value());
        EXPECT_FALSE(log.set_time_format("a\nb").has_value());

        EXPECT_TRUE(m_test_stream.str().contains("a\\nb.log\n"));
        EXPECT_TRUE(m_test_stream.str().contains("\"a\\nb\". Keeping"));
        EXPECT_EQ(count_of(m_test_stream.str(), "\n"), 2u);
    }

    // Test 3: the reset is in console, file and sink text with a color code, and not without one
    {
        const auto file = unique_file();
        std::vector<std::string> lines;
        logcoe::logger log("lib");
        log.set_console_output(m_test_stream);
        log.set_console_color(logcoe::color_mode::always);
        ASSERT_TRUE(log.set_time_format("TIME").has_value());
        ASSERT_TRUE(log.set_file_output(file).has_value());
        log.add_sink(record_to(lines));
        m_test_stream.str("");

        log.info("\x1b[35mx");
        log.info("y");

        EXPECT_EQ(m_test_stream.str(), "[TIME] \x1b[32m[INFO]\x1b[0m [lib]: \x1b[35mx\x1b[0m\n"
                                       "[TIME] \x1b[32m[INFO]\x1b[0m [lib]: y\n");
        EXPECT_EQ(read_file(file), "[TIME] [INFO] [lib]: \x1b[35mx\x1b[0m\n[TIME] [INFO] [lib]: y\n");
        EXPECT_EQ(lines, (std::vector<std::string>{"[TIME] [INFO] [lib]: \x1b[35mx\x1b[0m", "[TIME] [INFO] [lib]: y"}));
    }
}

//==============================================================================
//                        No Throw
//==============================================================================

TEST_F(LogcoeTests, LoggingDoesNotThrow)
{
    std::vector<std::string> lines;
    logcoe::logger log("lib");
    log.set_console_output(m_test_stream);
    ASSERT_TRUE(log.set_time_format("TIME").has_value());
    log.add_sink(record_to(lines));

    // Test 1: a format that fails at runtime is logged as an error
    {
        int width = -1;

        EXPECT_NO_THROW(log.debug("{:{}}", 1, width));
        EXPECT_NO_THROW(log.info("{:{}}", 1, width));
        EXPECT_NO_THROW(log.warning("{:{}}", 1, width));
        EXPECT_NO_THROW(log.error("{:{}}", 1, width));

        ASSERT_EQ(lines.size(), 4u);
        EXPECT_TRUE(lines[0].starts_with("[TIME] [ERROR] [logcoe]: Failed to format message: "));
    }

    // Test 2: the same for a formatter that throws something else
    {
        lines.clear();

        EXPECT_NO_THROW(log.info("{}", unformattable{}));

        EXPECT_EQ(lines,
                  std::vector<std::string>{"[TIME] [ERROR] [logcoe]: Failed to format message: unknown exception"});
    }

    // Test 3: a console stream that throws doesn't stop the file and the sinks
    {
        const auto file = unique_file();
        failing_buf buf;
        std::ostream stream(&buf);
        stream.exceptions(std::ios::badbit | std::ios::failbit);
        log.set_console_output(stream);
        ASSERT_TRUE(log.set_file_output(file).has_value());
        buf.m_is_failing = true;
        lines.clear();

        EXPECT_NO_THROW(log.info("x"));
        EXPECT_NO_THROW(log.set_console_output(m_test_stream));

        EXPECT_TRUE(read_file(file).contains("[INFO] [lib]: x\n"));
        ASSERT_FALSE(lines.empty());
        EXPECT_EQ(lines[0], "[TIME] [INFO] [lib]: x");
    }

    // Test 4: a throwing flush is caught when the console is replaced or turned off
    {
        class throwing_sync_buf : public std::stringbuf
        {
        protected:
            int sync() override { throw std::runtime_error("sync"); }
        };
        throwing_sync_buf buf;
        std::ostream stream(&buf);
        stream.exceptions(std::ios::badbit);
        log.set_console_output(stream);

        EXPECT_NO_THROW(log.set_console_output(stream));
        EXPECT_NO_THROW(log.disable_console_output());
    }
}

//==============================================================================
//                        Failed Writes
//==============================================================================

TEST_F(LogcoeTests, FailedConsoleWrites)
{
    failing_buf buf;
    std::ostream stream(&buf);
    std::vector<std::string> lines;
    logcoe::logger log("lib");
    log.set_console_output(stream);
    ASSERT_TRUE(log.set_time_format("TIME").has_value());
    log.add_sink(record_to(lines));
    const std::string report = "[TIME] [ERROR] [logcoe]: Failed to write to the console";

    // Test 1: an outage is reported once to the other outputs, and the console recovers
    {
        buf.m_is_failing = true;
        log.info("a");
        log.info("b");
        buf.m_is_failing = false;
        log.info("c");

        EXPECT_EQ(lines, (std::vector<std::string>{"[TIME] [INFO] [lib]: a", report, "[TIME] [INFO] [lib]: b",
                                                   "[TIME] [INFO] [lib]: c"}));
        EXPECT_EQ(buf.str(), "[TIME] [INFO] [lib]: c\n");
    }

    // Test 2: a second outage is reported again
    {
        lines.clear();
        buf.m_is_failing = true;

        log.info("d");

        EXPECT_EQ(lines, (std::vector<std::string>{"[TIME] [INFO] [lib]: d", report}));
    }

    // Test 3: a stream the app muted stays muted, with no report
    {
        std::stringstream muted;
        muted.setstate(std::ios::badbit);
        std::ostream empty(nullptr);
        lines.clear();

        log.set_console_output(muted);
        log.info("e");
        log.set_console_output(empty);
        log.info("f");

        EXPECT_TRUE(muted.bad());
        EXPECT_TRUE(muted.str().empty());
        EXPECT_EQ(lines, (std::vector<std::string>{"[TIME] [INFO] [lib]: e", "[TIME] [INFO] [lib]: f"}));
    }
}

TEST_F(LogcoeTests, FailedConsoleFlush)
{
    unflushable_buf buf;
    logcoe::logger log("lib");

    // Test 1: the app still sees that its stream failed
    {
        std::ostream stream(&buf);
        log.set_console_output(stream);

        log.disable_console_output();

        EXPECT_TRUE(stream.bad());
    }

    // Test 2: a stream with exceptions on doesn't throw out of the logger
    {
        std::ostream stream(&buf);
        stream.exceptions(std::ios::badbit);
        log.set_console_output(stream);

        EXPECT_NO_THROW(log.disable_console_output());
        EXPECT_TRUE(stream.bad());
    }
}

#if defined(__GLIBCXX__) && !defined(_WIN32)
TEST_F(LogcoeTests, CancelledThread)
{
    cancelling_buf buf;
    std::ostream stream(&buf);
    logcoe::logger log("lib");
    bool has_returned = false;

    // Test 1: a thread cancelled inside a write unwinds out of the log call
    {
        log.set_console_output(stream);

        std::thread([&]
        {
            log.info("x");
            has_returned = true;
        }).join();

        EXPECT_FALSE(has_returned);
    }

    // Test 2: the same inside a flush
    {
        stream.clear();

        std::thread([&]
        {
            log.disable_console_output();
            has_returned = true;
        }).join();

        EXPECT_FALSE(has_returned);
    }

    // Test 3: the same inside a formatter
    {
        std::stringstream enabled;
        log.set_console_output(enabled);

        std::thread([&]
        {
            log.info("{}", cancelling{});
            has_returned = true;
        }).join();

        EXPECT_FALSE(has_returned);
        log.disable_console_output();
    }

    // Test 4: the same inside a sink
    {
        const auto sink = log.add_sink([](logcoe::log_level, std::string_view) { cancel_this_thread(); });

        std::thread([&]
        {
            log.info("x");
            has_returned = true;
        }).join();

        EXPECT_FALSE(has_returned);
        log.remove_sink(sink);
    }
}
#endif

#ifndef _WIN32
TEST_F(LogcoeTests, FailedFileWrites)
{
    const auto file = unique_file();
    std::vector<std::string> lines;
    logcoe::logger log("lib");
    log.set_console_output(m_test_stream);
    ASSERT_TRUE(log.set_time_format("TIME").has_value());
    ASSERT_TRUE(log.set_file_output(file).has_value());
    log.add_sink(record_to(lines));
    const std::string report = "[TIME] [ERROR] [logcoe]: Failed to write to the log file";

    // Test 1: an outage is reported once to the other outputs, and the file recovers
    {
        {
            const file_size_guard limit(0);
            log.info("a");
            log.info("b");
        }
        log.info("c");

        EXPECT_EQ(count_of(m_test_stream.str(), report), 1u);
        EXPECT_EQ(std::ranges::count(lines, report), 1);
        EXPECT_TRUE(read_file(file).contains("[INFO] [lib]: c\n"));
    }

    // Test 2: a second outage is reported again
    {
        {
            const file_size_guard limit(0);
            log.info("d");
        }

        EXPECT_EQ(count_of(m_test_stream.str(), report), 2u);
    }

    // Test 3: an output that fails while it gets a report is reported on the next line
    {
        const std::string console_report = "[TIME] [ERROR] [logcoe]: Failed to write to the console";
        rejecting_buf buf;
        buf.m_text = report;
        std::ostream stream(&buf);
        log.set_console_output(stream);
        log.info("recovered");
        {
            const file_size_guard limit(0);
            log.info("e");
        }

        log.info("f");

        EXPECT_EQ(count_of(read_file(file), console_report), 1u);
        EXPECT_EQ(std::ranges::count(lines, console_report), 1);
    }
}
#endif

TEST_F(LogcoeTests, FailedWriteDuringSinkException)
{
    rejecting_buf buf;
    buf.m_text = "Sink threw an exception";
    std::ostream stream(&buf);
    logcoe::logger log("lib");
    log.set_console_output(stream);
    ASSERT_TRUE(log.set_time_format("TIME").has_value());

    // Test 1: the report runs after the sinks, so a later sink still can't log
    {
        std::vector<std::string> lines;
        log.add_sink([](logcoe::log_level, std::string_view) { throw std::runtime_error("boom"); });
        log.add_sink([&](logcoe::log_level, std::string_view text)
        {
            lines.emplace_back(text);
            log.info("from the sink");
        });

        log.info("x");

        const std::string report = "[TIME] [ERROR] [logcoe]: Failed to write to the console";
        EXPECT_EQ(lines, (std::vector<std::string>{"[TIME] [INFO] [lib]: x", report}));
        EXPECT_FALSE(buf.str().contains("from the sink"));
    }
}
