#include <logcoe.hpp>
#include <gtest/gtest.h>
#include <support/counted_value.hpp>
#include <atomic>
#include <chrono>
#include <expected>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <sstream>
#include <string>
#include <system_error>
#include <thread>
#include <utility>
#include <vector>

using namespace test_utils;

namespace
{
    logcoe::logger g_namespace_logger("namespace");

    std::string read_file(const std::string &filename)
    {
        std::ifstream file(filename);
        return std::string(std::istreambuf_iterator<char>(file), std::istreambuf_iterator<char>());
    }

    bool contains(const std::string &text, const std::string &part) { return text.find(part) != std::string::npos; }

    bool is_in_use(const std::expected<void, logcoe::error_reason> &result)
    {
        return !result.has_value() && result.error() == logcoe::error_reason::file_in_use;
    }
} // namespace

//==============================================================================
//                    LogcoeLoggerTests - logcoe::logger class
//==============================================================================

class LogcoeLoggerTests : public ::testing::Test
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
            std::filesystem::remove(file);
    }
};

//==============================================================================
//                        Tags And Defaults
//==============================================================================

TEST_F(LogcoeLoggerTests, TagsAndDefaults)
{
    // Test 1: a new logger is enabled for every level with no initialize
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

        EXPECT_TRUE(contains(m_test_stream.str(), "[INFO] [lib]: hello"));
    }

    // Test 3: an empty tag drops its brackets
    {
        std::stringstream stream;
        logcoe::logger log("");
        log.set_console_output(stream);

        log.warning("hello");

        EXPECT_TRUE(contains(stream.str(), "[WARNING]: hello"));
        EXPECT_FALSE(contains(stream.str(), "[]"));
    }

    // Test 4: a logger at namespace scope works
    {
        g_namespace_logger.set_console_output(m_test_stream);
        m_test_stream.str("");

        g_namespace_logger.error("late");

        EXPECT_TRUE(contains(m_test_stream.str(), "[ERROR] [namespace]: late"));
        g_namespace_logger.disable_console_output();
    }
}

//==============================================================================
//                        Levels
//==============================================================================

TEST_F(LogcoeLoggerTests, Levels)
{
    logcoe::logger log("lib");
    log.set_console_output(m_test_stream);

    // Test 1: set_log_level filters lower levels
    {
        log.set_log_level(logcoe::log_level::warning);

        log.info("hidden");
        log.warning("shown");

        EXPECT_FALSE(contains(m_test_stream.str(), "hidden"));
        EXPECT_TRUE(contains(m_test_stream.str(), "shown"));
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
}

//==============================================================================
//                        Format Calls
//==============================================================================

TEST_F(LogcoeLoggerTests, FormatCalls)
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
        EXPECT_TRUE(contains(text, "[DEBUG] [lib]: a 1"));
        EXPECT_TRUE(contains(text, "[INFO] [lib]: b 2"));
        EXPECT_TRUE(contains(text, "[WARNING] [lib]: c 3"));
        EXPECT_TRUE(contains(text, "[ERROR] [lib]: d 4"));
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
}

//==============================================================================
//                        Outputs
//==============================================================================

TEST_F(LogcoeLoggerTests, Outputs)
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

        EXPECT_TRUE(contains(stream_a.str(), "from a"));
        EXPECT_FALSE(contains(stream_a.str(), "from b"));
        EXPECT_TRUE(contains(stream_b.str(), "from b"));
        EXPECT_TRUE(contains(read_file(file_b), "from b"));
        EXPECT_FALSE(contains(read_file(file_b), "from a"));
    }

    // Test 2: disable_console_output stops console output
    {
        logcoe::logger log("lib");
        log.set_console_output(m_test_stream);
        log.disable_console_output();

        log.error("nothing");

        EXPECT_TRUE(m_test_stream.str().empty());
        EXPECT_FALSE(log.is_enabled(logcoe::log_level::error));
    }

    // Test 3: set_file_output truncates an existing file
    {
        const auto file = unique_file();
        std::ofstream(file) << "old content\n";
        logcoe::logger log("lib");
        log.disable_console_output();

        ASSERT_TRUE(log.set_file_output(file).has_value());
        log.info("new");

        EXPECT_FALSE(contains(read_file(file), "old content"));
        EXPECT_TRUE(contains(read_file(file), "new"));
    }

    // Test 4: a missing directory fails and creates nothing
    {
        logcoe::logger log("lib");
        log.set_console_output(m_test_stream);

        auto result = log.set_file_output("logger_missing_dir/test.log");

        ASSERT_FALSE(result.has_value());
        EXPECT_EQ(result.error(), logcoe::error_reason::file_open_failure);
        EXPECT_FALSE(std::filesystem::exists("logger_missing_dir"));
        EXPECT_TRUE(contains(m_test_stream.str(), "[logcoe] ERROR: Failed to open log file"));
    }
}

