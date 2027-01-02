#include <logcoe.hpp>
#include "test_seams.hpp"
#ifdef _WIN32
    #ifndef NOMINMAX
        #define NOMINMAX
    #endif
    #ifndef WIN32_LEAN_AND_MEAN
        #define WIN32_LEAN_AND_MEAN
    #endif
    #include <io.h>
    #include <windows.h>
#else
    #include <unistd.h>
#endif
#include <algorithm>
#include <array>
#include <atomic>
#include <chrono>
#include <cstddef>
#include <cstdio>
#include <cstdlib>
#include <ctime>
#include <exception>
#include <filesystem>
#include <format>
#include <fstream>
#include <ios>
#include <iostream>
#include <iterator>
#include <mutex>
#include <optional>
#include <ostream>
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
    #ifdef LOGCOE_BUILD_TESTS
    bool g_is_terminal_forced = false;
    std::optional<std::time_t> g_forced_time;
    #endif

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

        constexpr const char *DEFAULT_TIME_FORMAT = "%d/%m/%Y__%H:%M:%S";

        std::time_t read_clock()
        {
    #ifdef LOGCOE_BUILD_TESTS
            if (g_forced_time) return *g_forced_time;
    #endif
            return std::chrono::system_clock::to_time_t(std::chrono::system_clock::now());
        }

        // Empty when the result doesn't fit or the format writes nothing
        std::string try_format_time(const char *format, std::time_t time)
        {
            std::tm tm_now;
    #ifdef _WIN32
            localtime_s(&tm_now, &time);
    #else
            localtime_r(&time, &tm_now);
    #endif

            char buffer[256];
            // The buffer is not terminated when this returns 0
            const std::size_t length = std::strftime(buffer, sizeof(buffer), format, &tm_now);

            return std::string(buffer, length);
        }

        std::string format_time(const std::string &format, std::time_t time)
        {
            std::string result = try_format_time(format.c_str(), time);
            return result.empty() ? try_format_time(DEFAULT_TIME_FORMAT, time) : result;
        }

        // Length of the color code at the start of the text, 0 when there is none
        std::size_t get_color_code_length(std::string_view text)
        {
            if (!text.starts_with("\x1b[")) return 0;
            const auto end = text.find_first_not_of("0123456789;:", 2);
            if (end == std::string_view::npos || text[end] != 'm') return 0;
            return end + 1;
        }

        // Length in bytes of the control character at the start of the text, 0 when there is none
        std::size_t get_control_length(std::string_view text)
        {
            const auto first = static_cast<unsigned char>(text[0]);
            if (first < 0x20 || first == 0x7f) return 1;
            // U+0080 to U+009F in UTF-8
            if (first != 0xc2 || text.size() < 2) return 0;
            const auto second = static_cast<unsigned char>(text[1]);
            return second >= 0x80 && second <= 0x9f ? 2 : 0;
        }

        // strftime is undefined for anything else, and MSVC can close the app
        bool is_valid_time_format(std::string_view format)
        {
            for (std::size_t i = 0; i < format.size();)
            {
                if (format[i] == '%')
                {
                    // No %n, it writes a new line
                    std::string_view allowed = "aAbBcCdDeFgGhHIjmMprRStTuUVwWxXyYzZ%";
                    ++i;
                    if (i < format.size() && (format[i] == 'E' || format[i] == 'O'))
                        allowed = format[i++] == 'E' ? "cCxXyY" : "deHImMSuUVwWy";
                    if (i >= format.size() || !allowed.contains(format[i])) return false;
                    ++i;
                }
                else if (const auto length = get_color_code_length(format.substr(i)); length > 0)
                    i += length;
                else if (format[i] != '\t' && get_control_length(format.substr(i)) > 0)
                    return false;
                else
                    ++i;
            }
            return true;
        }

        enum class newline_mode
        {
            indent,
            escape
        };

        // Writes control characters as text. Tabs and color codes stay, new lines depend on the mode
        std::string escape(std::string_view text, newline_mode mode)
        {
            std::string result;
            result.reserve(text.size());
            for (std::size_t i = 0; i < text.size();)
            {
                const auto rest = text.substr(i);
                if (const auto length = get_color_code_length(rest); length > 0)
                {
                    result += rest.substr(0, length);
                    i += length;
                    continue;
                }

                const auto length = get_control_length(rest);
                if (rest.starts_with("\r\n"))
                {
                    // The new line is handled on the next turn
                }
                else if (rest[0] == '\n')
                    result += mode == newline_mode::indent ? "\n    " : "\\n";
                else if (rest[0] == '\r')
                    result += "\\r";
                else if (length == 0 || rest[0] == '\t')
                    result += rest[0];
                else
                    std::format_to(std::back_inserter(result), "\\x{:02x}",
                                   static_cast<unsigned char>(rest[length - 1]));
                i += length == 2 ? 2 : 1;
            }
            return result;
        }

        // False when the write failed. The stream is cleared, so the next write tries again
        bool write_and_flush(std::ostream &stream, std::string_view line)
        {
            try
            {
                stream << line << '\n';
                stream.flush();
                if (stream.good()) return true;
                stream.clear();
            }
            catch (...)
            {
                // Empty means pthread_cancel is unwinding, the process aborts when that isn't thrown again
                if (!std::current_exception()) throw;
                // The app can turn on stream exceptions
                stream.clear();
            }
            return false;
        }

        // A stream that is already failed was left that way by the app
        void flush_console(std::ostream *stream)
        {
            if (!stream || !stream->good()) return;
            try
            {
                stream->flush();
            }
            catch (...)
            {
                if (!std::current_exception()) throw;
                // The app can turn on stream exceptions, the stream keeps its failed state
            }
        }

        std::filesystem::path make_file_key(const std::string &filename)
        {
            std::error_code ec;
            const auto full_path = std::filesystem::absolute(filename, ec);
            // libc++ returns an empty path here, and every file would get the same key
            if (ec) return std::filesystem::path(filename).lexically_normal();
            auto key = std::filesystem::weakly_canonical(full_path, ec);
            if (ec) return full_path.lexically_normal();

            return key;
        }

        bool is_usable_name(const std::string &filename)
        {
            if (filename.contains('\0')) return false;
    #ifdef _WIN32
            try
            {
                [[maybe_unused]] const std::filesystem::path path(filename);
            }
            catch (const std::exception &)
            {
                return false;
            }
    #endif
            return true;
        }

        bool create_exclusively(const std::string &filename, std::ofstream &stream)
        {
    #ifdef __cpp_lib_ios_noreplace
            stream.open(filename, std::ios::out | std::ios::noreplace);
            return stream.is_open();
    #else
        #ifndef _MSC_VER
            std::FILE *file = std::fopen(filename.c_str(), "wx");
            if (!file) return false;
            std::fclose(file);
        #endif
            stream.open(filename);
            return true;
    #endif
        }

        std::string create_default_file(std::string tag,
                                        const std::set<std::filesystem::path> &used_keys,
                                        std::ofstream &stream)
        {
            for (char &c : tag)
            {
                const bool is_safe =
                    (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') || c == '-' || c == '_';
                if (!is_safe) c = '_';
            }
            if (!tag.empty()) tag += '_';

            const std::string stem = "logcoe_" + tag + format_time("%Y-%m-%d_%H-%M-%S", read_clock());
            std::string filename = stem + ".log";
            std::error_code ec;
            // exists() follows links, so it misses a symlink with no target
            auto is_taken = [&] { return std::filesystem::exists(std::filesystem::symlink_status(filename, ec)); };
            for (int i = 2;; ++i)
            {
                if (!used_keys.contains(make_file_key(filename)) && !is_taken())
                {
                    // A name that is still free failed for another reason, the next one would fail too
                    if (create_exclusively(filename, stream) || !is_taken()) return filename;
                }
                filename = std::format("{}_{}.log", stem, i);
            }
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

        // Indexed by log_level
        constexpr std::array<std::string_view, 5> LOG_LEVEL_COLORS = {"\x1b[90m", "\x1b[32m", "\x1b[33m", "\x1b[31m",
                                                                      ""};

        // nullptr for any other stream
        std::FILE *get_standard_file(const std::ostream &stream)
        {
            if (&stream == &std::cout) return stdout;
            if (&stream == &std::cerr || &stream == &std::clog) return stderr;
            return nullptr;
        }

        std::string get_env(const char *name)
        {
    #ifdef _MSC_VER
            char *value = nullptr;
            std::size_t size = 0;
            if (_dupenv_s(&value, &size, name) != 0 || !value) return {};
            std::string result = value;
            std::free(value);
            return result;
    #else
            const char *value = std::getenv(name);
            return value ? value : "";
    #endif
        }

    #ifdef _WIN32
        // False when the file is not a console, or the console can't show color codes.
        // The mode is not restored, other loggers and the app may still write colors to the same console
        bool enable_virtual_terminal(std::FILE *file)
        {
            // Negative when stdout or stderr is closed, _get_osfhandle doesn't accept that
            const int descriptor = _fileno(file);
            if (descriptor < 0) return false;
            const auto handle = reinterpret_cast<HANDLE>(_get_osfhandle(descriptor));
            DWORD mode = 0;
            if (!GetConsoleMode(handle, &mode)) return false;
            return (mode & ENABLE_VIRTUAL_TERMINAL_PROCESSING) ||
                   SetConsoleMode(handle, mode | ENABLE_VIRTUAL_TERMINAL_PROCESSING);
        }
    #endif

        bool is_color_terminal(std::FILE *file)
        {
            if (!file || !get_env("NO_COLOR").empty() || get_env("TERM") == "dumb") return false;
    #ifdef __EMSCRIPTEN__
            // isatty() can be true here while the output goes to the web console, which may show the codes as text
            return false;
    #else
        #ifdef LOGCOE_BUILD_TESTS
            if (g_is_terminal_forced) return true;
        #endif
        #ifdef _WIN32
            return enable_virtual_terminal(file);
        #else
            return isatty(fileno(file));
        #endif
    #endif
        }

    } // namespace internal
} // namespace
#endif

