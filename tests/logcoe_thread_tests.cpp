#include <logcoe.hpp>
#include <gtest/gtest.h>
#include <testcoe.hpp>
#include <atomic>
#include <chrono>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <sstream>
#include <string>
#include <string_view>
#include <thread>
#include <vector>

//==============================================================================
//                    LogcoeThreadTests - Thread safety
//==============================================================================

TESTCOE_DESCRIBE_SUITE(LogcoeThreadTests, "Thread safety tests");

class LogcoeThreadTests : public ::testing::Test
{
protected:
    std::string m_test_filename;
    std::vector<std::string> m_files;
    std::stringstream m_test_stream;
    const int NUM_THREADS = 10;
    const int MESSAGES_PER_THREAD = 100;

    void SetUp() override
    {
        m_test_filename =
            "thread_test_" + std::to_string(std::chrono::system_clock::now().time_since_epoch().count()) + ".log";
    }

    void TearDown() override
    {
        if (std::filesystem::exists(m_test_filename)) std::filesystem::remove(m_test_filename);
        for (const auto &file : m_files)
            std::filesystem::remove(file);
    }

    std::string unique_file()
    {
        m_files.push_back(m_test_filename + "_" + std::to_string(m_files.size()));
        return m_files.back();
    }

    int count_log_entries(const std::string &filename, const std::string &pattern)
    {
        std::ifstream file(filename);
        if (!file.is_open()) return 0;

        std::string line;
        int count = 0;

        while (std::getline(file, line))
        {
            if (line.find(pattern) != std::string::npos) count++;
        }

        return count;
    }

    int count_log_entries_in_string(const std::string &content, const std::string &pattern)
    {
        std::istringstream stream(content);
        std::string line;
        int count = 0;

        while (std::getline(stream, line))
        {
            if (line.find(pattern) != std::string::npos) count++;
        }

        return count;
    }
};

//==============================================================================
//                        Concurrent File Logging
//==============================================================================

TEST_F(LogcoeThreadTests, ConcurrentFileLogging)
{
    logcoe::logger log("lib");
    log.disable_console_output();
    ASSERT_TRUE(log.set_file_output(m_test_filename).has_value());

    std::vector<std::thread> threads;
    std::atomic<int> thread_id_counter(0);

    for (int i = 0; i < NUM_THREADS; i++)
    {
        threads.emplace_back([this, &log, &thread_id_counter]()
        {
            int thread_id = thread_id_counter++;
            std::string thread_name = "Thread-" + std::to_string(thread_id);

            for (int j = 0; j < MESSAGES_PER_THREAD; j++)
            {
                std::string message = thread_name + " Message " + std::to_string(j);
                log.info(message);

                std::this_thread::sleep_for(std::chrono::microseconds(10));
            }
        });
    }

    for (auto &thread : threads)
        thread.join();

    log.disable_file_output();

    int expected_total = NUM_THREADS * MESSAGES_PER_THREAD;

    int actual_total = 0;
    for (int i = 0; i < NUM_THREADS; i++)
    {
        std::string thread_name = "Thread-" + std::to_string(i);
        int count = count_log_entries(m_test_filename, thread_name);

        EXPECT_EQ(count, MESSAGES_PER_THREAD)
            << "Thread " << i << " logged " << count << " messages, expected " << MESSAGES_PER_THREAD;

        actual_total += count;
    }

    EXPECT_EQ(actual_total, expected_total) << "Total messages: " << actual_total << ", expected: " << expected_total;
}

//==============================================================================
//                        Concurrent Console Output
//==============================================================================

TEST_F(LogcoeThreadTests, ConcurrentConsoleOutput)
{
    logcoe::logger log("lib");
    log.set_console_output(m_test_stream);

    std::vector<std::thread> threads;
    std::atomic<int> thread_id_counter(0);

    for (int i = 0; i < NUM_THREADS; i++)
    {
        threads.emplace_back([this, &log, &thread_id_counter]()
        {
            int thread_id = thread_id_counter++;
            std::string thread_name = "Thread-" + std::to_string(thread_id);

            for (int j = 0; j < MESSAGES_PER_THREAD; j++)
            {
                std::string message = thread_name + " Message " + std::to_string(j);
                log.info(message);

                std::this_thread::sleep_for(std::chrono::microseconds(10));
            }
        });
    }

    for (auto &thread : threads)
        thread.join();

    std::string output = m_test_stream.str();

    int actual_total = 0;
    for (int i = 0; i < NUM_THREADS; i++)
    {
        std::string thread_name = "Thread-" + std::to_string(i);
        int count = count_log_entries_in_string(output, thread_name);

        EXPECT_EQ(count, MESSAGES_PER_THREAD)
            << "Thread " << i << " logged " << count << " messages, expected " << MESSAGES_PER_THREAD;

        actual_total += count;
    }

    int expected_total = NUM_THREADS * MESSAGES_PER_THREAD;
    EXPECT_EQ(actual_total, expected_total) << "Total messages: " << actual_total << ", expected: " << expected_total;
}

