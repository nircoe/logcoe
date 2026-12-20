#include <logcoe.hpp>
#include <gtest/gtest.h>
#include <support/counted_value.hpp>
#include <chrono>
#include <filesystem>
#include <format>
#include <fstream>
#include <iostream>
#include <ostream>
#include <regex>
#include <set>
#include <sstream>
#include <streambuf>
#include <string>
#include <string_view>
#include <system_error>
#include <utility>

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

    template <typename... args_t> void forward_info(std::format_string<args_t...> fmt, args_t &&...args)
    {
        logcoe::info(fmt, std::forward<args_t>(args)...);
    }

} // namespace

//==============================================================================
//                    LogcoeTests - Functional behavior
//==============================================================================

class LogcoeTests : public ::testing::Test
{
protected:
    std::stringstream m_test_stream;
    std::string m_test_filename;
    std::set<std::string> m_existing_default_logs;

    void SetUp() override
    {
        m_test_filename =
            "test_logfile_" + std::to_string(std::chrono::system_clock::now().time_since_epoch().count()) + ".log";

        while (logcoe::is_initialized())
        {
            logcoe::shutdown();
        }

        m_existing_default_logs = list_default_logs();
    }

    void TearDown() override
    {
        while (logcoe::is_initialized())
        {
            logcoe::shutdown();
        }

        if (std::filesystem::exists(m_test_filename)) std::filesystem::remove(m_test_filename);

        remove_created_default_logs();
    }

    std::set<std::string> list_default_logs()
    {
        std::set<std::string> names;
        std::error_code ec;
        for (const auto &entry : std::filesystem::directory_iterator(".", ec))
        {
            const std::string name = entry.path().filename().string();
            if (name.starts_with("logcoe_")) names.insert(name);
        }
        return names;
    }

    std::set<std::string> created_default_logs()
    {
        std::set<std::string> created;
        for (const auto &name : list_default_logs())
            if (!m_existing_default_logs.contains(name)) created.insert(name);
        return created;
    }

    void remove_created_default_logs()
    {
        std::error_code ec;
        for (const auto &name : created_default_logs())
            std::filesystem::remove_all(name, ec);
    }

    void expect_default_logs_are_plain_files()
    {
        const auto created = created_default_logs();
        EXPECT_FALSE(created.empty());
        const std::regex shape("logcoe_\\d{4}-\\d{2}-\\d{2}_\\d{2}-\\d{2}-\\d{2}\\.log");
        for (const auto &name : created)
        {
            EXPECT_TRUE(std::filesystem::is_regular_file(name)) << name;
            EXPECT_TRUE(std::regex_match(name, shape)) << name;
        }
    }

    std::string read_log_file(const std::string &filename)
    {
        std::ifstream file(filename);
        if (!file.is_open()) return "";

        std::stringstream buffer;
        buffer << file.rdbuf();
        return buffer.str();
    }

    bool matches_log_pattern(const std::string &text,
                             logcoe::log_level level,
                             const std::string &message,
                             const std::string &source = "")
    {
        std::string level_str;
        switch (level)
        {
            case logcoe::log_level::debug:
                level_str = "DEBUG";
                break;
            case logcoe::log_level::info:
                level_str = "INFO";
                break;
            case logcoe::log_level::warning:
                level_str = "WARNING";
                break;
            case logcoe::log_level::error:
                level_str = "ERROR";
                break;
            case logcoe::log_level::none:
                level_str = "NONE";
                break;
        }

        std::string pattern = "\\[.*?\\] \\[" + level_str + "\\]";

        if (!source.empty()) pattern += " \\[" + source + "\\]";

        pattern += ": " + message;

        std::regex re(pattern);
        return std::regex_search(text, re);
    }
};

//==============================================================================
//                        Initialization
//==============================================================================

