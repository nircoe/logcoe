#pragma once

#include <array>
#include <concepts>
#include <cstddef>
#include <expected>
#include <format>
#include <iosfwd>
#include <memory>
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
        not_initialized,
        file_in_use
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

    class logger
    {
        struct impl;
        std::unique_ptr<impl> m_impl;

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
        // Fails with file_in_use when another logger holds the file.
        // Misses hard links, and names that differ only in case on a case-insensitive file system
        [[nodiscard]] std::expected<void, error_reason> set_file_output(const std::string &filename);
        void disable_console_output();
        void disable_file_output();
        [[nodiscard]] std::expected<void, error_reason> set_time_format(const std::string &format);

        // The lower of the console and file levels
        [[nodiscard]] log_level get_log_level() const;
        [[nodiscard]] log_level get_log_level(log_output target) const;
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
    };

} // namespace logcoe
