#include <logcoe.hpp>
#include <algorithm>
#include <chrono>
#include <cstddef>
#include <ctime>
#include <filesystem>
#include <format>
#include <fstream>
#include <iostream>
#include <memory>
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
    unsigned int g_init_counter = 0;

    struct state
    {
        std::string m_default_source = "";
        std::string m_filename = "logcoe.log";
        std::string m_time_format = "%d/%m/%Y__%H:%M:%S";
        std::ofstream m_file_stream;
        std::ostream *m_console_stream = &std::cout;
        log_level m_console_level = log_level::none;
        log_level m_file_level = log_level::none;
        bool m_use_file = false;
        bool m_use_console = true;
    };

    struct globals
    {
        std::mutex m_mutex;
        state m_default_state;
        std::set<std::filesystem::path> m_log_files;
    };

    // Never destroyed, so a thread still logging at exit never locks a destroyed mutex.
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

        std::string get_current_timestamp(state &s) { return format_time(s.m_time_format); }

        std::string get_default_filename(std::string tag = "")
        {
            for (char &c : tag)
            {
                const bool is_safe =
                    (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') || c == '-' || c == '_';
                if (!is_safe) c = '_';
            }
            if (!tag.empty()) tag += '_';

            return "logcoe_" + tag + format_time("%Y-%m-%d_%H-%M-%S") + ".log";
        }

        std::filesystem::path make_file_key(const std::string &filename)
        {
            std::error_code ec;
            const auto full_path = std::filesystem::absolute(filename, ec);
            auto key = std::filesystem::weakly_canonical(full_path, ec);
            if (ec) return full_path.lexically_normal();

            return key;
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
            return "NONE";
        }

        bool console_accepts(state &s, log_level level)
        {
            return s.m_use_console && s.m_console_stream && level >= s.m_console_level;
        }

        bool file_accepts(state &s, log_level level) { return s.m_use_file && level >= s.m_file_level; }

        void write_to_outputs(state &s, const std::string &formatted_message, log_level level = log_level::info)
        {
            if (console_accepts(s, level))
            {
                *s.m_console_stream << formatted_message << '\n';
                s.m_console_stream->flush();
            }

            if (file_accepts(s, level))
            {
                s.m_file_stream << formatted_message << '\n';
                s.m_file_stream.flush();
            }
        }

        void flush_streams(state &s)
        {
            if (s.m_use_console && s.m_console_stream) s.m_console_stream->flush();
            if (s.m_use_file && s.m_file_stream.is_open()) s.m_file_stream.flush();
        }

        void log(state &s, log_level level, std::string_view message)
        {
            std::string formatted_message;
            if (s.m_default_source.empty())
                formatted_message =
                    std::format("[{}] [{}]: {}", get_current_timestamp(s), get_log_level_as_string(level), message);
            else
                formatted_message = std::format("[{}] [{}] [{}]: {}", get_current_timestamp(s),
                                                get_log_level_as_string(level), s.m_default_source, message);

            write_to_outputs(s, formatted_message, level);
        }

        void initialize(state &s,
                        log_level level,
                        const std::string &default_source,
                        bool enable_console,
                        bool enable_file,
                        const std::string &filename)
        {
            s.m_console_level = level;
            s.m_file_level = level;
            s.m_default_source = default_source;
            s.m_use_console = enable_console;
            if (s.m_use_console && !s.m_console_stream) s.m_console_stream = &std::cout;
            s.m_use_file = enable_file;

            if (filename != s.m_filename) s.m_filename = filename;

            if (s.m_filename.empty() || s.m_filename == "logcoe.log") s.m_filename = get_default_filename();

            if (s.m_use_file)
            {
                if (s.m_file_stream.is_open()) s.m_file_stream.close();

                std::filesystem::path filepath(s.m_filename);
                std::error_code ec;

                if (filepath.has_parent_path() && !std::filesystem::exists(filepath.parent_path(), ec))
                    std::filesystem::create_directories(filepath.parent_path(), ec);

                if (std::filesystem::exists(filepath, ec) && std::filesystem::is_regular_file(filepath, ec))
                    std::filesystem::remove(filepath, ec);

                s.m_file_stream.open(s.m_filename);
                if (!s.m_file_stream.is_open())
                {
                    write_to_outputs(s, std::format("[logcoe] ERROR: Failed to open log file: {}", s.m_filename),
                                     log_level::error);
                    s.m_use_file = false;
                }
            }

            write_to_outputs(s, std::format("[logcoe] Initialized, log level: {}", get_log_level_as_string(level)));
        }

        void shutdown(state &s)
        {
            flush_streams(s);
            if (s.m_file_stream.is_open()) s.m_file_stream.close();

            s.m_console_stream = nullptr;
            s.m_use_console = false;
            s.m_use_file = false;
            s.m_console_level = log_level::none;
            s.m_file_level = log_level::none;
            s.m_filename = "logcoe.log";
        }

        void set_log_level(state &s, log_level level)
        {
            s.m_console_level = level;
            s.m_file_level = level;
        }

        void set_log_level(state &s, log_level level, log_output target)
        {
            if (target == log_output::console)
                s.m_console_level = level;
            else
                s.m_file_level = level;
        }

        void set_console_output(state &s, std::ostream &stream)
        {
            if (s.m_use_console && s.m_console_stream) s.m_console_stream->flush();
            s.m_console_stream = &stream;
            s.m_use_console = true;
        }

        [[nodiscard]] std::expected<void, logcoe::error_reason> set_file_output(state &s, const std::string &filename)
        {
            if (s.m_file_stream.is_open())
            {
                if (s.m_use_file) s.m_file_stream.flush();
                s.m_file_stream.close();
            }

            s.m_filename = filename.empty() ? get_default_filename() : filename;
            s.m_use_file = true;

            s.m_file_stream.open(s.m_filename);
            if (!s.m_file_stream.is_open())
            {
                write_to_outputs(s, std::format("[logcoe] ERROR: Failed to open log file: {}", s.m_filename),
                                 log_level::error);
                s.m_use_file = false;
                return std::unexpected(logcoe::error_reason::file_open_failure);
            }

            return {};
        }

        void disable_console_output(state &s)
        {
            if (s.m_use_console && s.m_console_stream) s.m_console_stream->flush();
            s.m_console_stream = nullptr;
            s.m_use_console = false;
        }

        void disable_file_output(state &s)
        {
            if (s.m_file_stream.is_open())
            {
                if (s.m_use_file) s.m_file_stream.flush();
                s.m_file_stream.close();
            }

            s.m_filename = "logcoe.log";
            s.m_use_file = false;
        }

        [[nodiscard]] std::expected<void, logcoe::error_reason> set_time_format(state &s, const std::string &format_)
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
            std::size_t result = std::strftime(buffer, sizeof(buffer), format_.c_str(), &tm_now);
            if (result == 0)
            {
                write_to_outputs(
                    s,
                    std::format("[logcoe] ERROR: Invalid time format provided: \"{}\". Keeping the current format",
                                format_),
                    log_level::error);
                return std::unexpected(logcoe::error_reason::invalid_time_format);
            }

            s.m_time_format = format_;

            return {};
        }

        log_level get_log_level(state &s) { return std::min(s.m_console_level, s.m_file_level); }

        log_level get_log_level(state &s, log_output target)
        {
            return target == log_output::console ? s.m_console_level : s.m_file_level;
        }

        bool is_enabled(state &s, log_level level)
        {
            return level != log_level::none && (console_accepts(s, level) || file_accepts(s, level));
        }

    } // namespace internal
} // namespace
#endif