namespace logcoe
{
#if defined(LOGCOE_BUILD_TESTS) && !defined(LOGCOE_STRIP)
    namespace internal
    {
        void force_terminal(bool is_forced) { g_is_terminal_forced = is_forced; }
        void force_time(std::optional<std::time_t> time) { g_forced_time = time; }
    } // namespace internal

#endif
#ifdef LOGCOE_STRIP
    logger::logger(std::string) { }
    logger::~logger() = default;
    logger::logger(logger &&) noexcept { }
    logger &logger::operator=(logger &&) noexcept { return *this; }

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
    void logger::log_format(log_level, std::string_view, std::format_args) { }
#else
    bool logger::console_accepts(log_level level) const { return m_console_stream && level >= m_console_level; }

    bool logger::file_accepts(log_level level) const { return m_file_stream.is_open() && level >= m_file_level; }

    bool logger::sink_accepts(log_level level) const { return !m_sinks.empty() && level >= m_sink_level; }

    logger::log_line logger::make_line(log_level level,
                                       std::time_t time,
                                       std::string_view tag,
                                       std::string_view message)
    {
        if (m_cached_time.empty() || time != m_cached_second)
        {
            m_cached_time = ::internal::format_time(m_time_format, time);
            m_cached_second = time;
        }
        const auto level_name = ::internal::get_log_level_as_string(level);
        if (message.ends_with('\n')) message.remove_suffix(message.ends_with("\r\n") ? 2 : 1);
        const std::string safe_message = ::internal::escape(message, ::internal::newline_mode::indent);

        log_line line;
        line.m_text = tag.empty()
                          ? std::format("[{}] [{}]: {}", m_cached_time, level_name, safe_message)
                          : std::format("[{}] [{}] [{}]: {}", m_cached_time, level_name,
                                        ::internal::escape(tag, ::internal::newline_mode::escape), safe_message);
        // Every escape byte left belongs to a color code
        if (line.m_text.contains('\x1b')) line.m_text += "\x1b[0m";
        // Not searched for, the time format may hold the same text
        line.m_field_start = m_cached_time.size() + 3;
        return line;
    }

