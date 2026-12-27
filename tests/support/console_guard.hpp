#pragma once

#include <test_seams.hpp>
#include <cstddef>
#include <cstdlib>
#include <iostream>
#include <optional>
#include <ostream>
#include <sstream>
#include <streambuf>
#include <string>

namespace test_utils
{
    inline std::optional<std::string> get_env(const char *name)
    {
#ifdef _MSC_VER
        char *value = nullptr;
        std::size_t size = 0;
        if (_dupenv_s(&value, &size, name) != 0 || !value) return std::nullopt;
        std::string result = value;
        std::free(value);
        return result;
#else
        const char *value = std::getenv(name);
        if (!value) return std::nullopt;
        return value;
#endif
    }

    // std::nullopt removes the variable. On Windows an empty value removes it too
    inline void set_env(const char *name, const std::optional<std::string> &value)
    {
#ifdef _WIN32
        _putenv_s(name, value ? value->c_str() : "");
#else
        if (value)
            setenv(name, value->c_str(), 1);
        else
            unsetenv(name);
#endif
    }

    // Captures cout, cerr and clog and makes logcoe treat them as a color terminal. Restores all of it at the end
    class console_guard
    {
        std::ostringstream m_cout;
        std::ostringstream m_cerr;
        std::ostringstream m_clog;
        std::optional<std::string> m_old_no_color = get_env("NO_COLOR");
        std::optional<std::string> m_old_term = get_env("TERM");
        std::streambuf *m_old_cout_buf = std::cout.rdbuf(m_cout.rdbuf());
        std::streambuf *m_old_cerr_buf = std::cerr.rdbuf(m_cerr.rdbuf());
        std::streambuf *m_old_clog_buf = std::clog.rdbuf(m_clog.rdbuf());

    public:
        console_guard()
        {
            set_env("NO_COLOR", std::nullopt);
            set_env("TERM", "xterm");
            logcoe::internal::force_terminal(true);
        }

        ~console_guard()
        {
            logcoe::internal::force_terminal(false);
            set_env("NO_COLOR", m_old_no_color);
            set_env("TERM", m_old_term);
            std::cout.rdbuf(m_old_cout_buf);
            std::cerr.rdbuf(m_old_cerr_buf);
            std::clog.rdbuf(m_old_clog_buf);
        }

        console_guard(const console_guard &) = delete;
        console_guard &operator=(const console_guard &) = delete;

        std::string text(const std::ostream &stream) const
        {
            if (&stream == &std::cout) return m_cout.str();
            if (&stream == &std::cerr) return m_cerr.str();
            return m_clog.str();
        }

        void clear()
        {
            m_cout.str("");
            m_cerr.str("");
            m_clog.str("");
        }
    };
} // namespace test_utils