TEST_F(LogcoeTests, Initialization)
{
    // Test 1: default initialization
    {
        logcoe::initialize();

        EXPECT_EQ(logcoe::get_log_level(), logcoe::log_level::debug);

        logcoe::info("Test info message");

        logcoe::shutdown();
    }

    // Test 2: custom initialization with a file
    {
        logcoe::initialize(logcoe::log_level::info, "", true, true, m_test_filename);

        EXPECT_EQ(logcoe::get_log_level(), logcoe::log_level::info);

        logcoe::info("Test debug message");

        EXPECT_TRUE(std::filesystem::exists(m_test_filename));

        std::string file_content = read_log_file(m_test_filename);
        EXPECT_TRUE(matches_log_pattern(file_content, logcoe::log_level::info, "Test debug message"));

        logcoe::shutdown();
    }

    // Test 3: out of range log level
    {
        logcoe::initialize(static_cast<logcoe::log_level>(7));
        EXPECT_TRUE(logcoe::is_initialized());

        logcoe::set_console_output(m_test_stream);
        logcoe::set_log_level(logcoe::log_level::info);
        logcoe::info("After out of range level");

        EXPECT_TRUE(matches_log_pattern(m_test_stream.str(), logcoe::log_level::info, "After out of range level"));

        logcoe::shutdown();
        EXPECT_FALSE(logcoe::is_initialized());
    }
}

//==============================================================================
//                        Not Initialized
//==============================================================================

TEST_F(LogcoeTests, NotInitialized)
{
    // Test 1: setters, disables and log calls do nothing before initialize
    {
        logcoe::set_log_level(logcoe::log_level::error);
        logcoe::set_log_level(logcoe::log_level::error, logcoe::log_output::file);
        logcoe::set_console_output(m_test_stream);
        logcoe::disable_console_output();
        logcoe::disable_file_output();
        logcoe::info("Before initialize");
        logcoe::shutdown();

        EXPECT_FALSE(logcoe::is_initialized());
        EXPECT_TRUE(m_test_stream.str().empty());
    }

    // Test 2: those calls leave no state behind
    {
        logcoe::initialize();
        logcoe::info("After initialize");

        EXPECT_EQ(logcoe::get_log_level(), logcoe::log_level::debug);
        EXPECT_TRUE(m_test_stream.str().empty());
    }
}

//==============================================================================
//                        Log Level
//==============================================================================

TEST_F(LogcoeTests, LogLevel)
{
    // Test 1: messages below the level are filtered
    {
        logcoe::initialize(logcoe::log_level::warning);
        logcoe::set_console_output(m_test_stream);

        logcoe::debug("Debug message");
        logcoe::info("Info message");

        logcoe::warning("Warning message");
        logcoe::error("Error message");

        std::string output = m_test_stream.str();

        EXPECT_FALSE(matches_log_pattern(output, logcoe::log_level::debug, "Debug message"));
        EXPECT_FALSE(matches_log_pattern(output, logcoe::log_level::info, "Info message"));

        EXPECT_TRUE(matches_log_pattern(output, logcoe::log_level::warning, "Warning message"));
        EXPECT_TRUE(matches_log_pattern(output, logcoe::log_level::error, "Error message"));

        logcoe::shutdown();
    }

    // Test 2: set_log_level changes the level
    {
        logcoe::initialize(logcoe::log_level::error);
        EXPECT_EQ(logcoe::get_log_level(), logcoe::log_level::error);

        logcoe::set_log_level(logcoe::log_level::debug);
        EXPECT_EQ(logcoe::get_log_level(), logcoe::log_level::debug);
    }
}

//==============================================================================
//                        Per Output Log Level
//==============================================================================