    void logger::write_to_console_and_file(const log_line &line, log_level level, std::optional<log_output> skipped)
    {
        // A console stream that is already failed was left that way by the app
        if (skipped != log_output::console && console_accepts(level) && m_console_stream->good())
        {
            if (m_is_color_enabled)
            {
                // Written in one go, so other output can't land inside the color
                std::string colored = line.m_text;
                colored.insert(colored.find(']', line.m_field_start) + 1, "\x1b[0m");
                colored.insert(line.m_field_start, ::internal::LOG_LEVEL_COLORS[std::to_underlying(level)]);
                m_console_health.record(::internal::write_and_flush(*m_console_stream, colored));
            }
            else
                m_console_health.record(::internal::write_and_flush(*m_console_stream, line.m_text));
        }

        if (skipped != log_output::file && file_accepts(level))
            m_file_health.record(::internal::write_and_flush(m_file_stream, line.m_text));
    }

    void logger::call_sinks(const std::string &formatted_message, log_level level)
    {
        const ::sink_guard guard;
        auto report = [this](std::string_view reason)
        {
            write_to_console_and_file(make_line(log_level::error, ::internal::read_clock(), "logcoe",
                                                std::format("Sink threw an exception: {}", reason)),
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
                if (!std::current_exception()) throw;
                report("unknown exception");
            }
        }
    }