namespace logcoe
{
#ifdef LOGCOE_STRIP
    void initialize(log_level, const std::string &, bool, bool, const std::string &) { }

    void shutdown() { }

    void set_log_level(log_level) { }
    void set_log_level(log_level, log_output) { }
    void set_console_output(std::ostream &) { }
    std::expected<void, error_reason> set_file_output(const std::string &) { return {}; }
    void disable_console_output() { }
    void disable_file_output() { }
    std::expected<void, error_reason> set_time_format(const std::string &) { return {}; }

    bool is_initialized() { return false; }
    log_level get_log_level() { return log_level::none; }
    log_level get_log_level(log_output) { return log_level::none; }
    bool is_enabled(log_level) { return false; }

    void debug(std::string_view) { }
    void info(std::string_view) { }
    void warning(std::string_view) { }
    void error(std::string_view) { }

    struct logger::impl
    {
    };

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
    bool logger::is_enabled(log_level) const { return false; }

    void logger::debug(std::string_view) { }
    void logger::info(std::string_view) { }
    void logger::warning(std::string_view) { }
    void logger::error(std::string_view) { }
#else
    namespace
    {
        void log_default(log_level level, std::string_view message)
        {
            auto &g = ::get_globals();
            std::scoped_lock lock(g.m_mutex);
            if (g_init_counter == 0) return;

            ::internal::log(g.m_default_state, level, message);
        }
    } // namespace