TEST_F(LogcoeTests, PerOutputFiltering)
{
    // Test 1: console at warning, file at debug
    {
        logcoe::initialize(logcoe::log_level::debug, "", true, true, m_test_filename);
        logcoe::set_console_output(m_test_stream);
        logcoe::set_log_level(logcoe::log_level::warning, logcoe::log_output::console);

        logcoe::debug("Debug message");
        logcoe::warning("Warning message");

        const std::string console_content = m_test_stream.str();
        EXPECT_FALSE(matches_log_pattern(console_content, logcoe::log_level::debug, "Debug message"));
        EXPECT_TRUE(matches_log_pattern(console_content, logcoe::log_level::warning, "Warning message"));

        const std::string file_content = read_log_file(m_test_filename);
        EXPECT_TRUE(matches_log_pattern(file_content, logcoe::log_level::debug, "Debug message"));
        EXPECT_TRUE(matches_log_pattern(file_content, logcoe::log_level::warning, "Warning message"));

        logcoe::shutdown();
    }

    // Test 2: console at debug, file at warning
    {
        m_test_stream.str("");
        logcoe::initialize(logcoe::log_level::debug, "", true, true, m_test_filename);
        logcoe::set_console_output(m_test_stream);
        logcoe::set_log_level(logcoe::log_level::warning, logcoe::log_output::file);

        logcoe::debug("Debug message");
        logcoe::warning("Warning message");

        const std::string console_content = m_test_stream.str();
        EXPECT_TRUE(matches_log_pattern(console_content, logcoe::log_level::debug, "Debug message"));
        EXPECT_TRUE(matches_log_pattern(console_content, logcoe::log_level::warning, "Warning message"));

        const std::string file_content = read_log_file(m_test_filename);
        EXPECT_FALSE(matches_log_pattern(file_content, logcoe::log_level::debug, "Debug message"));
        EXPECT_TRUE(matches_log_pattern(file_content, logcoe::log_level::warning, "Warning message"));

        logcoe::shutdown();
    }

    // Test 3: console at none is silent while the file still logs
    {
        m_test_stream.str("");
        logcoe::initialize(logcoe::log_level::debug, "", true, true, m_test_filename);
        logcoe::set_console_output(m_test_stream);
        logcoe::set_log_level(logcoe::log_level::none, logcoe::log_output::console);

        logcoe::error("Error message");

        EXPECT_TRUE(m_test_stream.str().empty());
        EXPECT_TRUE(matches_log_pattern(read_log_file(m_test_filename), logcoe::log_level::error, "Error message"));

        logcoe::shutdown();
    }

    // Test 4: a file level set before set_file_output applies once the file is on
    {
        logcoe::initialize();
        logcoe::set_console_output(m_test_stream);
        logcoe::set_log_level(logcoe::log_level::error, logcoe::log_output::file);

        EXPECT_TRUE(logcoe::set_file_output(m_test_filename).has_value());
        logcoe::warning("Warning message");
        logcoe::error("Error message");

        const std::string file_content = read_log_file(m_test_filename);
        EXPECT_FALSE(matches_log_pattern(file_content, logcoe::log_level::warning, "Warning message"));
        EXPECT_TRUE(matches_log_pattern(file_content, logcoe::log_level::error, "Error message"));

        logcoe::shutdown();
    }

    // Test 5: format calls format only what at least one output accepts
    {
        m_test_stream.str("");
        logcoe::initialize(logcoe::log_level::debug, "", true, true, m_test_filename);
        logcoe::set_console_output(m_test_stream);
        logcoe::set_log_level(logcoe::log_level::error, logcoe::log_output::console);
        logcoe::set_log_level(logcoe::log_level::warning, logcoe::log_output::file);
        g_format_count = 0;

        logcoe::info("info {}", counted_value{});
        EXPECT_EQ(g_format_count, 0);

        logcoe::warning("warning {}", counted_value{});
        EXPECT_EQ(g_format_count, 1);

        EXPECT_TRUE(m_test_stream.str().empty());
        EXPECT_TRUE(matches_log_pattern(read_log_file(m_test_filename), logcoe::log_level::warning, "warning"));
    }
}