    void logger::write_to_outputs(const log_line &line, log_level level)
    {
        write_to_console_and_file(line, level);
        if (sink_accepts(level)) call_sinks(line.m_text, level);
        report_write_failures();
    }

    // Runs after the sinks returned. From inside their loop it would run them again and drop the in-sink flag early
    void logger::report_write_failures()
    {
        const bool has_console_failed = std::exchange(m_console_health.m_has_report, false);
        const bool has_file_failed = std::exchange(m_file_health.m_has_report, false);

        auto report = [this](std::string_view message, log_output failed)
        {
            const log_line line = make_line(log_level::error, ::internal::read_clock(), "logcoe", message);
            write_to_console_and_file(line, log_level::error, failed);
            if (sink_accepts(log_level::error)) call_sinks(line.m_text, log_level::error);
        };
        if (has_console_failed) report("Failed to write to the console", log_output::console);
        if (has_file_failed) report("Failed to write to the log file", log_output::file);
    }

    void logger::log(log_level level, std::string_view message)
    {
        if (!is_enabled(level)) return;
        std::scoped_lock lock(::get_globals().m_mutex);
        write_to_outputs(make_line(level, ::internal::read_clock(), m_tag, message), level);
    }

    void logger::log_format(log_level level, std::string_view fmt, std::format_args args)
    {
        if (!is_enabled(level)) return;

        // Formatted without the lock, a formatter may log
        std::string message;
        bool has_failed = true;
        try
        {
            message = std::vformat(fmt, args);
            has_failed = false;
        }
        catch (const std::exception &e)
        {
            message = std::format("Failed to format message: {}", e.what());
        }
        catch (...)
        {
            if (!std::current_exception()) throw;
            message = "Failed to format message: unknown exception";
        }

        if (!has_failed)
        {
            log(level, message);
            return;
        }

        std::scoped_lock lock(::get_globals().m_mutex);
        write_to_outputs(make_line(log_level::error, ::internal::read_clock(), "logcoe", message), log_level::error);
    }

    std::unexpected<error_reason> logger::report_open_failure(const std::string &filename)
    {
        const auto name = ::internal::escape(filename, ::internal::newline_mode::escape);
        const auto message = std::format("Failed to open log file: {}", name);
        write_to_outputs(make_line(log_level::error, ::internal::read_clock(), "logcoe", message), log_level::error);
        return std::unexpected(error_reason::file_open_failure);
    }

    void logger::close_file()
    {
        if (m_file_stream.is_open()) m_file_stream.close();
        ::get_globals().m_log_files.erase(m_file_key);
        m_file_key.clear();
        m_file_health = {};
        update_enabled_level();
    }

    // The result is cached, so a log line doesn't read the environment or ask the system about the terminal
    void logger::update_color()
    {
        std::FILE *file = m_console_stream ? ::internal::get_standard_file(*m_console_stream) : nullptr;
        switch (m_color_mode)
        {
            case color_mode::automatic:
                m_is_color_enabled = ::internal::is_color_terminal(file);
                break;
            case color_mode::always:
    #ifdef _WIN32
                // The codes are written even if this fails
                if (file) ::internal::enable_virtual_terminal(file);
    #endif
                m_is_color_enabled = true;
                break;
            case color_mode::never:
                m_is_color_enabled = false;
                break;
        }
    }

    void logger::update_enabled_level()
    {
        log_level lowest = log_level::none;
        if (m_console_stream) lowest = std::min(lowest, m_console_level);
        if (m_file_stream.is_open()) lowest = std::min(lowest, m_file_level);
        if (!m_sinks.empty()) lowest = std::min(lowest, m_sink_level);
        m_enabled_level.store(lowest, std::memory_order_relaxed);
    }

    logger::logger(std::string tag)
        : m_tag(std::move(tag)), m_time_format(::internal::DEFAULT_TIME_FORMAT), m_console_stream(&std::cout)
    {
        update_color();
        update_enabled_level();
    }

    // Doesn't flush the console stream, it may be gone already. A capture that logs from its destructor needs it alive
    logger::~logger()
    {
        if (m_is_moved_from) return;
        std::vector<std::unique_ptr<sink_entry>> old_sinks;
        {
            std::scoped_lock lock(::get_globals().m_mutex);
            m_sinks.swap(old_sinks);
            update_enabled_level();
        }
        // A capture's destructor may log or set a file, so the file closes only after the captures are gone
        old_sinks.clear();
        std::scoped_lock lock(::get_globals().m_mutex);
        close_file();
    }

