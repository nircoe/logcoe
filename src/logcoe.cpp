#include <logcoe.hpp>
#include <algorithm>
#include <chrono>
#include <cstddef>
#include <ctime>
#include <filesystem>
#include <format>
#include <fstream>
#include <iostream>
#include <mutex>
#include <set>
#include <string>
#include <string_view>
#include <system_error>
#include <utility>

using logcoe::log_level;
using logcoe::log_output;

#ifndef LOGCOE_STRIP
namespace
{
    struct globals
    {
        std::mutex m_mutex;
        std::set<std::filesystem::path> m_log_files;
    };

    // Never destroyed, so the mutex is safe to lock at exit. It doesn't protect a logger destroyed while in use.
    globals &get_globals()
    {
        static auto &instance = *new globals;
        return instance;
    }

    namespace internal
    {

        std::string format_time(const std::string &format)
        {
            auto now = std::chrono::system_clock::now();
            std::time_t time_t_now = std::chrono::system_clock::to_time_t(now);

            std::tm tm_now;
    #ifdef _WIN32
            localtime_s(&tm_now, &time_t_now);
    #else
            localtime_r(&time_t_now, &tm_now);
    #endif

            char buffer[256];
            std::strftime(buffer, sizeof(buffer), format.c_str(), &tm_now);

            return std::string(buffer);
        }

        std::filesystem::path make_file_key(const std::string &filename)
        {
            std::error_code ec;
            const auto full_path = std::filesystem::absolute(filename, ec);
            auto key = std::filesystem::weakly_canonical(full_path, ec);
            if (ec) return full_path.lexically_normal();

            return key;
        }

        std::string get_default_filename(std::string tag, const std::set<std::filesystem::path> &used_keys)
        {
            for (char &c : tag)
            {
                const bool is_safe =
                    (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') || c == '-' || c == '_';
                if (!is_safe) c = '_';
            }
            if (!tag.empty()) tag += '_';

            const std::string stem = "logcoe_" + tag + format_time("%Y-%m-%d_%H-%M-%S");
            std::string filename = stem + ".log";
            std::error_code ec;
            for (int i = 2; used_keys.contains(make_file_key(filename)) || std::filesystem::exists(filename, ec); ++i)
                filename = std::format("{}_{}.log", stem, i);

            return filename;
        }

        constexpr std::string_view get_log_level_as_string(log_level level)
        {
            switch (level)
            {
                case log_level::debug:
                    return "DEBUG";
                case log_level::info:
                    return "INFO";
                case log_level::warning:
                    return "WARNING";
                case log_level::error:
                    return "ERROR";
                case log_level::none:
                    return "NONE";
            }
            std::unreachable();
        }

    } // namespace internal
} // namespace
#endif

namespace logcoe
{
#ifdef LOGCOE_STRIP
    logger::logger(std::string) { }
    logger::~logger() = default;
    logger::logger(logger &&) noexcept = default;
    logger &logger::operator=(logger &&) noexcept = default;

    void logger::set_log_level(log_level) { }
    void logger::set_log_level(log_level, log_output) { }
    void logger::set_console_output(std::ostream &) { }
    std::expected<void, error_reason> logger::set_file_output(const std::string &) { return {}; }
    void logger::disable_console_output() { }
    void logger::disable_file_output() { }
    std::expected<void, error_reason> logger::set_time_format(const std::string &) { return {}; }

    log_level logger::get_log_level() const { return log_level::none; }
    log_level logger::get_log_level(log_output) const { return log_level::none; }
    std::filesystem::path logger::get_file_path() const { return {}; }
    bool logger::is_enabled(log_level) const { return false; }

    void logger::debug(std::string_view) { }
    void logger::info(std::string_view) { }
    void logger::warning(std::string_view) { }
    void logger::error(std::string_view) { }
#else
    bool logger::console_accepts(log_level level) const { return m_console_stream && level >= m_console_level; }

    bool logger::file_accepts(log_level level) const { return m_file_stream.is_open() && level >= m_file_level; }

    void logger::write_to_outputs(const std::string &formatted_message, log_level level)
    {
        if (console_accepts(level))
        {
            *m_console_stream << formatted_message << '\n';
            m_console_stream->flush();
        }

        if (file_accepts(level))
        {
            m_file_stream << formatted_message << '\n';
            m_file_stream.flush();
        }
    }

    void logger::log(log_level level, std::string_view message)
    {
        const std::string timestamp = ::internal::format_time(m_time_format);
        std::string formatted_message;
        if (m_tag.empty())
            formatted_message =
                std::format("[{}] [{}]: {}", timestamp, ::internal::get_log_level_as_string(level), message);
        else
            formatted_message = std::format("[{}] [{}] [{}]: {}", timestamp, ::internal::get_log_level_as_string(level),
                                            m_tag, message);

        write_to_outputs(formatted_message, level);
    }

    std::expected<void, error_reason> logger::open_file(const std::string &filename)
    {
        if (m_file_stream.is_open()) m_file_stream.close();

        // A failure here shows up as a failed open
        std::error_code ec;
        std::filesystem::create_directories(std::filesystem::path(filename).parent_path(), ec);

        m_file_stream.open(filename);
        if (!m_file_stream.is_open())
        {
            write_to_outputs(std::format("[logcoe] ERROR: Failed to open log file: {}", filename), log_level::error);
            return std::unexpected(error_reason::file_open_failure);
        }

        return {};
    }

    void logger::close_file()
    {
        if (m_file_stream.is_open()) m_file_stream.close();
        ::get_globals().m_log_files.erase(m_file_key);
        m_file_key.clear();
    }