TEST_F(LogcoeTests, PerOutputLevelState)
{
    // Test 1: initialize sets both levels
    {
        logcoe::initialize(logcoe::log_level::warning);

        EXPECT_EQ(logcoe::get_log_level(logcoe::log_output::console), logcoe::log_level::warning);
        EXPECT_EQ(logcoe::get_log_level(logcoe::log_output::file), logcoe::log_level::warning);
        EXPECT_EQ(logcoe::get_log_level(), logcoe::log_level::warning);
    }

    // Test 2: get_log_level returns the lower of two differing levels
    {
        logcoe::set_log_level(logcoe::log_level::error, logcoe::log_output::console);
        logcoe::set_log_level(logcoe::log_level::debug, logcoe::log_output::file);

        EXPECT_EQ(logcoe::get_log_level(logcoe::log_output::console), logcoe::log_level::error);
        EXPECT_EQ(logcoe::get_log_level(logcoe::log_output::file), logcoe::log_level::debug);
        EXPECT_EQ(logcoe::get_log_level(), logcoe::log_level::debug);

        logcoe::set_log_level(logcoe::log_level::info, logcoe::log_output::console);
        logcoe::set_log_level(logcoe::log_level::error, logcoe::log_output::file);

        EXPECT_EQ(logcoe::get_log_level(), logcoe::log_level::info);
    }

    // Test 3: a second initialize leaves differing levels alone
    {
        logcoe::initialize(logcoe::log_level::debug);

        EXPECT_EQ(logcoe::get_log_level(logcoe::log_output::console), logcoe::log_level::info);
        EXPECT_EQ(logcoe::get_log_level(logcoe::log_output::file), logcoe::log_level::error);
    }

    // Test 4: set_log_level without a target overrides both
    {
        logcoe::set_log_level(logcoe::log_level::warning);

        EXPECT_EQ(logcoe::get_log_level(logcoe::log_output::console), logcoe::log_level::warning);
        EXPECT_EQ(logcoe::get_log_level(logcoe::log_output::file), logcoe::log_level::warning);
    }

    // Test 5: both levels are none after shutdown
    {
        logcoe::shutdown();
        logcoe::shutdown();

        EXPECT_EQ(logcoe::get_log_level(logcoe::log_output::console), logcoe::log_level::none);
        EXPECT_EQ(logcoe::get_log_level(logcoe::log_output::file), logcoe::log_level::none);
    }

    // Test 6: set_log_level with a target before initialize has no effect
    {
        logcoe::set_log_level(logcoe::log_level::debug, logcoe::log_output::console);
        logcoe::set_log_level(logcoe::log_level::debug, logcoe::log_output::file);

        EXPECT_EQ(logcoe::get_log_level(logcoe::log_output::console), logcoe::log_level::none);
        EXPECT_EQ(logcoe::get_log_level(logcoe::log_output::file), logcoe::log_level::none);
    }
}

//==============================================================================
//                        Is Enabled
//==============================================================================

TEST_F(LogcoeTests, IsEnabled)
{
    // Test 1: false before initialize and after shutdown
    {
        EXPECT_FALSE(logcoe::is_enabled(logcoe::log_level::error));

        logcoe::initialize();
        logcoe::shutdown();

        EXPECT_FALSE(logcoe::is_enabled(logcoe::log_level::error));
    }

    // Test 2: false below the log level, true at and above it
    {
        logcoe::initialize(logcoe::log_level::warning);

        EXPECT_FALSE(logcoe::is_enabled(logcoe::log_level::debug));
        EXPECT_FALSE(logcoe::is_enabled(logcoe::log_level::info));
        EXPECT_TRUE(logcoe::is_enabled(logcoe::log_level::warning));
        EXPECT_TRUE(logcoe::is_enabled(logcoe::log_level::error));
    }

    // Test 3: false for none, also when the output levels are none
    {
        EXPECT_FALSE(logcoe::is_enabled(logcoe::log_level::none));

        logcoe::set_log_level(logcoe::log_level::none);

        EXPECT_FALSE(logcoe::is_enabled(logcoe::log_level::none));
        EXPECT_FALSE(logcoe::is_enabled(logcoe::log_level::error));
    }

    // Test 4: true when only one of two outputs accepts the level
    {
        EXPECT_TRUE(logcoe::set_file_output(m_test_filename).has_value());
        logcoe::set_log_level(logcoe::log_level::error, logcoe::log_output::console);
        logcoe::set_log_level(logcoe::log_level::info, logcoe::log_output::file);

        EXPECT_TRUE(logcoe::is_enabled(logcoe::log_level::info));

        logcoe::set_log_level(logcoe::log_level::info, logcoe::log_output::console);
        logcoe::set_log_level(logcoe::log_level::error, logcoe::log_output::file);

        EXPECT_TRUE(logcoe::is_enabled(logcoe::log_level::info));
    }

    // Test 5: the level of a disabled output doesn't count
    {
        logcoe::disable_console_output();

        EXPECT_FALSE(logcoe::is_enabled(logcoe::log_level::info));
        EXPECT_TRUE(logcoe::is_enabled(logcoe::log_level::error));
    }

    // Test 6: false with both outputs disabled
    {
        logcoe::disable_file_output();

        EXPECT_FALSE(logcoe::is_enabled(logcoe::log_level::error));
    }
}