//==============================================================================
//                        Concurrent Log Level Change
//==============================================================================

TEST_F(LogcoeThreadTests, ConcurrentLogLevelChange)
{
    logcoe::logger log("lib");
    log.set_log_level(logcoe::log_level::info);
    log.disable_console_output();
    ASSERT_TRUE(log.set_file_output(m_test_filename).has_value());

    std::vector<std::thread> threads;
    std::atomic<bool> start_flag(false);

    threads.emplace_back([&log, &start_flag]()
    {
        while (!start_flag.load())
        {
            std::this_thread::sleep_for(std::chrono::milliseconds(1));
        }

        for (int i = 0; i < 5; i++)
        {
            log.set_log_level(logcoe::log_level::debug);
            std::this_thread::sleep_for(std::chrono::milliseconds(20));
            log.set_log_level(logcoe::log_level::warning);
            std::this_thread::sleep_for(std::chrono::milliseconds(20));
            log.set_log_level(logcoe::log_level::info);
            std::this_thread::sleep_for(std::chrono::milliseconds(20));
        }
    });

    for (int level = 0; level < 3; level++)
    {
        threads.emplace_back([level, &log, &start_flag]()
        {
            while (!start_flag.load())
            {
                std::this_thread::sleep_for(std::chrono::milliseconds(1));
            }

            std::string level_name;
            void (logcoe::logger::*log_func)(std::string_view) = nullptr;

            switch (level)
            {
                case 0:
                    level_name = "DEBUG";
                    log_func = &logcoe::logger::debug;
                    break;
                case 1:
                    level_name = "INFO";
                    log_func = &logcoe::logger::info;
                    break;
                case 2:
                    level_name = "WARNING";
                    log_func = &logcoe::logger::warning;
                    break;
                default:
                    level_name = "ERROR";
                    log_func = &logcoe::logger::error;
                    break;
            }

            for (int i = 0; i < 100; i++)
            {
                std::string message = "Test " + std::to_string(i);
                (log.*log_func)(message);
                std::this_thread::sleep_for(std::chrono::milliseconds(5));
            }
        });
    }

    start_flag.store(true);

    for (auto &thread : threads)
        thread.join();

    log.disable_file_output();

    EXPECT_TRUE(std::filesystem::exists(m_test_filename));
    EXPECT_GT(std::filesystem::file_size(m_test_filename), 0);
}

//==============================================================================
//                        Concurrent Output Config Change
//==============================================================================

TEST_F(LogcoeThreadTests, ConcurrentOutputConfigChange)
{
    logcoe::logger log("lib");

    std::vector<std::thread> threads;
    std::atomic<bool> start_flag(false);

    threads.emplace_back([this, &log, &start_flag]()
    {
        while (!start_flag.load())
        {
            std::this_thread::sleep_for(std::chrono::milliseconds(1));
        }

        for (int i = 0; i < 5; i++)
        {
            [[maybe_unused]] const auto result = log.set_file_output(m_test_filename);
            std::this_thread::sleep_for(std::chrono::milliseconds(20));

            log.disable_file_output();
            std::this_thread::sleep_for(std::chrono::milliseconds(20));

            std::stringstream temp;
            log.set_console_output(temp);
            std::this_thread::sleep_for(std::chrono::milliseconds(20));

            log.set_console_output(std::cout);
            log.set_console_color(i % 2 == 0 ? logcoe::color_mode::always : logcoe::color_mode::never);
            std::this_thread::sleep_for(std::chrono::milliseconds(20));
        }
    });

    threads.emplace_back([&log, &start_flag]()
    {
        while (!start_flag.load())
        {
            std::this_thread::sleep_for(std::chrono::milliseconds(1));
        }

        for (int i = 0; i < 200; i++)
        {
            log.info("Test message " + std::to_string(i));
            std::this_thread::sleep_for(std::chrono::milliseconds(5));
        }
    });

    start_flag.store(true);

    for (auto &thread : threads)
        thread.join();
}