//==============================================================================
//                        Time Format
//==============================================================================

TEST_F(LogcoeLoggerTests, TimeFormat)
{
    logcoe::logger log("lib");
    log.set_console_output(m_test_stream);

    // Test 1: a valid format is used
    {
        EXPECT_TRUE(log.set_time_format("TIME").has_value());

        log.info("x");

        EXPECT_TRUE(contains(m_test_stream.str(), "[TIME] [INFO] [lib]: x"));
    }

    // Test 2: an invalid format fails and keeps the old one
    {
        m_test_stream.str("");

        auto result = log.set_time_format("");

        ASSERT_FALSE(result.has_value());
        EXPECT_EQ(result.error(), logcoe::error_reason::invalid_time_format);
        EXPECT_TRUE(contains(m_test_stream.str(), "Invalid time format"));

        log.info("y");
        EXPECT_TRUE(contains(m_test_stream.str(), "[TIME] [INFO] [lib]: y"));
    }
}

//==============================================================================
//                        Default File Name
//==============================================================================

TEST_F(LogcoeLoggerTests, DefaultFileName)
{
    auto find_files = [](const std::string &prefix)
    {
        std::vector<std::filesystem::path> found;
        for (const auto &entry : std::filesystem::directory_iterator("."))
            if (entry.path().filename().string().starts_with(prefix)) found.push_back(entry.path());
        return found;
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
        for (const auto &path : find_files("logcoe_name_"))
            std::filesystem::remove(path);
    }

    // Test 2: unsafe characters in the tag become underscores
    {
        logcoe::logger log("my lib/x:1-y");
        log.disable_console_output();

        EXPECT_TRUE(log.set_file_output("").has_value());

        EXPECT_EQ(find_files("logcoe_my_lib_x_1-y_").size(), 1u);
        for (const auto &path : find_files("logcoe_my_lib_x_1-y_"))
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
            std::filesystem::remove(path);
    }
}

//==============================================================================
//                        Move
//==============================================================================

TEST_F(LogcoeLoggerTests, Move)
{
    // Test 1: a moved-from logger is a no-op and not enabled
    {
        logcoe::logger from("from");
        from.set_console_output(m_test_stream);
        logcoe::logger to(std::move(from));

        from.error("ignored");
        from.set_log_level(logcoe::log_level::debug);
        from.disable_file_output();

        EXPECT_TRUE(m_test_stream.str().empty());
        EXPECT_FALSE(from.is_enabled(logcoe::log_level::error));
        EXPECT_EQ(from.get_log_level(), logcoe::log_level::none);
        EXPECT_TRUE(from.set_file_output(unique_file()).has_value());
        EXPECT_TRUE(from.set_time_format("%H").has_value());
        EXPECT_FALSE(std::filesystem::exists(m_files.back()));

        to.info("kept");
        EXPECT_TRUE(contains(m_test_stream.str(), "[INFO] [from]: kept"));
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

        EXPECT_TRUE(contains(m_test_stream.str(), "[INFO] [source]: moved"));
        EXPECT_TRUE(read_file(old_file).empty());
    }
}

//==============================================================================
//                        Independent Loggers
//==============================================================================

TEST_F(LogcoeLoggerTests, LibrariesAndGame)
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

        EXPECT_FALSE(contains(stream_a.str(), "[WARNING]"));
        EXPECT_TRUE(contains(stream_a.str(), "[ERROR] [libA]: e"));
        EXPECT_FALSE(contains(stream_b.str(), "[DEBUG]"));
        EXPECT_TRUE(contains(stream_b.str(), "[WARNING] [libB]: w"));
        EXPECT_TRUE(contains(stream_game.str(), "[DEBUG] [game]: d"));
        EXPECT_FALSE(contains(stream_game.str(), "libA"));
        EXPECT_FALSE(contains(read_file(file_a), "[WARNING]"));
        EXPECT_TRUE(contains(read_file(file_a), "[libA]"));
        EXPECT_TRUE(contains(read_file(file_b), "[WARNING] [libB]: w"));
        EXPECT_FALSE(contains(read_file(file_b), "[DEBUG]"));
        EXPECT_TRUE(contains(read_file(file_game), "[DEBUG] [game]: d"));
        EXPECT_FALSE(contains(read_file(file_game), "libB"));
    }
}