//==============================================================================
//                        Internal Error Messages
//==============================================================================

TEST_F(LogcoeTests, InternalErrorLevel)
{
    const std::string bad_path = "nonexistent_dir/" + m_test_filename;
    const std::string bad_format(300, 'x');

    // Test 1: a console at warning still shows the setter errors
    {
        logcoe::initialize(logcoe::log_level::warning, "", false);
        logcoe::set_console_output(m_test_stream);

        EXPECT_FALSE(logcoe::set_file_output(bad_path).has_value());
        EXPECT_FALSE(logcoe::set_time_format(bad_format).has_value());

        EXPECT_NE(m_test_stream.str().find("[logcoe] ERROR: Failed to open log file"), std::string::npos);
        EXPECT_NE(m_test_stream.str().find("[logcoe] ERROR: Invalid time format"), std::string::npos);

        logcoe::shutdown();
        m_test_stream.str("");
    }

    // Test 2: a console at warning still shows a file that initialize can't open
    {
        std::streambuf *cout_buf = std::cout.rdbuf(m_test_stream.rdbuf());
        logcoe::initialize(logcoe::log_level::warning, "", true, true, ".");
        logcoe::shutdown();
        std::cout.rdbuf(cout_buf);

        EXPECT_NE(m_test_stream.str().find("[logcoe] ERROR: Failed to open log file"), std::string::npos);

        m_test_stream.str("");
    }

    // Test 3: a console at none shows none of them
    {
        std::streambuf *cout_buf = std::cout.rdbuf(m_test_stream.rdbuf());
        logcoe::initialize(logcoe::log_level::none, "", true, true, ".");
        EXPECT_FALSE(logcoe::set_file_output(bad_path).has_value());
        EXPECT_FALSE(logcoe::set_time_format(bad_format).has_value());
        logcoe::shutdown();
        std::cout.rdbuf(cout_buf);

        EXPECT_TRUE(m_test_stream.str().empty());
    }
}

//==============================================================================
//                        Console
//==============================================================================

TEST_F(LogcoeTests, Console)
{
    // Test 1: output goes to the redirected stream
    {
        logcoe::initialize();
        logcoe::set_console_output(m_test_stream);

        logcoe::info("Test message");

        std::string output = m_test_stream.str();
        EXPECT_TRUE(matches_log_pattern(output, logcoe::log_level::info, "Test message"));

        logcoe::shutdown();
    }

    // Test 2: disable_console_output stops console output
    {
        m_test_stream.str("");
        logcoe::initialize();
        logcoe::set_console_output(m_test_stream);

        logcoe::info("Before disable");

        logcoe::disable_console_output();
        logcoe::info("After disable");

        std::string output = m_test_stream.str();
        EXPECT_TRUE(matches_log_pattern(output, logcoe::log_level::info, "Before disable"));
        EXPECT_FALSE(matches_log_pattern(output, logcoe::log_level::info, "After disable"));

        logcoe::shutdown();
    }

    // Test 3: source field appears in the message
    {
        m_test_stream.str("");
        logcoe::initialize(logcoe::log_level::debug, "TestSource");
        logcoe::set_console_output(m_test_stream);

        logcoe::info("Message with source");

        std::string output = m_test_stream.str();
        EXPECT_TRUE(matches_log_pattern(output, logcoe::log_level::info, "Message with source", "TestSource"));
    }

    // Test 4: disable_console_output with the console already off does nothing
    {
        logcoe::shutdown();
        logcoe::initialize(logcoe::log_level::debug, "", false, false);

        logcoe::disable_console_output();

        EXPECT_TRUE(logcoe::is_initialized());
        EXPECT_FALSE(logcoe::is_enabled(logcoe::log_level::error));
    }
}

//==============================================================================
//                        String View Parameters
//==============================================================================

