// Defines the shared logging contract and one registered logger access path per linked image.
#pragma once

#include <cstddef>
#include <cstdio>
#include <string>
#include <string_view>

namespace MiniMapLib::Services
{
    enum class Level { Trace, Debug, Info, Warn, Error };

    class ILog
    {
    public:
        virtual ~ILog() = default;
        virtual void Write(Level level, std::string_view utf8) noexcept = 0;
    };

    /** Holds one shared logger registration for one Library or consumer lifetime. */
    class LoggerRegistration final
    {
    public:
        LoggerRegistration() = default;
        ~LoggerRegistration();
        LoggerRegistration(const LoggerRegistration&) = delete;
        LoggerRegistration& operator=(const LoggerRegistration&) = delete;
        LoggerRegistration(LoggerRegistration&&) = delete;
        LoggerRegistration& operator=(LoggerRegistration&&) = delete;

        /** Acquires the shared logger claim, accepting repeated ownership of the same logger. */
        bool Acquire(ILog& logger) noexcept;
        /** Releases this claim after the owning component has completed its logging lifetime. */
        void Release() noexcept;
        /** Reports whether this registration token currently owns a claim. */
        bool IsRegistered() const noexcept;
        /** Returns the linked binary's logger, or nullptr outside the registered lifetime. */
        static ILog* GetRegisteredLogger() noexcept;
        /** Reports whether this linked binary currently has a registered logger. */
        static bool HasRegisteredLogger() noexcept;

    private:
        struct SharedState;
        static SharedState& GetState() noexcept;
        bool _ownsRegistration = false;
    };

    /** Formats and writes through a caller-owned logger for consumers that do not link this archive. */
    template<class... Args>
    void Logf(ILog& log, Level level, const char* format, Args... args) noexcept
    {
        if (!format)
        {
            return;
        }
        try
        {
            const int length = std::snprintf(nullptr, 0, format, args...);
            if (length < 0)
            {
                return;
            }
            std::string message(std::size_t(length) + 1, '\0');
            const int written = std::snprintf(message.data(), message.size(), format, args...);
            if (written != length)
            {
                return;
            }
            log.Write(level, std::string_view(message.data(), std::size_t(length)));
        }
        catch (...)
        {
        }
    }


    // Keep existing printf conventions without imposing a fixed message limit.
    // A failed diagnostic must not change gameplay or ownership decisions.
    /** Formats and writes through the logger registered for this linked binary. */
    template<class... Args>
    void Logf(Level level, const char* format, Args... args) noexcept
    {
        ILog* const logger = LoggerRegistration::GetRegisteredLogger();
        if (logger == nullptr || format == nullptr)
        {
            return;
        }
        try
        {
            const int length = std::snprintf(nullptr, 0, format, args...);
            if (length < 0)
            {
                return;
            }
            std::string message(std::size_t(length) + 1, '\0');
            const int written = std::snprintf(message.data(), message.size(), format, args...);
            if (written != length)
            {
                return;
            }
            logger->Write(level, std::string_view(message.data(), std::size_t(length)));
        }
        catch (...)
        {
        }
    }
}