    void initialize(log_level level,
                    const std::string &default_source,
                    bool enable_console,
                    bool enable_file,
                    const std::string &filename)
    {
        auto &g = ::get_globals();
        std::scoped_lock lock(g.m_mutex);
        if (g_init_counter++ > 0)
            return ::internal::write_to_outputs(g.m_default_state,
                                                "[logcoe] Already initialized, ignoring new configurations");

        ::internal::initialize(g.m_default_state, level, default_source, enable_console, enable_file, filename);
    }

    void shutdown()
    {
        auto &g = ::get_globals();
        std::scoped_lock lock(g.m_mutex);
        if (g_init_counter == 0) return;
        if (--g_init_counter > 0) return;

        ::internal::shutdown(g.m_default_state);
    }

    void set_log_level(log_level level)
    {
        auto &g = ::get_globals();
        std::scoped_lock lock(g.m_mutex);
        if (g_init_counter == 0) return;

        ::internal::set_log_level(g.m_default_state, level);
    }

    void set_log_level(log_level level, log_output target)
    {
        auto &g = ::get_globals();
        std::scoped_lock lock(g.m_mutex);
        if (g_init_counter == 0) return;

        ::internal::set_log_level(g.m_default_state, level, target);
    }

    void set_console_output(std::ostream &stream)
    {
        auto &g = ::get_globals();
        std::scoped_lock lock(g.m_mutex);
        if (g_init_counter == 0) return;

        ::internal::set_console_output(g.m_default_state, stream);
    }

    std::expected<void, error_reason> set_file_output(const std::string &filename)
    {
        auto &g = ::get_globals();
        std::scoped_lock lock(g.m_mutex);
        if (g_init_counter == 0) return std::unexpected(error_reason::not_initialized);

        return ::internal::set_file_output(g.m_default_state, filename);
    }

    void disable_console_output()
    {
        auto &g = ::get_globals();
        std::scoped_lock lock(g.m_mutex);
        if (g_init_counter == 0) return;

        ::internal::disable_console_output(g.m_default_state);
    }

    void disable_file_output()
    {
        auto &g = ::get_globals();
        std::scoped_lock lock(g.m_mutex);
        if (g_init_counter == 0) return;

        ::internal::disable_file_output(g.m_default_state);
    }

    std::expected<void, error_reason> set_time_format(const std::string &format)
    {
        auto &g = ::get_globals();
        std::scoped_lock lock(g.m_mutex);
        if (g_init_counter == 0) return std::unexpected(error_reason::not_initialized);

        return ::internal::set_time_format(g.m_default_state, format);
    }

    bool is_initialized()
    {
        std::scoped_lock lock(::get_globals().m_mutex);

        return g_init_counter > 0;
    }

    log_level get_log_level()
    {
        auto &g = ::get_globals();
        std::scoped_lock lock(g.m_mutex);

        return ::internal::get_log_level(g.m_default_state);
    }

    log_level get_log_level(log_output target)
    {
        auto &g = ::get_globals();
        std::scoped_lock lock(g.m_mutex);

        return ::internal::get_log_level(g.m_default_state, target);
    }

    bool is_enabled(log_level level)
    {
        auto &g = ::get_globals();
        std::scoped_lock lock(g.m_mutex);

        return g_init_counter > 0 && ::internal::is_enabled(g.m_default_state, level);
    }

    void debug(std::string_view message) { log_default(log_level::debug, message); }
    void info(std::string_view message) { log_default(log_level::info, message); }
    void warning(std::string_view message) { log_default(log_level::warning, message); }
    void error(std::string_view message) { log_default(log_level::error, message); }

    struct logger::impl
    {
        ::state m_state;
        std::filesystem::path m_file_key;

        ~impl() { release_file(); }

        void release_file()
        {
            ::get_globals().m_log_files.erase(m_file_key);
            m_file_key.clear();
        }
    };

    logger::logger(std::string tag) : m_impl(std::make_unique<impl>())
    {
        std::scoped_lock lock(::get_globals().m_mutex);
        m_impl->m_state.m_default_source = std::move(tag);
        m_impl->m_state.m_console_level = log_level::debug;
        m_impl->m_state.m_file_level = log_level::debug;
    }

