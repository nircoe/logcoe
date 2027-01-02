#pragma once

#include <array>
#include <atomic>
#include <concepts>
#include <cstddef>
#include <ctime>
#include <expected>
#include <filesystem>
#include <format>
#include <fstream>
#include <functional>
#include <iosfwd>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <type_traits>
#include <utility>
#include <vector>

namespace logcoe
{
    enum class log_level
    {
        debug,
        info,
        warning,
        error,
        none
    };

    enum class log_output
    {
        console,
        file,
        sink
    };

    enum class color_mode
    {
        automatic,
        always,
        never
    };

    enum class error_reason
    {
        file_open_failure,
        invalid_time_format,
        file_in_use,
        called_from_sink
    };

    using sink_function = std::function<void(log_level, std::string_view)>;
    using sink_id = std::size_t;

    namespace internal
    {
        // Not constexpr, so reaching it fails the build and names the reason
        void format_string_leaves_an_argument_unused();

        // Counts {}, {N} and {:spec} fields (also the nested ones in a spec) and checks each argument is named.
        // std::format_string has already validated the text, so the ids are in range
        template <std::size_t arg_count> constexpr bool uses_every_argument(std::string_view text)
        {
            std::array<bool, arg_count> used{};
            std::size_t next_auto = 0;
            std::size_t i = 0;

            auto mark_argument = [&]
            {
                std::size_t id = next_auto;
                if (text[i] >= '0' && text[i] <= '9')
                {
                    id = 0;
                    for (; text[i] >= '0' && text[i] <= '9'; ++i)
                        id = id * 10 + static_cast<std::size_t>(text[i] - '0');
                }
                else
                    ++next_auto;
                used[id] = true;
            };

            while (i < text.size())
            {
                if (text[i++] != '{') continue;
                if (text[i] == '{')
                {
                    ++i;
                    continue;
                }

                mark_argument();
                if (text[i] == ':')
                {
                    for (++i; text[i] != '}'; ++i)
                        if (text[i] == '{')
                        {
                            ++i;
                            mark_argument();
                        }
                }
                ++i;
            }

            for (const bool is_used : used)
                if (!is_used) return false;
            return true;
        }

        // Without this check, calls like info("msg {}", "source") would compile and drop the extra arguments
        template <typename... args_t> struct checked_format
        {
            std::format_string<args_t...> value;

            template <typename string_t>
                requires std::convertible_to<const string_t &, std::string_view>
            consteval checked_format(const string_t &fmt) : value(fmt)
            {
                if (!uses_every_argument<sizeof...(args_t)>(std::string_view(fmt)))
                    format_string_leaves_an_argument_unused();
            }

            // Already checked by the caller, for wrappers that forward their own std::format_string
            checked_format(std::format_string<args_t...> fmt) : value(fmt) { }
        };
    } // namespace internal

    class logger
    {
        struct sink_entry
        {
            sink_function m_function;
            sink_id m_id = 0;
        };

        struct log_line
        {
            std::string m_text;
            std::size_t m_field_start = 0; // where [LEVEL] starts in m_text
        };

        // Tracks one output. m_has_report stays set until the failure is reported to the other outputs
        struct output_health
        {
            bool m_is_failing = false;
            bool m_has_report = false;

            void record(bool has_worked)
            {
                if (!has_worked && !m_is_failing) m_has_report = true;
                m_is_failing = !has_worked;
            }
        };

        std::ofstream m_file_stream;
        std::filesystem::path m_file_key;
        std::string m_tag;
        std::string m_time_format;
        std::time_t m_cached_second = 0;
        std::string m_cached_time; // empty when nothing is cached
        std::vector<std::unique_ptr<sink_entry>> m_sinks;
        std::ostream *m_console_stream = nullptr;
        log_level m_console_level = log_level::debug;
        log_level m_file_level = log_level::debug;
        log_level m_sink_level = log_level::debug;
        // Lowest level any output accepts, none when there is no such output. Atomic so is_enabled() doesn't lock,
        // update_enabled_level() keeps it up to date
        std::atomic<log_level> m_enabled_level{log_level::none};
        color_mode m_color_mode = color_mode::automatic;
        bool m_is_color_enabled = false;
        bool m_is_moved_from = false;
        output_health m_console_health;
        output_health m_file_health;

        // These two take the mutex themselves, the log calls below come in without it
        void log_format(log_level level, std::string_view fmt, std::format_args args);
        void log(log_level level, std::string_view message);