    logger::logger(logger &&other) noexcept { *this = std::move(other); }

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
        m_cached_time.clear();
        m_sinks.swap(old_sinks);
        m_sinks.swap(other.m_sinks);
        m_console_stream = other.m_console_stream;
        m_console_level = other.m_console_level;
        m_file_level = other.m_file_level;
        m_sink_level = other.m_sink_level;
        m_color_mode = other.m_color_mode;
        m_is_color_enabled = other.m_is_color_enabled;
        m_console_health = other.m_console_health;
        m_file_health = other.m_file_health;
        m_is_moved_from = std::exchange(other.m_is_moved_from, true);
        update_enabled_level();
        return *this;
    }

    void logger::set_log_level(log_level level)
    {
        if (m_is_moved_from || g_is_in_sink) return;
        std::scoped_lock lock(::get_globals().m_mutex);
        m_console_level = level;
        m_file_level = level;
        m_sink_level = level;
        update_enabled_level();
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
        update_enabled_level();
    }

    void logger::set_console_output(std::ostream &stream)
    {
        if (m_is_moved_from || g_is_in_sink) return;
        std::scoped_lock lock(::get_globals().m_mutex);
        ::internal::flush_console(m_console_stream);
        m_console_stream = &stream;
        m_console_health = {};
        update_color();
        update_enabled_level();
    }

    void logger::set_console_color(color_mode mode)
    {
        if (m_is_moved_from || g_is_in_sink) return;
        std::scoped_lock lock(::get_globals().m_mutex);
        m_color_mode = mode;
        update_color();
    }

    std::expected<void, error_reason> logger::set_file_output(const std::string &filename)
    {
        if (m_is_moved_from) return {};
        if (g_is_in_sink) return std::unexpected(error_reason::called_from_sink);
        auto &g = ::get_globals();
        std::scoped_lock lock(g.m_mutex);
        if (!::internal::is_usable_name(filename))
        {
            close_file();
            return report_open_failure(filename);
        }

        std::ofstream stream;
        const std::string path =
            filename.empty() ? ::internal::create_default_file(m_tag, g.m_log_files, stream) : filename;
        auto key = ::internal::make_file_key(path);
        auto report_in_use = [&]
        {
            const auto name = ::internal::escape(path, ::internal::newline_mode::escape);
            const auto message = std::format("Log file already in use: {}", name);
            write_to_outputs(make_line(log_level::error, ::internal::read_clock(), "logcoe", message),
                             log_level::error);
        };

        if (key != m_file_key && g.m_log_files.contains(key))
        {
            report_in_use();
            return std::unexpected(error_reason::file_in_use);
        }

        close_file();
        // A default name is already open. Opening it by name again could follow a symlink
        if (!filename.empty())
        {
            // A failure here shows up as a failed open
            std::error_code ec;
            std::filesystem::create_directories(std::filesystem::path(filename).parent_path(), ec);
            stream.open(filename);
        }
        if (!stream.is_open()) return report_open_failure(path);
        m_file_stream = std::move(stream);

        // The file exists now, so a symlink that had no target resolves to it
        key = ::internal::make_file_key(path);
        if (g.m_log_files.contains(key))
        {
            m_file_stream.close();
            report_in_use();
            return std::unexpected(error_reason::file_open_failure);
        }
        g.m_log_files.insert(key);
        m_file_key = std::move(key);
        update_enabled_level();
        return {};
    }

    void logger::disable_console_output()
    {
        if (m_is_moved_from || g_is_in_sink) return;
        std::scoped_lock lock(::get_globals().m_mutex);
        ::internal::flush_console(m_console_stream);
        m_console_stream = nullptr;
        update_enabled_level();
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

        if (!::internal::is_valid_time_format(format) ||
            ::internal::try_format_time(format.c_str(), ::internal::read_clock()).empty())
        {
            const auto message = std::format("Invalid time format provided: \"{}\". Keeping the current format",
                                             ::internal::escape(format, ::internal::newline_mode::escape));
            write_to_outputs(make_line(log_level::error, ::internal::read_clock(), "logcoe", message),
                             log_level::error);
            return std::unexpected(error_reason::invalid_time_format);
        }

        m_time_format = format;
        m_cached_time.clear();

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
        update_enabled_level();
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
        update_enabled_level();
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
        return level != log_level::none && level >= m_enabled_level.load(std::memory_order_relaxed);
    }

    void logger::debug(std::string_view message) { log(log_level::debug, message); }

    void logger::info(std::string_view message) { log(log_level::info, message); }

    void logger::warning(std::string_view message) { log(log_level::warning, message); }

    void logger::error(std::string_view message) { log(log_level::error, message); }
#endif

} // namespace logcoe