    // Only closes the file, the console stream may be gone already
    logger::~logger()
    {
        if (!m_impl) return;
        std::scoped_lock lock(::get_globals().m_mutex);
        m_impl.reset();
    }

    logger::logger(logger &&other) noexcept : m_impl(std::move(other.m_impl)) { }

    logger &logger::operator=(logger &&other) noexcept
    {
        if (this == &other) return *this;
        std::scoped_lock lock(::get_globals().m_mutex);
        m_impl = std::move(other.m_impl);
        return *this;
    }

    void logger::set_log_level(log_level level)
    {
        if (!m_impl) return;
        std::scoped_lock lock(::get_globals().m_mutex);
        ::internal::set_log_level(m_impl->m_state, level);
    }

    void logger::set_log_level(log_level level, log_output target)
    {
        if (!m_impl) return;
        std::scoped_lock lock(::get_globals().m_mutex);
        ::internal::set_log_level(m_impl->m_state, level, target);
    }

    void logger::set_console_output(std::ostream &stream)
    {
        if (!m_impl) return;
        std::scoped_lock lock(::get_globals().m_mutex);
        ::internal::set_console_output(m_impl->m_state, stream);
    }

    std::expected<void, error_reason> logger::set_file_output(const std::string &filename)
    {
        if (!m_impl) return {};
        auto &g = ::get_globals();
        std::scoped_lock lock(g.m_mutex);
        auto &s = m_impl->m_state;
        const std::string path = filename.empty() ? ::internal::get_default_filename(s.m_default_source) : filename;
        auto key = ::internal::make_file_key(path);

        if (key != m_impl->m_file_key && g.m_log_files.contains(key))
        {
            ::internal::write_to_outputs(s, std::format("[logcoe] ERROR: Log file already in use: {}", path),
                                         log_level::error);
            return std::unexpected(error_reason::file_in_use);
        }

        const auto result = ::internal::set_file_output(s, path);
        m_impl->release_file();
        if (result)
        {
            // The file exists now, so a symlink that had no target resolves to it
            key = ::internal::make_file_key(path);
            g.m_log_files.insert(key);
            m_impl->m_file_key = std::move(key);
        }
        return result;
    }

    void logger::disable_console_output()
    {
        if (!m_impl) return;
        std::scoped_lock lock(::get_globals().m_mutex);
        ::internal::disable_console_output(m_impl->m_state);
    }

    void logger::disable_file_output()
    {
        if (!m_impl) return;
        std::scoped_lock lock(::get_globals().m_mutex);
        ::internal::disable_file_output(m_impl->m_state);
        m_impl->release_file();
    }

    std::expected<void, error_reason> logger::set_time_format(const std::string &format)
    {
        if (!m_impl) return {};
        std::scoped_lock lock(::get_globals().m_mutex);
        return ::internal::set_time_format(m_impl->m_state, format);
    }

    log_level logger::get_log_level() const
    {
        if (!m_impl) return log_level::none;
        std::scoped_lock lock(::get_globals().m_mutex);
        return ::internal::get_log_level(m_impl->m_state);
    }

    log_level logger::get_log_level(log_output target) const
    {
        if (!m_impl) return log_level::none;
        std::scoped_lock lock(::get_globals().m_mutex);
        return ::internal::get_log_level(m_impl->m_state, target);
    }

    bool logger::is_enabled(log_level level) const
    {
        if (!m_impl) return false;
        std::scoped_lock lock(::get_globals().m_mutex);
        return ::internal::is_enabled(m_impl->m_state, level);
    }

    void logger::debug(std::string_view message)
    {
        if (!m_impl) return;
        std::scoped_lock lock(::get_globals().m_mutex);
        ::internal::log(m_impl->m_state, log_level::debug, message);
    }

    void logger::info(std::string_view message)
    {
        if (!m_impl) return;
        std::scoped_lock lock(::get_globals().m_mutex);
        ::internal::log(m_impl->m_state, log_level::info, message);
    }

    void logger::warning(std::string_view message)
    {
        if (!m_impl) return;
        std::scoped_lock lock(::get_globals().m_mutex);
        ::internal::log(m_impl->m_state, log_level::warning, message);
    }

    void logger::error(std::string_view message)
    {
        if (!m_impl) return;
        std::scoped_lock lock(::get_globals().m_mutex);
        ::internal::log(m_impl->m_state, log_level::error, message);
    }
#endif

} // namespace logcoe
