#include <logcoe.hpp>
#include <algorithm>
#include <chrono>
#include <cstddef>
#include <ctime>
#include <exception>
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

using logcoe::color_mode;
using logcoe::log_level;
using logcoe::log_output;

#ifndef LOGCOE_STRIP
namespace
{
    struct globals
    {
        std::mutex m_mutex;
        std::set<std::filesystem::path> m_log_files;
        logcoe::sink_id m_next_sink_id = 1;
    };

    thread_local bool g_is_in_sink = false;

    struct sink_guard
    {
        sink_guard() { g_is_in_sink = true; }
        ~sink_guard() { g_is_in_sink = false; }
        sink_guard(const sink_guard &) = delete;
        sink_guard &operator=(const sink_guard &) = delete;
    };

    // Never destroyed, so the mutex is safe to lock at exit. It doesn't protect a logger destroyed while in use.
    globals &get_globals()
    {
        static auto &instance = *new globals;
        return instance;
    }

    std::unique_lock<std::mutex> lock_unless_in_sink()
    {
        return g_is_in_sink ? std::unique_lock<std::mutex>() : std::unique_lock(get_globals().m_mutex);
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

        constexpr std::string_view get_log_level_color(log_level level)
        {
            switch (level)
            {
                case log_level::debug:
                    return "\x1b[90m";
                case log_level::info:
                    return "\x1b[32m";
                case log_level::warning:
                    return "\x1b[33m";
                case log_level::error:
                    return "\x1b[31m";
                case log_level::none:
                    return "";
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
    void logger::set_console_color(color_mode) { }
    std::expected<void, error_reason> logger::set_file_output(const std::string &) { return {}; }
    void logger::disable_console_output() { }
    void logger::disable_file_output() { }
    std::expected<void, error_reason> logger::set_time_format(const std::string &) { return {}; }

    sink_id logger::add_sink(sink_function) { return 0; }
    void logger::remove_sink(sink_id) { }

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

    bool logger::sink_accepts(log_level level) const { return !m_sinks.empty() && level >= m_sink_level; }

    logger::log_line logger::make_line(log_level level, std::string_view tag, std::string_view message) const
    {
        const std::string timestamp = ::internal::format_time(m_time_format);
        const auto level_name = ::internal::get_log_level_as_string(level);

        log_line line;
        line.m_text = tag.empty() ? std::format("[{}] [{}]: {}", timestamp, level_name, message)
                                  : std::format("[{}] [{}] [{}]: {}", timestamp, level_name, tag, message);
        // Not searched for, the time format may hold the same text
        line.m_field_start = timestamp.size() + 3;
        return line;
    }

    void logger::write_to_console_and_file(const log_line &line, log_level level)
    {
        if (console_accepts(level))
        {
            if (m_color_mode == color_mode::always)
            {
                // Written in one go, so other output can't land inside the color
                std::string colored = line.m_text;
                colored.insert(colored.find(']', line.m_field_start) + 1, "\x1b[0m");
                colored.insert(line.m_field_start, ::internal::get_log_level_color(level));
                *m_console_stream << colored << '\n';
            }
            else
                *m_console_stream << line.m_text << '\n';
            m_console_stream->flush();
        }

        if (file_accepts(level))
        {
            m_file_stream << line.m_text << '\n';
            m_file_stream.flush();
        }
    }

    void logger::call_sinks(const std::string &formatted_message, log_level level)
    {
        const ::sink_guard guard;
        auto report = [this](std::string_view reason)
        {
            write_to_console_and_file(
                make_line(log_level::error, "logcoe", std::format("Sink threw an exception: {}", reason)),
                log_level::error);
        };

        for (const auto &entry : m_sinks)
        {
            try
            {
                entry->m_function(level, formatted_message);
            }
            catch (const std::exception &e)
            {
                report(e.what());
            }
            catch (...)
            {
                report("unknown exception");
            }
        }
    }

    void logger::write_to_outputs(const log_line &line, log_level level)
    {
        write_to_console_and_file(line, level);
        if (sink_accepts(level)) call_sinks(line.m_text, level);
    }

    void logger::log(log_level level, std::string_view message)
    {
        write_to_outputs(make_line(level, m_tag, message), level);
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
            write_to_outputs(
                make_line(log_level::error, "logcoe", std::format("Failed to open log file: {}", filename)),
                log_level::error);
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

    // Doesn't flush the console stream, it may be gone already. A capture that logs from its destructor needs it alive
    logger::~logger()
    {
        if (m_is_moved_from) return;
        std::vector<std::unique_ptr<sink_entry>> old_sinks;
        {
            std::scoped_lock lock(::get_globals().m_mutex);
            m_sinks.swap(old_sinks);
        }
        // A capture's destructor may log or set a file, so the file closes only after the captures are gone
        old_sinks.clear();
        std::scoped_lock lock(::get_globals().m_mutex);
        close_file();
    }

    // The empty time format keeps this noexcept constructor from allocating
    logger::logger(logger &&other) noexcept : m_time_format() { *this = std::move(other); }

    logger &logger::operator=(logger &&other) noexcept
    {
        if (this == &other) return *this;
        std::vector<std::unique_ptr<sink_entry>> old_sinks;
        std::scoped_lock lock(::get_globals().m_mutex);
        close_file();
        m_file_stream = std::move(other.m_file_stream);
        m_file_key = std::move(other.m_file_key);
        // A moved-from path may keep its value, and the source must not release the file
        other.m_file_key.clear();
        m_tag = std::move(other.m_tag);
        m_time_format = std::move(other.m_time_format);
        m_sinks.swap(old_sinks);
        m_sinks.swap(other.m_sinks);
        m_console_stream = other.m_console_stream;
        m_console_level = other.m_console_level;
        m_file_level = other.m_file_level;
        m_sink_level = other.m_sink_level;
        m_color_mode = other.m_color_mode;
        m_is_moved_from = std::exchange(other.m_is_moved_from, true);
        return *this;
    }

    void logger::set_log_level(log_level level)
    {
        if (m_is_moved_from || g_is_in_sink) return;
        std::scoped_lock lock(::get_globals().m_mutex);
        m_console_level = level;
        m_file_level = level;
        m_sink_level = level;
    }

    void logger::set_log_level(log_level level, log_output target)
    {
        if (m_is_moved_from || g_is_in_sink) return;
        std::scoped_lock lock(::get_globals().m_mutex);
        switch (target)
        {
            case log_output::console:
                m_console_level = level;
                break;
            case log_output::file:
                m_file_level = level;
                break;
            case log_output::sink:
                m_sink_level = level;
                break;
        }
    }

    void logger::set_console_output(std::ostream &stream)
    {
        if (m_is_moved_from || g_is_in_sink) return;
        std::scoped_lock lock(::get_globals().m_mutex);
        if (m_console_stream) m_console_stream->flush();
        m_console_stream = &stream;
    }

    void logger::set_console_color(color_mode mode)
    {
        if (m_is_moved_from || g_is_in_sink) return;
        std::scoped_lock lock(::get_globals().m_mutex);
        m_color_mode = mode;
    }

    std::expected<void, error_reason> logger::set_file_output(const std::string &filename)
    {
        if (m_is_moved_from) return {};
        if (g_is_in_sink) return std::unexpected(error_reason::called_from_sink);
        auto &g = ::get_globals();
        std::scoped_lock lock(g.m_mutex);
        const std::string path = filename.empty() ? ::internal::get_default_filename(m_tag, g.m_log_files) : filename;
        auto key = ::internal::make_file_key(path);

        if (key != m_file_key && g.m_log_files.contains(key))
        {
            write_to_outputs(make_line(log_level::error, "logcoe", std::format("Log file already in use: {}", path)),
                             log_level::error);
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
        if (m_is_moved_from || g_is_in_sink) return;
        std::scoped_lock lock(::get_globals().m_mutex);
        if (m_console_stream) m_console_stream->flush();
        m_console_stream = nullptr;
    }

    void logger::disable_file_output()
    {
        if (m_is_moved_from || g_is_in_sink) return;
        std::scoped_lock lock(::get_globals().m_mutex);
        close_file();
    }

    std::expected<void, error_reason> logger::set_time_format(const std::string &format)
    {
        if (m_is_moved_from) return {};
        if (g_is_in_sink) return std::unexpected(error_reason::called_from_sink);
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
            const auto message =
                std::format("Invalid time format provided: \"{}\". Keeping the current format", format);
            write_to_outputs(make_line(log_level::error, "logcoe", message), log_level::error);
            return std::unexpected(error_reason::invalid_time_format);
        }

        m_time_format = format;

        return {};
    }

    sink_id logger::add_sink(sink_function sink)
    {
        if (m_is_moved_from || g_is_in_sink || !sink) return 0;
        auto entry = std::make_unique<sink_entry>();
        entry->m_function = std::move(sink);

        auto &g = ::get_globals();
        std::scoped_lock lock(g.m_mutex);
        const sink_id id = g.m_next_sink_id++;
        entry->m_id = id;
        m_sinks.push_back(std::move(entry));
        return id;
    }

    void logger::remove_sink(sink_id id)
    {
        if (m_is_moved_from || g_is_in_sink) return;
        // Destroyed after the unlock. A capture's destructor may log, which would deadlock under the mutex
        std::unique_ptr<sink_entry> removed;
        std::scoped_lock lock(::get_globals().m_mutex);
        const auto it = std::ranges::find_if(m_sinks, [id](const auto &entry) { return entry->m_id == id; });
        if (it == m_sinks.end()) return;
        removed = std::move(*it);
        m_sinks.erase(it);
    }

    log_level logger::get_log_level() const
    {
        if (m_is_moved_from) return log_level::none;
        const auto lock = ::lock_unless_in_sink();
        const auto lowest = std::min(m_console_level, m_file_level);
        return m_sinks.empty() ? lowest : std::min(lowest, m_sink_level);
    }

    log_level logger::get_log_level(log_output target) const
    {
        if (m_is_moved_from) return log_level::none;
        const auto lock = ::lock_unless_in_sink();
        switch (target)
        {
            case log_output::console:
                return m_console_level;
            case log_output::file:
                return m_file_level;
            case log_output::sink:
                return m_sink_level;
        }
        std::unreachable();
    }

    std::filesystem::path logger::get_file_path() const
    {
        if (m_is_moved_from) return {};
        const auto lock = ::lock_unless_in_sink();
        return m_file_key;
    }

    bool logger::is_enabled(log_level level) const
    {
        if (m_is_moved_from || g_is_in_sink) return false;
        std::scoped_lock lock(::get_globals().m_mutex);
        return level != log_level::none && (console_accepts(level) || file_accepts(level) || sink_accepts(level));
    }

    void logger::debug(std::string_view message)
    {
        if (m_is_moved_from || g_is_in_sink) return;
        std::scoped_lock lock(::get_globals().m_mutex);
        log(log_level::debug, message);
    }

    void logger::info(std::string_view message)
    {
        if (m_is_moved_from || g_is_in_sink) return;
        std::scoped_lock lock(::get_globals().m_mutex);
        log(log_level::info, message);
    }

    void logger::warning(std::string_view message)
    {
        if (m_is_moved_from || g_is_in_sink) return;
        std::scoped_lock lock(::get_globals().m_mutex);
        log(log_level::warning, message);
    }

    void logger::error(std::string_view message)
    {
        if (m_is_moved_from || g_is_in_sink) return;
        std::scoped_lock lock(::get_globals().m_mutex);
        log(log_level::error, message);
    }
#endif

} // namespace logcoe
