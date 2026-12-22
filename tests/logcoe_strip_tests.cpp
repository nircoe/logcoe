#include <logcoe.hpp>
#include <gtest/gtest.h>
#include <support/counted_value.hpp>
#include <chrono>
#include <filesystem>
#include <sstream>
#include <string>
#include <string_view>
#include <utility>

using namespace test_utils;

//==============================================================================
//                    LogcoeStripTests - stripped stubs
//==============================================================================

class LogcoeStripTests : public ::testing::Test
{
protected:
    std::stringstream m_test_stream;
    std::string m_test_filename;

    void SetUp() override
    {
        m_test_filename =
            "test_logfile_" + std::to_string(std::chrono::system_clock::now().time_since_epoch().count()) + ".log";
        while (logcoe::is_initialized())
        {
            logcoe::shutdown();
        }
    }

    void TearDown() override
    {
        while (logcoe::is_initialized())
        {
            logcoe::shutdown();
        }
        if (std::filesystem::exists(m_test_filename)) std::filesystem::remove(m_test_filename);
    }
};

//==============================================================================
//                        Initialize And State Queries
//==============================================================================

TEST_F(LogcoeStripTests, InitializeAndStateQueries)
{
    logcoe::initialize(logcoe::log_level::info);

    // Test 1: is_initialized is always false
    {
        EXPECT_FALSE(logcoe::is_initialized());
    }

    // Test 2: log level stays none
    {
        EXPECT_EQ(logcoe::get_log_level(), logcoe::log_level::none);
    }

    // Test 3: set_log_level has no effect
    {
        logcoe::set_log_level(logcoe::log_level::debug);
        EXPECT_EQ(logcoe::get_log_level(), logcoe::log_level::none);
    }

    // Test 4: per output levels stay none
    {
        logcoe::set_log_level(logcoe::log_level::debug, logcoe::log_output::console);
        logcoe::set_log_level(logcoe::log_level::debug, logcoe::log_output::file);

        EXPECT_EQ(logcoe::get_log_level(logcoe::log_output::console), logcoe::log_level::none);
        EXPECT_EQ(logcoe::get_log_level(logcoe::log_output::file), logcoe::log_level::none);
    }

    // Test 5: no level is enabled
    {
        EXPECT_FALSE(logcoe::is_enabled(logcoe::log_level::error));
    }
}

//==============================================================================
//                        Console Output
//==============================================================================

TEST_F(LogcoeStripTests, ConsoleOutput)
{
    logcoe::initialize();
    logcoe::set_console_output(m_test_stream);

    // Test 1: log calls write nothing to the console
    {
        logcoe::debug("Debug message");
        logcoe::info("Info message");
        logcoe::warning("Warning message");
        logcoe::error("Error message");

        EXPECT_TRUE(m_test_stream.str().empty());
    }

    // Test 2: disable_console_output writes nothing
    {
        logcoe::disable_console_output();
        EXPECT_TRUE(m_test_stream.str().empty());
    }

    // Test 3: format calls write nothing and skip std::format
    {
        g_format_count = 0;

        logcoe::debug("{}", counted_value{});
        logcoe::info("{}", counted_value{});
        logcoe::warning("{}", counted_value{});
        logcoe::error("{}", counted_value{});

        EXPECT_TRUE(m_test_stream.str().empty());
        EXPECT_EQ(g_format_count, 0);
    }

    // Test 4: string_view and std::string arguments write nothing
    {
        const std::string text = "text";

        logcoe::info(std::string_view(text));
        logcoe::error(text);

        EXPECT_TRUE(m_test_stream.str().empty());
    }
}

//==============================================================================
//                        File Output
//==============================================================================

TEST_F(LogcoeStripTests, FileOutput)
{
    logcoe::initialize();

    // Test 1: set_file_output succeeds
    {
        auto result = logcoe::set_file_output(m_test_filename);
        EXPECT_TRUE(result.has_value());
    }

    // Test 2: no file is created
    {
        EXPECT_FALSE(std::filesystem::exists(m_test_filename));
    }

    // Test 3: disable_file_output creates no file
    {
        logcoe::disable_file_output();
        EXPECT_FALSE(std::filesystem::exists(m_test_filename));
    }
}

//==============================================================================
//                        Time Format
//==============================================================================

TEST_F(LogcoeStripTests, TimeFormat)
{
    logcoe::initialize();

    // Test 1: any time format is accepted
    {
        auto result = logcoe::set_time_format("bogus");
        EXPECT_TRUE(result.has_value());
    }

    // Test 2: a valid time format is accepted
    {
        auto result = logcoe::set_time_format("%H:%M:%S");
        EXPECT_TRUE(result.has_value());
    }
}

//==============================================================================
//                        Lifecycle
//==============================================================================

TEST_F(LogcoeStripTests, Lifecycle)
{
    // Test 1: shutdown without initialize doesn't throw
    {
        EXPECT_NO_THROW(logcoe::shutdown());
    }

    // Test 2: initialize with file output creates no file
    {
        logcoe::initialize();
        logcoe::shutdown();
        logcoe::initialize(logcoe::log_level::debug, "", true, true, m_test_filename);
        logcoe::shutdown();

        EXPECT_FALSE(std::filesystem::exists(m_test_filename));
    }
}

//==============================================================================
//                        Logger
//==============================================================================

TEST_F(LogcoeStripTests, Logger)
{
    logcoe::logger log("lib");

    // Test 1: logging writes nothing and nothing is enabled
    {
        log.set_console_output(m_test_stream);
        log.debug("Debug message");
        log.error("{}", counted_value{});

        EXPECT_TRUE(m_test_stream.str().empty());
        EXPECT_FALSE(log.is_enabled(logcoe::log_level::error));
        EXPECT_EQ(log.get_log_level(), logcoe::log_level::none);
        EXPECT_EQ(log.get_log_level(logcoe::log_output::file), logcoe::log_level::none);
    }

    // Test 2: setters succeed and create no file
    {
        log.set_log_level(logcoe::log_level::debug);
        log.disable_console_output();

        EXPECT_TRUE(log.set_file_output(m_test_filename).has_value());
        EXPECT_TRUE(log.set_time_format("bogus").has_value());
        log.disable_file_output();

        EXPECT_FALSE(std::filesystem::exists(m_test_filename));
    }

    // Test 3: moving compiles and the moved-from logger stays disabled
    {
        logcoe::logger other(std::move(log));

        EXPECT_FALSE(log.is_enabled(logcoe::log_level::error));
    }

    // Test 4: two loggers can ask for one path, no file is held
    {
        logcoe::logger first("first");
        logcoe::logger second("second");

        EXPECT_TRUE(first.set_file_output(m_test_filename).has_value());
        EXPECT_TRUE(second.set_file_output(m_test_filename).has_value());
        EXPECT_FALSE(std::filesystem::exists(m_test_filename));
    }
}