//==============================================================================
//                        Concurrent Level Checks
//==============================================================================

TEST_F(LogcoeThreadTests, ConcurrentLevelChecks)
{
    // Test 1: one thread changes levels and outputs while the others log and check the level
    {
        logcoe::logger log("lib");
        log.set_console_output(m_test_stream);
        std::atomic<bool> is_done = false;
        std::vector<std::thread> threads;

        for (int i = 0; i < NUM_THREADS; ++i)
            threads.emplace_back([&log, &is_done]
            {
                while (!is_done)
                {
                    if (log.is_enabled(logcoe::log_level::debug)) log.debug("debug message");
                    log.info("info {}", "message");
                    std::this_thread::yield();
                }
            });

        for (int i = 0; i < MESSAGES_PER_THREAD; ++i)
        {
            log.set_log_level(logcoe::log_level::error);
            log.set_log_level(logcoe::log_level::debug, logcoe::log_output::console);
            log.disable_console_output();
            EXPECT_TRUE(log.set_file_output(m_test_filename).has_value());
            log.disable_file_output();
            const auto id = log.add_sink([](logcoe::log_level, std::string_view) { });
            log.remove_sink(id);
            log.set_console_output(m_test_stream);
        }
        is_done = true;
        for (auto &thread : threads)
            thread.join();

        EXPECT_TRUE(log.is_enabled(logcoe::log_level::debug));
    }
}

//==============================================================================
//                        Concurrent Loggers
//==============================================================================

TEST_F(LogcoeThreadTests, ConcurrentLoggers)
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
            EXPECT_GT(count_log_entries(file, "from " + file), 0);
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
                if (!result.has_value() && result.error() == logcoe::error_reason::file_in_use) ++refused;
            });
        for (auto &thread : threads)
            thread.join();

        EXPECT_EQ(winners, 1);
        EXPECT_EQ(refused, THREAD_COUNT - 1);
    }
}

//==============================================================================
//                        Concurrent Sinks
//==============================================================================

TEST_F(LogcoeThreadTests, ConcurrentSinks)
{
    // Test 1: loggers on several threads share one sink and its calls never overlap
    {
        std::atomic<int> in_flight = 0;
        std::atomic<int> overlaps = 0;
        std::atomic<int> calls = 0;
        auto shared_sink = [&](logcoe::log_level, std::string_view)
        {
            if (++in_flight != 1) ++overlaps;
            std::this_thread::yield();
            ++calls;
            --in_flight;
        };
        std::vector<std::thread> threads;

        for (int i = 0; i < NUM_THREADS; ++i)
            threads.emplace_back([this, &shared_sink]
            {
                logcoe::logger log("lib");
                log.disable_console_output();
                log.add_sink(shared_sink);
                for (int j = 0; j < MESSAGES_PER_THREAD; ++j)
                    log.info("message {}", j);
            });
        for (auto &thread : threads)
            thread.join();

        EXPECT_EQ(overlaps, 0);
        EXPECT_EQ(calls, NUM_THREADS * MESSAGES_PER_THREAD);
    }

    // Test 2: no call arrives after remove_sink returns, while another thread keeps logging
    {
        constexpr int LINES_AFTER_REMOVE = 200;
        std::atomic<bool> removed = false;
        std::atomic<int> calls = 0;
        std::atomic<int> late_calls = 0;
        logcoe::logger log("lib");
        log.disable_console_output();
        const auto id = log.add_sink([&](logcoe::log_level, std::string_view)
        {
            if (removed) ++late_calls;
            ++calls;
        });

        std::thread writer([&]
        {
            int lines_after_remove = 0;
            while (lines_after_remove < LINES_AFTER_REMOVE)
            {
                if (removed) ++lines_after_remove;
                log.info("message");
                std::this_thread::yield();
            }
        });
        while (calls == 0)
            std::this_thread::yield();
        log.remove_sink(id);
        removed = true;
        writer.join();

        EXPECT_GT(calls, 0);
        EXPECT_EQ(late_calls, 0);
    }
}
