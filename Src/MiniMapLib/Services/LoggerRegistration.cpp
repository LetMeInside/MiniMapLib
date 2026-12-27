// Implements one logger registration shared by every translation unit in a linked binary.
#include <MiniMapLib/Services/Log.h>

#include <atomic>
#include <cstddef>
#include <mutex>

namespace MiniMapLib::Services
{
    /** Stores the one registered logger and the number of active ownership claims. */
    struct LoggerRegistration::SharedState final
    {
        std::mutex _mutex;
        std::atomic<ILog*> _logger{nullptr};
        std::size_t _registrationCount = 0;
    };

    /** Returns the linked image's one shared registration state. */
    LoggerRegistration::SharedState& LoggerRegistration::GetState() noexcept
    {
        static SharedState state;
        return state;
    }

    /** Releases an outstanding claim after the owning component's lifetime ends. */
    LoggerRegistration::~LoggerRegistration()
    {
        Release();
    }

    /** Acquires the shared claim, accepting repeated registration of the same logger. */
    bool LoggerRegistration::Acquire(ILog& logger) noexcept
    {
        SharedState& state = GetState();
        if (_ownsRegistration)
        {
            return state._logger.load(std::memory_order_acquire) == &logger;
        }

        bool acquired = false;
        {
            const std::lock_guard lock(state._mutex);
            ILog* const registeredLogger = state._logger.load(std::memory_order_relaxed);
            if (state._registrationCount == 0)
            {
                state._logger.store(&logger, std::memory_order_release);
                state._registrationCount = 1;
                acquired = true;
            }
            else if (registeredLogger == &logger)
            {
                ++state._registrationCount;
                acquired = true;
            }
            _ownsRegistration = acquired;
        }

        if (!acquired)
        {
            logger.Write(Level::Error,
                "MiniMap Library initialization failed, reason = a different logger is already configured");
        }

        return acquired;
    }

    /** Releases this claim and clears shared storage only after the final owner retires. */
    void LoggerRegistration::Release() noexcept
    {
        if (!_ownsRegistration)
        {
            return;
        }

        SharedState& state = GetState();
        const std::lock_guard lock(state._mutex);
        _ownsRegistration = false;
        if (state._registrationCount == 0)
        {
            return;
        }

        --state._registrationCount;
        if (state._registrationCount == 0)
        {
            state._logger.store(nullptr, std::memory_order_release);
        }
    }

    /** Reports whether this token currently owns one registration claim. */
    bool LoggerRegistration::IsRegistered() const noexcept
    {
        return _ownsRegistration;
    }

    /** Returns the logger published by the current linked binary registration. */
    ILog* LoggerRegistration::GetRegisteredLogger() noexcept
    {
        return GetState()._logger.load(std::memory_order_acquire);
    }

    /** Reports whether one or more active owners retain logger registration. */
    bool LoggerRegistration::HasRegisteredLogger() noexcept
    {
        return GetRegisteredLogger() != nullptr;
    }
}