//==============================================================================
//                        File In Use
//==============================================================================

TEST_F(LogcoeLoggerTests, FileInUse)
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

        EXPECT_TRUE(contains(m_test_stream.str(), "[logcoe] ERROR: Log file already in use: " + file_a));
        EXPECT_TRUE(contains(read_file(file_a), "from a"));
        EXPECT_FALSE(contains(read_file(file_a), "already in use"));
        EXPECT_TRUE(contains(read_file(file_b), "before"));
        EXPECT_TRUE(contains(read_file(file_b), "after"));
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

TEST_F(LogcoeLoggerTests, FileInUseThroughSymlink)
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
        EXPECT_TRUE(contains(read_file(file), "from a"));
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
}

//==============================================================================
//                        Releasing A File
//==============================================================================

TEST_F(LogcoeLoggerTests, ReleaseFile)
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

    // Test 4: disable_file_output releases the path, and asking for it again is checked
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

    // Test 5: changing the path releases the old one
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

    // Test 6: an open failure releases the old path and doesn't hold the failed one
    {
        const auto file = unique_file();
        const std::string missing = "logger_missing_dir/test.log";
        logcoe::logger log("lib");
        log.disable_console_output();
        ASSERT_TRUE(log.set_file_output(file).has_value());

        ASSERT_FALSE(log.set_file_output(missing).has_value());

        auto result = other.set_file_output(missing);
        ASSERT_FALSE(result.has_value());
        EXPECT_EQ(result.error(), logcoe::error_reason::file_open_failure);
        EXPECT_TRUE(other.set_file_output(file).has_value());
        EXPECT_TRUE(is_in_use(log.set_file_output(file)));
    }
}

//==============================================================================
//                        Concurrent Loggers
//==============================================================================

TEST_F(LogcoeLoggerTests, ConcurrentLoggers)
{
    // Test 1: threads creating and destroying loggers on their own paths are never refused
    {
        constexpr int THREAD_COUNT = 8;
        constexpr int LOGGERS_PER_THREAD = 50;
        std::vector<std::string> files;
        for (int i = 0; i < THREAD_COUNT; ++i)
            files.push_back(unique_file());
        std::atomic<int> failures = 0;
        std::vector<std::thread> threads;

        for (const auto &file : files)
            threads.emplace_back([&failures, &file]
            {
                for (int i = 0; i < LOGGERS_PER_THREAD; ++i)
                {
                    logcoe::logger log("lib");
                    log.disable_console_output();
                    if (!log.set_file_output(file).has_value()) ++failures;
                    log.info("from {}", file);
                }
            });
        for (auto &thread : threads)
            thread.join();

        EXPECT_EQ(failures, 0);
        logcoe::logger log("lib");
        log.disable_console_output();
        for (const auto &file : files)
        {
            EXPECT_TRUE(contains(read_file(file), "from " + file));
            EXPECT_TRUE(log.set_file_output(file).has_value());
        }
    }

    // Test 2: threads racing for one path, only one logger gets it
    {
        constexpr int THREAD_COUNT = 8;
        const auto file = unique_file();
        std::atomic<int> winners = 0;
        std::atomic<int> refused = 0;
        std::vector<logcoe::logger> loggers;
        for (int i = 0; i < THREAD_COUNT; ++i)
            loggers.emplace_back("lib").disable_console_output();
        std::vector<std::thread> threads;

        for (auto &log : loggers)
            threads.emplace_back([&log, &file, &winners, &refused]
            {
                const auto result = log.set_file_output(file);
                if (result.has_value()) ++winners;
                if (is_in_use(result)) ++refused;
            });
        for (auto &thread : threads)
            thread.join();

        EXPECT_EQ(winners, 1);
        EXPECT_EQ(refused, THREAD_COUNT - 1);
    }
}