        // The private helpers from here on expect the global mutex to be held
        [[nodiscard]] bool console_accepts(log_level level) const;
        [[nodiscard]] bool file_accepts(log_level level) const;
        [[nodiscard]] bool sink_accepts(log_level level) const;
        [[nodiscard]] log_line make_line(log_level level,
                                         std::time_t time,
                                         std::string_view tag,
                                         std::string_view message);
        void write_to_console_and_file(const log_line &line,
                                       log_level level,
                                       std::optional<log_output> skipped = std::nullopt);
        void call_sinks(const std::string &formatted_message, log_level level);
        void write_to_outputs(const log_line &line, log_level level);
        void report_write_failures();
        [[nodiscard]] std::unexpected<error_reason> report_open_failure(const std::string &filename);
        void close_file();
        void update_color();
        void update_enabled_level();

    public:
        explicit logger(std::string tag);
        ~logger();
        logger(const logger &) = delete;
        logger &operator=(const logger &) = delete;
        logger(logger &&other) noexcept;
        logger &operator=(logger &&other) noexcept;

        void set_log_level(log_level level);
        void set_log_level(log_level level, log_output target);
        void set_console_output(std::ostream &stream);
        // always colors the [LEVEL] field of console lines and never doesn't. automatic colors it only when the stream
        // is std::cout, std::cerr or std::clog on a terminal, and stays plain with a non-empty NO_COLOR, TERM=dumb or
        // on Emscripten. That is checked when the logger is made and when the stream or the mode is set, not on each
        // line. File and sink text get no level color, color codes from the message stay
        void set_console_color(color_mode mode);
        // Creates missing parent directories. Fails with file_in_use when another logger holds the file.
        // Misses hard links, and names that differ only in case on a case-insensitive file system.
        // A name with a NUL fails with file_open_failure.
        // Inside a sink it changes nothing and returns called_from_sink
        [[nodiscard]] std::expected<void, error_reason> set_file_output(const std::string &filename);
        void disable_console_output();
        void disable_file_output();
        // Takes standard strftime specifiers, color codes and tabs.
        // Inside a sink it changes nothing and returns called_from_sink
        [[nodiscard]] std::expected<void, error_reason> set_time_format(const std::string &format);

        // Inside a sink, for every logger: log calls are dropped, is_enabled returns false, and add_sink, remove_sink
        // and the setters do nothing. Don't destroy or move a logger there, or wait for a thread that logs.
        // Don't log or remove a sink while holding a lock that a sink also takes, it can deadlock

        // A sink gets each line its level accepts, on the thread that logs it. The text view is valid only during the
        // call. Keep what the sink captures valid until it is removed. Returns 0 when nothing was added
        sink_id add_sink(sink_function sink);
        // A removed sink is not called again once this returns
        void remove_sink(sink_id id);

        // The lowest of the console, file and sink levels. The sink level counts only while there is a sink
        [[nodiscard]] log_level get_log_level() const;
        [[nodiscard]] log_level get_log_level(log_output target) const;
        // The resolved absolute path of the open log file, empty when file output is off
        [[nodiscard]] std::filesystem::path get_file_path() const;
        // True if at least one enabled output accepts the level
        [[nodiscard]] bool is_enabled(log_level level) const;

        void debug(std::string_view message);
        void info(std::string_view message);
        void warning(std::string_view message);
        void error(std::string_view message);

        template <typename... args_t>
            requires(sizeof...(args_t) > 0)
        void debug(internal::checked_format<std::type_identity_t<args_t>...> fmt, args_t &&...args)
        {
            log_format(log_level::debug, fmt.value.get(), std::make_format_args(args...));
        }

        template <typename... args_t>
            requires(sizeof...(args_t) > 0)
        void info(internal::checked_format<std::type_identity_t<args_t>...> fmt, args_t &&...args)
        {
            log_format(log_level::info, fmt.value.get(), std::make_format_args(args...));
        }

        template <typename... args_t>
            requires(sizeof...(args_t) > 0)
        void warning(internal::checked_format<std::type_identity_t<args_t>...> fmt, args_t &&...args)
        {
            log_format(log_level::warning, fmt.value.get(), std::make_format_args(args...));
        }

        template <typename... args_t>
            requires(sizeof...(args_t) > 0)
        void error(internal::checked_format<std::type_identity_t<args_t>...> fmt, args_t &&...args)
        {
            log_format(log_level::error, fmt.value.get(), std::make_format_args(args...));
        }
    };

} // namespace logcoe
