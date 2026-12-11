#pragma once

#include <concepts>
#include <cstddef>
#include <expected>
#include <format>
#include <iosfwd>
#include <string>
#include <string_view>
#include <type_traits>
#include <utility>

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
        file
    };

    enum class error_reason
    {
        file_open_failure,
        invalid_time_format,
        not_initialized
    };

    void initialize(log_level level = log_level::debug,
                    const std::string &default_source = "",
                    bool enable_console = true,
                    bool enable_file = false,
                    const std::string &filename = "logcoe.log");
    void shutdown();

    void set_log_level(log_level level);
    void set_log_level(log_level level, log_output target);
    void set_console_output(std::ostream &stream);
    [[nodiscard]] std::expected<void, error_reason> set_file_output(const std::string &filename);
    void disable_console_output();
    void disable_file_output();
    [[nodiscard]] std::expected<void, error_reason> set_time_format(const std::string &format);

    [[nodiscard]] bool is_initialized();
    // The lower of the console and file levels
    [[nodiscard]] log_level get_log_level();
    [[nodiscard]] log_level get_log_level(log_output target);
    // True if at least one enabled output accepts the level
    [[nodiscard]] bool is_enabled(log_level level);

    void debug(std::string_view message);
    void info(std::string_view message);
    void warning(std::string_view message);
    void error(std::string_view message);

    namespace internal
    {
        // Not constexpr, so reaching it fails the build and names the reason
        void format_string_has_no_replacement_field();

        // Without this check, calls like info("msg", "source") would compile and drop the extra arguments
        template <typename... args_t> struct checked_format
        {
            std::format_string<args_t...> value;

            template <typename string_t>
                requires std::convertible_to<const string_t &, std::string_view>
            consteval checked_format(const string_t &fmt) : value(fmt)
            {
                const std::string_view text = fmt;
                for (std::size_t i = 0; i < text.size(); ++i)
                {
                    if (text[i] != '{') continue;
                    if (i + 1 == text.size() || text[i + 1] != '{') return;
                    ++i;
                }
                format_string_has_no_replacement_field();
            }
        };
    } // namespace internal

    template <typename... args_t>
        requires(sizeof...(args_t) > 0)
    void debug(internal::checked_format<std::type_identity_t<args_t>...> fmt, args_t &&...args)
    {
        if (!is_enabled(log_level::debug)) return;
        debug(std::format(fmt.value, std::forward<args_t>(args)...));
    }

    template <typename... args_t>
        requires(sizeof...(args_t) > 0)
    void info(internal::checked_format<std::type_identity_t<args_t>...> fmt, args_t &&...args)
    {
        if (!is_enabled(log_level::info)) return;
        info(std::format(fmt.value, std::forward<args_t>(args)...));
    }

    template <typename... args_t>
        requires(sizeof...(args_t) > 0)
    void warning(internal::checked_format<std::type_identity_t<args_t>...> fmt, args_t &&...args)
    {
        if (!is_enabled(log_level::warning)) return;
        warning(std::format(fmt.value, std::forward<args_t>(args)...));
    }

    template <typename... args_t>
        requires(sizeof...(args_t) > 0)
    void error(internal::checked_format<std::type_identity_t<args_t>...> fmt, args_t &&...args)
    {
        if (!is_enabled(log_level::error)) return;
        error(std::format(fmt.value, std::forward<args_t>(args)...));
    }

} // namespace logcoe