TEST_F(LogcoeTests, StringViewParameters)
{
    logcoe::initialize();
    logcoe::set_console_output(m_test_stream);

    // Test 1: the message is read by its length, not up to a null terminator
    {
        const std::string buffer = "HelloWorld";
        const std::string_view view = buffer;

        logcoe::info(view.substr(0, 5));

        EXPECT_TRUE(m_test_stream.str().ends_with(": Hello\n"));
    }

    // Test 2: literal and std::string callers log the same text
    {
        m_test_stream.str("");

        logcoe::warning("literal message");
        logcoe::error(std::string("owned message"));

        std::string output = m_test_stream.str();
        EXPECT_TRUE(matches_log_pattern(output, logcoe::log_level::warning, "literal message"));
        EXPECT_TRUE(matches_log_pattern(output, logcoe::log_level::error, "owned message"));
    }

    // Test 3: a view message gets the default source
    {
        logcoe::shutdown();
        m_test_stream.str("");
        logcoe::initialize(logcoe::log_level::debug, "DefaultSource");
        logcoe::set_console_output(m_test_stream);

        logcoe::debug(std::string_view("view message"));

        EXPECT_TRUE(
            matches_log_pattern(m_test_stream.str(), logcoe::log_level::debug, "view message", "DefaultSource"));
    }

    // Test 4: braces in a message with no arguments are logged as is
    {
        m_test_stream.str("");
        const std::string runtime_message = "runtime {} {0} }{";

        logcoe::info("{}");
        logcoe::info("{{}}");
        logcoe::info(runtime_message);

        const std::string output = m_test_stream.str();
        EXPECT_NE(output.find(": {}\n"), std::string::npos);
        EXPECT_NE(output.find(": {{}}\n"), std::string::npos);
        EXPECT_NE(output.find(": " + runtime_message + "\n"), std::string::npos);
    }
}

//==============================================================================
//                        Formatted Logging
//==============================================================================

TEST_F(LogcoeTests, FormattedLogging)
{
    logcoe::initialize();
    logcoe::set_console_output(m_test_stream);

    // Test 1: format calls fill in their arguments at their own level
    {
        logcoe::debug("x = {}", 1);
        logcoe::info("{} and {}", "a", 2.5);
        logcoe::warning("no arguments");
        logcoe::error("{:>4}|", 7);

        std::string output = m_test_stream.str();
        EXPECT_TRUE(matches_log_pattern(output, logcoe::log_level::debug, "x = 1"));
        EXPECT_TRUE(matches_log_pattern(output, logcoe::log_level::info, "a and 2.5"));
        EXPECT_TRUE(matches_log_pattern(output, logcoe::log_level::warning, "no arguments"));
        EXPECT_TRUE(matches_log_pattern(output, logcoe::log_level::error, "   7\\|"));
    }

    // Test 2: the default source from initialize is used
    {
        logcoe::shutdown();
        m_test_stream.str("");
        logcoe::initialize(logcoe::log_level::debug, "DefaultSource");
        logcoe::set_console_output(m_test_stream);

        logcoe::info("x = {}", 1);

        EXPECT_TRUE(matches_log_pattern(m_test_stream.str(), logcoe::log_level::info, "x = 1", "DefaultSource"));
    }

    // Test 3: a filtered level skips std::format, an enabled one runs it
    {
        logcoe::set_log_level(logcoe::log_level::warning);
        g_format_count = 0;

        logcoe::debug("{}", counted_value{});
        logcoe::info("{}", counted_value{});
        EXPECT_EQ(g_format_count, 0);

        logcoe::warning("{}", counted_value{});
        logcoe::error("{}", counted_value{});
        EXPECT_EQ(g_format_count, 2);
    }

    // Test 4: the level of a disabled console doesn't trigger formatting
    {
        EXPECT_TRUE(logcoe::set_file_output(m_test_filename).has_value());
        logcoe::set_log_level(logcoe::log_level::debug, logcoe::log_output::console);
        logcoe::set_log_level(logcoe::log_level::error, logcoe::log_output::file);
        logcoe::disable_console_output();
        g_format_count = 0;

        logcoe::info("{}", counted_value{});

        EXPECT_EQ(g_format_count, 0);
    }

    // Test 5: every argument must be named, in any field form
    {
        logcoe::shutdown();
        m_test_stream.str("");
        logcoe::initialize();
        logcoe::set_console_output(m_test_stream);

        static_assert(logcoe::internal::uses_every_argument<1>("x {}"));
        static_assert(logcoe::internal::uses_every_argument<2>("{1} {0}"));
        static_assert(logcoe::internal::uses_every_argument<2>("{:>{}}"));
        static_assert(logcoe::internal::uses_every_argument<1>("{{}} {:x}"));
        static_assert(!logcoe::internal::uses_every_argument<1>("no field"));
        static_assert(!logcoe::internal::uses_every_argument<1>("{{}}"));
        static_assert(!logcoe::internal::uses_every_argument<2>("x {}"));
        static_assert(!logcoe::internal::uses_every_argument<2>("{1} {1}"));
        static_assert(!logcoe::internal::uses_every_argument<3>("{:>{}}"));

        logcoe::info("{1} {0}", "a", "b");
        logcoe::info("{:>{}}|", 7, 4);
        logcoe::info("{{}} {}", 5);

        std::string output = m_test_stream.str();
        EXPECT_TRUE(matches_log_pattern(output, logcoe::log_level::info, "b a"));
        EXPECT_TRUE(matches_log_pattern(output, logcoe::log_level::info, "   7\\|"));
        EXPECT_TRUE(matches_log_pattern(output, logcoe::log_level::info, "\\{\\} 5"));
    }

    // Test 6: a wrapper can forward its own std::format_string
    {
        m_test_stream.str("");

        forward_info("x = {}, y = {}", 1, "two");

        EXPECT_TRUE(matches_log_pattern(m_test_stream.str(), logcoe::log_level::info, "x = 1, y = two"));
    }

    // Test 7: warning and error skip std::format when their level is disabled
    {
        g_format_count = 0;

        logcoe::set_log_level(logcoe::log_level::error);
        logcoe::warning("{}", counted_value{});
        EXPECT_EQ(g_format_count, 0);

        logcoe::set_log_level(logcoe::log_level::none);
        logcoe::error("{}", counted_value{});
        EXPECT_EQ(g_format_count, 0);
    }
}