    logger::logger(std::string tag) : m_tag(std::move(tag)), m_console_stream(&std::cout) { }

    // Only closes the file, the console stream may be gone already
    logger::~logger()
    {
        if (m_is_moved_from) return;
        std::scoped_lock lock(::get_globals().m_mutex);
        close_file();
    }

    // The empty time format keeps this noexcept constructor from allocating
    logger::logger(logger &&other) noexcept : m_time_format() { *this = std::move(other); }

    logger &logger::operator=(logger &&other) noexcept
    {
        if (this == &other) return *this;
        std::scoped_lock lock(::get_globals().m_mutex);
        close_file();
        m_file_stream = std::move(other.m_file_stream);
        m_file_key = std::move(other.m_file_key);
        // A moved-from path may keep its value, and the source must not release the file
        other.m_file_key.clear();
        m_tag = std::move(other.m_tag);
        m_time_format = std::move(other.m_time_format);
        m_console_stream = other.m_console_stream;
        m_console_level = other.m_console_level;
        m_file_level = other.m_file_level;
        m_is_moved_from = std::exchange(other.m_is_moved_from, true);
        return *this;
    }

    void logger::set_log_level(log_level level)
    {
        if (m_is_moved_from) return;
        std::scoped_lock lock(::get_globals().m_mutex);
        m_console_level = level;
        m_file_level = level;
    }

    void logger::set_log_level(log_level level, log_output target)
    {
        if (m_is_moved_from) return;
        std::scoped_lock lock(::get_globals().m_mutex);
        if (target == log_output::console)
            m_console_level = level;
        else
            m_file_level = level;
    }

    void logger::set_console_output(std::ostream &stream)
    {
        if (m_is_moved_from) return;
        std::scoped_lock lock(::get_globals().m_mutex);
        if (m_console_stream) m_console_stream->flush();
        m_console_stream = &stream;
    }

    std::expected<void, error_reason> logger::set_file_output(const std::string &filename)
    {
        if (m_is_moved_from) return {};
        auto &g = ::get_globals();
        std::scoped_lock lock(g.m_mutex);
        const std::string path = filename.empty() ? ::internal::get_default_filename(m_tag, g.m_log_files) : filename;
        auto key = ::internal::make_file_key(path);

        if (key != m_file_key && g.m_log_files.contains(key))
        {
            write_to_outputs(std::format("[logcoe] ERROR: Log file already in use: {}", path), log_level::error);
            return std::unexpected(error_reason::file_in_use);
        }

        close_file();
        const auto result = open_file(path);
        if (result)
        {
            // The file exists now, so a symlink that had no target resolves to it
            key = ::internal::make_file_key(path);
            g.m_log_files.insert(key);
            m_file_key = std::move(key);
        }
        return result;
    }

    void logger::disable_console_output()
    {
        if (m_is_moved_from) return;
        std::scoped_lock lock(::get_globals().m_mutex);
        if (m_console_stream) m_console_stream->flush();
        m_console_stream = nullptr;
    }

    void logger::disable_file_output()
    {
        if (m_is_moved_from) return;
        std::scoped_lock lock(::get_globals().m_mutex);
        close_file();
    }

    std::expected<void, error_reason> logger::set_time_format(const std::string &format)
    {
        if (m_is_moved_from) return {};
        std::scoped_lock lock(::get_globals().m_mutex);

        auto now = std::chrono::system_clock::now();
        std::time_t time_t_now = std::chrono::system_clock::to_time_t(now);
        std::tm tm_now;
    #ifdef _WIN32
        localtime_s(&tm_now, &time_t_now);
    #else
        localtime_r(&time_t_now, &tm_now);
    #endif

        char buffer[256];
        std::size_t result = std::strftime(buffer, sizeof(buffer), format.c_str(), &tm_now);
        if (result == 0)
        {
            write_to_outputs(
                std::format("[logcoe] ERROR: Invalid time format provided: \"{}\". Keeping the current format", format),
                log_level::error);
            return std::unexpected(error_reason::invalid_time_format);
        }

        m_time_format = format;

        return {};
    }

    log_level logger::get_log_level() const
    {
        if (m_is_moved_from) return log_level::none;
        std::scoped_lock lock(::get_globals().m_mutex);
        return std::min(m_console_level, m_file_level);
    }

    log_level logger::get_log_level(log_output target) const
    {
        if (m_is_moved_from) return log_level::none;
        std::scoped_lock lock(::get_globals().m_mutex);
        return target == log_output::console ? m_console_level : m_file_level;
    }

    std::filesystem::path logger::get_file_path() const
    {
        if (m_is_moved_from) return {};
        std::scoped_lock lock(::get_globals().m_mutex);
        return m_file_key;
    }

    bool logger::is_enabled(log_level level) const
    {
        if (m_is_moved_from) return false;
        std::scoped_lock lock(::get_globals().m_mutex);
        return level != log_level::none && (console_accepts(level) || file_accepts(level));
    }

    void logger::debug(std::string_view message)
    {
        if (m_is_moved_from) return;
        std::scoped_lock lock(::get_globals().m_mutex);
        log(log_level::debug, message);
    }

    void logger::info(std::string_view message)
    {
        if (m_is_moved_from) return;
        std::scoped_lock lock(::get_globals().m_mutex);
        log(log_level::info, message);
    }

    void logger::warning(std::string_view message)
    {
        if (m_is_moved_from) return;
        std::scoped_lock lock(::get_globals().m_mutex);
        log(log_level::warning, message);
    }

    void logger::error(std::string_view message)
    {
        if (m_is_moved_from) return;
        std::scoped_lock lock(::get_globals().m_mutex);
        log(log_level::error, message);
    }
#endif

} // namespace logcoe
