#include <logcoe.hpp>
#include <gtest/gtest.h>
#include <support/counted_value.hpp>
#include <testcoe.hpp>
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

TESTCOE_DESCRIBE_SUITE(LogcoeStripTests, "No-op stub tests");

class LogcoeStripTests : public ::testing::Test
{
protected:
    std::stringstream m_test_stream;
    std::string m_test_filename;

    void SetUp() override
    {
        m_test_filename =
            "test_logfile_" + std::to_string(std::chrono::system_clock::now().time_since_epoch().count()) + ".log";
    }

    void TearDown() override
    {
        if (std::filesystem::exists(m_test_filename)) std::filesystem::remove(m_test_filename);
    }
};

//==============================================================================
//                        Logger
//==============================================================================

TEST_F(LogcoeStripTests, Logger)
{
    logcoe::logger log("lib");

    // Test 1: logging writes nothing and nothing is enabled
    {
        log.set_console_output(m_test_stream);
        g_format_count = 0;
        log.debug("Debug message");
        log.info("Info message");
        log.warning("Warning message");
        log.error("Error message");
        int width = -1;
        log.debug("{:{}}", 1, width);
        log.info("{:{}}", 1, width);
        log.warning("{:{}}", 1, width);
        log.error("{:{}}", 1, width);
        log.debug("{}", counted_value{});
        log.info("{}", counted_value{});
        log.warning("{}", counted_value{});
        log.error("{}", counted_value{});

        EXPECT_EQ(g_format_count, 0);
        EXPECT_TRUE(m_test_stream.str().empty());
        EXPECT_FALSE(log.is_enabled(logcoe::log_level::error));
        EXPECT_EQ(log.get_log_level(), logcoe::log_level::none);
        EXPECT_EQ(log.get_log_level(logcoe::log_output::file), logcoe::log_level::none);
    }

    // Test 2: setters succeed and create no file
    {
        log.set_log_level(logcoe::log_level::debug);
        log.set_log_level(logcoe::log_level::debug, logcoe::log_output::file);
        log.disable_console_output();
        log.set_console_color(logcoe::color_mode::always);

        EXPECT_TRUE(log.set_file_output(m_test_filename).has_value());
        EXPECT_TRUE(log.set_time_format("bogus").has_value());
        EXPECT_TRUE(log.get_file_path().empty());
        log.disable_file_output();

        EXPECT_FALSE(std::filesystem::exists(m_test_filename));
    }

    // Test 3: moving compiles and the moved-from logger stays disabled
    {
        logcoe::logger other(std::move(log));

        EXPECT_FALSE(log.is_enabled(logcoe::log_level::error));

        log = std::move(other);

        EXPECT_FALSE(other.is_enabled(logcoe::log_level::error));
    }

    // Test 4: two loggers can ask for one path, no file is held
    {
        logcoe::logger first("first");
        logcoe::logger second("second");

        EXPECT_TRUE(first.set_file_output(m_test_filename).has_value());
        EXPECT_TRUE(second.set_file_output(m_test_filename).has_value());
        EXPECT_FALSE(std::filesystem::exists(m_test_filename));
    }

    // Test 5: a sink is not added and never called
    {
        int calls = 0;
        logcoe::logger sink_log("sink");

        const auto id = sink_log.add_sink([&calls](logcoe::log_level, std::string_view) { ++calls; });
        sink_log.error("Error message");
        sink_log.remove_sink(id);

        EXPECT_EQ(id, 0u);
        EXPECT_EQ(calls, 0);
        EXPECT_FALSE(sink_log.is_enabled(logcoe::log_level::error));
    }
}