//==============================================================================
//                        Flush
//==============================================================================

TEST_F(LogcoeTests, Flush)
{
    // Test 1: every level flushes the console once per call
    {
        logcoe::initialize(logcoe::log_level::debug);
        sync_counting_buf buf;
        std::ostream stream(&buf);
        logcoe::set_console_output(stream);

        buf.reset();
        logcoe::debug("m");
        EXPECT_EQ(buf.sync_count(), 1);

        buf.reset();
        logcoe::info("m");
        EXPECT_EQ(buf.sync_count(), 1);

        buf.reset();
        logcoe::warning("m");
        EXPECT_EQ(buf.sync_count(), 1);

        buf.reset();
        logcoe::error("m");
        EXPECT_EQ(buf.sync_count(), 1);

        logcoe::disable_console_output();
    }
}

//==============================================================================
//                        File Output
//==============================================================================

TEST_F(LogcoeTests, FileOutput)
{
    // Test 1: file output can be enabled and disabled
    {
        logcoe::initialize();

        EXPECT_TRUE(logcoe::set_file_output(m_test_filename).has_value());

        logcoe::info("File test message");

        std::string file_content = read_log_file(m_test_filename);
        EXPECT_TRUE(matches_log_pattern(file_content, logcoe::log_level::info, "File test message"));

        logcoe::disable_file_output();
        logcoe::info("This shouldn't be in the file");

        file_content = read_log_file(m_test_filename);
        EXPECT_FALSE(matches_log_pattern(file_content, logcoe::log_level::info, "This shouldn't be in the file"));
    }

    // Test 2: set_file_output with a file already open closes it and opens the new one
    {
        const std::string second_filename = m_test_filename + ".second";

        EXPECT_TRUE(logcoe::set_file_output(m_test_filename).has_value());
        logcoe::info("Goes to the first file");

        EXPECT_TRUE(logcoe::set_file_output(second_filename).has_value());
        logcoe::info("Goes to the second file");

        EXPECT_TRUE(
            matches_log_pattern(read_log_file(m_test_filename), logcoe::log_level::info, "Goes to the first file"));
        EXPECT_FALSE(
            matches_log_pattern(read_log_file(m_test_filename), logcoe::log_level::info, "Goes to the second file"));
        EXPECT_TRUE(
            matches_log_pattern(read_log_file(second_filename), logcoe::log_level::info, "Goes to the second file"));

        logcoe::disable_file_output();

        std::error_code ec;
        std::filesystem::remove(second_filename, ec);
    }

    // Test 3: disable_file_output with no open file does nothing
    {
        logcoe::set_console_output(m_test_stream);

        logcoe::disable_file_output();

        EXPECT_TRUE(logcoe::is_initialized());

        logcoe::info("Still logging to the console");

        EXPECT_TRUE(matches_log_pattern(m_test_stream.str(), logcoe::log_level::info, "Still logging to the console"));
    }
}

//==============================================================================
//                        Initialize File Paths
//==============================================================================

TEST_F(LogcoeTests, InitializeFilePaths)
{
    const std::filesystem::path test_dir = m_test_filename + ".dir";
    const std::string nested_filename = (test_dir / "nested.log").string();
    std::error_code ec;

    // Test 1: a file in a missing parent dir creates the dir
    {
        std::filesystem::remove_all(test_dir, ec);

        logcoe::initialize(logcoe::log_level::debug, "", true, true, nested_filename);
        logcoe::info("In a new dir");
        logcoe::shutdown();

        EXPECT_TRUE(std::filesystem::is_directory(test_dir));
        EXPECT_TRUE(matches_log_pattern(read_log_file(nested_filename), logcoe::log_level::info, "In a new dir"));
    }

    // Test 2: a file in an existing dir
    {
        logcoe::initialize(logcoe::log_level::debug, "", true, true, nested_filename);
        logcoe::info("In an existing dir");
        logcoe::shutdown();

        EXPECT_TRUE(matches_log_pattern(read_log_file(nested_filename), logcoe::log_level::info, "In an existing dir"));

        std::filesystem::remove_all(test_dir, ec);
    }

    // Test 3: an existing file is replaced
    {
        {
            std::ofstream old_file(m_test_filename);
            old_file << "old content\n";
        }

        logcoe::initialize(logcoe::log_level::debug, "", true, true, m_test_filename);
        logcoe::info("New content");
        logcoe::shutdown();

        const std::string file_content = read_log_file(m_test_filename);
        EXPECT_EQ(file_content.find("old content"), std::string::npos);
        EXPECT_TRUE(matches_log_pattern(file_content, logcoe::log_level::info, "New content"));
    }
}

//==============================================================================
//                        Time Format
//==============================================================================

TEST_F(LogcoeTests, TimeFormat)
{
    // Test 1: custom time format is used in the output
    {
        logcoe::initialize();
        logcoe::set_console_output(m_test_stream);

        [[maybe_unused]] const auto result = logcoe::set_time_format("%H:%M:%S");

        logcoe::info("Custom time format");

        std::string output = m_test_stream.str();
        std::regex time_pattern("\\[\\d{2}:\\d{2}:\\d{2}\\]");
        EXPECT_TRUE(std::regex_search(output, time_pattern));
    }
}

//==============================================================================
//                        Default Filename
//==============================================================================

TEST_F(LogcoeTests, DefaultFilename)
{
    // Test 1: initialize with the default filename
    {
        logcoe::initialize(logcoe::log_level::debug, "", true, true);

        expect_default_logs_are_plain_files();

        // Close the file before deleting it. A leftover log would let the next block pass without creating its own.
        logcoe::shutdown();
        remove_created_default_logs();
    }

    // Test 2: initialize with an empty filename
    {
        logcoe::initialize(logcoe::log_level::debug, "", true, true, "");

        expect_default_logs_are_plain_files();

        logcoe::shutdown();
        remove_created_default_logs();
    }

    // Test 3: set_file_output with an empty filename
    {
        logcoe::initialize();

        EXPECT_TRUE(logcoe::set_file_output("").has_value());

        expect_default_logs_are_plain_files();

        logcoe::shutdown();
        remove_created_default_logs();
    }

    // Test 4: default filename ignores the time format
    {
        logcoe::initialize();
        EXPECT_TRUE(logcoe::set_time_format("%H:%M:%S").has_value());

        EXPECT_TRUE(logcoe::set_file_output("").has_value());

        expect_default_logs_are_plain_files();
    }
}
