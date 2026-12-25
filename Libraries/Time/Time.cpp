// Copyright (c) Stefano Cristiano
// SPDX-License-Identifier: MIT
#include <time.h>

#include "../Common/Result.h"
#include "../Time/Time.h"

#if SC_PLATFORM_WINDOWS
#define WIN32_LEAN_AND_MEAN
#include <Windows.h>
#include <sys/timeb.h>
#endif
#include <stdint.h> // INT64_MAX

namespace
{
bool timeAddWouldOverflow(int64_t first, int64_t second)
{
    if (second > 0)
        return first > INT64_MAX - second;
    if (second < 0)
        return first < INT64_MIN - second;
    return false;
}

bool timeSubtractWouldOverflow(int64_t first, int64_t second)
{
    if (second > 0)
        return first < INT64_MIN + second;
    if (second < 0)
        return first > INT64_MAX + second;
    return false;
}

#if !SC_PLATFORM_WINDOWS
bool timeScaleAndAdd(int64_t value, uint64_t multiplier, uint64_t addend, int64_t& result)
{
    if (value >= 0)
    {
        if (addend > static_cast<uint64_t>(INT64_MAX))
            return false;
        const uint64_t positiveValue = static_cast<uint64_t>(value);
        const uint64_t maximum       = static_cast<uint64_t>(INT64_MAX) - addend;
        if (multiplier != 0 and positiveValue > maximum / multiplier)
            return false;
        result = static_cast<int64_t>(positiveValue * multiplier + addend);
        return true;
    }

    const uint64_t minimum = static_cast<uint64_t>(INT64_MAX) + 1u;
    if (addend > UINT64_MAX - minimum)
        return false;
    const uint64_t maximumProduct = minimum + addend;
    const uint64_t magnitude      = 0u - static_cast<uint64_t>(value);
    if (multiplier != 0 and magnitude > maximumProduct / multiplier)
        return false;

    const uint64_t product = magnitude * multiplier;
    if (product >= addend)
    {
        const uint64_t negativeMagnitude = product - addend;
        if (negativeMagnitude == minimum)
            result = INT64_MIN;
        else
            result = -static_cast<int64_t>(negativeMagnitude);
        return true;
    }

    const uint64_t positiveResult = addend - product;
    if (positiveResult > static_cast<uint64_t>(INT64_MAX))
        return false;
    result = static_cast<int64_t>(positiveResult);
    return true;
}
#endif

#if SC_PLATFORM_WINDOWS
struct TimeModuloAddition
{
    uint64_t value;
    uint64_t carry;
};

TimeModuloAddition timeAddModulo(uint64_t first, uint64_t second, uint64_t modulus)
{
    if (first >= modulus - second)
        return {first - (modulus - second), 1};
    return {first + second, 0};
}

bool timeMultiplyRemainderDivide(uint64_t remainder, uint64_t multiplier, uint64_t divisor, uint64_t& result)
{
    if (divisor == 0)
        return false;

    uint64_t quotient        = 0;
    uint64_t remainderResult = 0;
    for (int bit = 63; bit >= 0; --bit)
    {
        const TimeModuloAddition doubled = timeAddModulo(remainderResult, remainderResult, divisor);
        uint64_t                 carry   = doubled.carry;
        remainderResult                  = doubled.value;
        if ((multiplier & (static_cast<uint64_t>(1) << bit)) != 0)
        {
            const TimeModuloAddition added = timeAddModulo(remainderResult, remainder, divisor);
            carry += added.carry;
            remainderResult = added.value;
        }
        quotient = quotient * 2 + carry;
    }
    result = quotient;
    return true;
}

bool timeScaledDivide(int64_t value, uint64_t multiplier, uint64_t divisor, int64_t& result)
{
    if (divisor == 0)
        return false;
    if (multiplier == 0 or value == 0)
    {
        result = 0;
        return true;
    }

    const bool     negative  = value < 0;
    const uint64_t magnitude = negative ? (0u - static_cast<uint64_t>(value)) : static_cast<uint64_t>(value);
    const uint64_t maximum   = negative ? static_cast<uint64_t>(INT64_MAX) + 1u : static_cast<uint64_t>(INT64_MAX);
    const uint64_t quotient  = magnitude / divisor;
    const uint64_t remainder = magnitude % divisor;
    if (quotient > maximum / multiplier)
        return false;

    const uint64_t scaledQuotient = quotient * multiplier;
    uint64_t       scaledRemainder;
    if (remainder <= UINT64_MAX / multiplier)
        scaledRemainder = remainder * multiplier / divisor;
    else if (not timeMultiplyRemainderDivide(remainder, multiplier, divisor, scaledRemainder))
        return false;
    if (scaledRemainder > maximum)
        return false;
    if (scaledQuotient > maximum - scaledRemainder)
        return false;

    const uint64_t scaled = scaledQuotient + scaledRemainder;
    if (negative)
    {
        if (scaled == maximum)
            result = INT64_MIN;
        else
            result = -static_cast<int64_t>(scaled);
    }
    else
    {
        result = static_cast<int64_t>(scaled);
    }
    return true;
}
#endif
} // namespace

struct SC::Time::Absolute::Internal
{
    [[nodiscard]] static bool epochSeconds(int64_t milliseconds, time_t& seconds)
    {
        const int64_t whole = milliseconds / 1000 - (milliseconds % 1000 < 0 ? 1 : 0);
        seconds             = static_cast<time_t>(whole);
        return static_cast<int64_t>(seconds) == whole;
    }

    [[nodiscard]] static bool tmToParsed(const struct tm& result, ParseResult& local)
    {
        const int64_t year = 1900 + static_cast<int64_t>(result.tm_year);
        SC_TRY(year >= INT32_MIN and year <= INT32_MAX);

        local.year       = static_cast<decltype(local.year)>(year);
        local.month      = static_cast<decltype(local.month)>(result.tm_mon);
        local.dayOfMonth = static_cast<decltype(local.dayOfMonth)>(result.tm_mday);
        local.dayOfWeek  = static_cast<decltype(local.dayOfWeek)>(result.tm_wday);
        local.dayOfYear  = static_cast<decltype(local.dayOfYear)>(result.tm_yday);
        local.hour       = static_cast<decltype(local.hour)>(result.tm_hour);
        local.minutes    = static_cast<decltype(local.minutes)>(result.tm_min);
        local.seconds    = static_cast<decltype(local.seconds)>(result.tm_sec);

        local.isDaylightSaving = result.tm_isdst > 0;

        SC_TRY(::strftime(local.monthName, sizeof(local.monthName), "%B", &result) != 0);
        SC_TRY(::strftime(local.dayName, sizeof(local.dayName), "%A", &result) != 0);

        return true;
    }
};

const char* SC::Time::Absolute::ParseResult::getMonth() const { return monthName; }

const char* SC::Time::Absolute::ParseResult::getDay() const { return dayName; }

SC::Time::Realtime SC::Time::Realtime::now()
{
#if SC_PLATFORM_WINDOWS
    struct _timeb t;
    _ftime_s(&t);
    return static_cast<int64_t>(t.time) * 1000 + t.millitm;
#else
    struct timespec nowTimeSpec;
    clock_gettime(CLOCK_REALTIME, &nowTimeSpec);
    constexpr int64_t nanosecondsToMilliseconds = 1000 * 1000;
    constexpr int64_t roundingNanoseconds       = nanosecondsToMilliseconds / 2;
    return static_cast<int64_t>(nowTimeSpec.tv_sec) * 1000 +
           (static_cast<int64_t>(nowTimeSpec.tv_nsec) + roundingNanoseconds) / nanosecondsToMilliseconds;
#endif
}

SC::Time::Monotonic SC::Time::Monotonic::now()
{
#if SC_PLATFORM_WINDOWS
    LARGE_INTEGER queryPerformanceFrequency;
    LARGE_INTEGER performanceCounter;
    // Since WinXP this is guaranteed to succeed
    QueryPerformanceFrequency(&queryPerformanceFrequency);
    QueryPerformanceCounter(&performanceCounter);
    return static_cast<int64_t>(performanceCounter.QuadPart * 1000 / queryPerformanceFrequency.QuadPart);

#else
    struct timespec nowTimeSpec;
    clock_gettime(CLOCK_MONOTONIC, &nowTimeSpec);
    int64_t ms = static_cast<int64_t>(nowTimeSpec.tv_sec) * 1000;
    ms += static_cast<int64_t>(nowTimeSpec.tv_nsec / (1000 * 1000));
    return ms;
#endif
}

bool SC::Time::Absolute::parseLocal(ParseResult& result) const
{
    time_t seconds;
    SC_TRY(Internal::epochSeconds(milliseconds, seconds));
    struct tm parsedTm;
#if SC_PLATFORM_WINDOWS
    SC_TRY(::_localtime64_s(&parsedTm, &seconds) == 0);
#else
    SC_TRY(::localtime_r(&seconds, &parsedTm) != 0);
#endif
    return Internal::tmToParsed(parsedTm, result);
}

bool SC::Time::Absolute::parseUTC(ParseResult& result) const
{
    time_t seconds;
    SC_TRY(Internal::epochSeconds(milliseconds, seconds));
    struct tm parsedTm;
#if SC_PLATFORM_WINDOWS
    SC_TRY(::_gmtime64_s(&parsedTm, &seconds) == 0);
#else
    SC_TRY(::gmtime_r(&seconds, &parsedTm) != 0);
#endif
    return Internal::tmToParsed(parsedTm, result);
}

bool SC::Time::Absolute::isLaterThanOrEqualTo(Absolute other) const { return milliseconds >= other.milliseconds; }

bool SC::Time::Absolute::isLaterThan(Absolute other) const { return milliseconds > other.milliseconds; }

SC::Time::Milliseconds SC::Time::Absolute::subtractExact(Time::Absolute other) const
{
    return Milliseconds(milliseconds - other.milliseconds);
}

SC::Time::Absolute SC::Time::Absolute::offsetBy(Milliseconds other) const
{
    constexpr int64_t maxValue = INT64_MAX;
    if (milliseconds > maxValue - other.ms)
    {
        return Time::Absolute(maxValue);
    }
    return Time::Absolute(milliseconds + other.ms);
}

SC::Time::HighResolutionCounter::HighResolutionCounter()
{
    part1 = 0;
#if SC_PLATFORM_WINDOWS
    LARGE_INTEGER queryPerformanceFrequency;
    // Since WinXP this is guaranteed to succeed
    QueryPerformanceFrequency(&queryPerformanceFrequency);
    part2 = queryPerformanceFrequency.QuadPart;
#else
    part2 = 0;
#endif
}

bool SC::Time::HighResolutionCounter::isValid() const
{
#if SC_PLATFORM_WINDOWS
    return part2 > 0;
#else
    constexpr int64_t nanosecondsPerSecond = 1000000000;
    return part2 >= 0 and part2 < nanosecondsPerSecond;
#endif
}

bool SC::Time::HighResolutionCounter::canOffsetBy(Milliseconds ms) const
{
    if (not isValid())
        return false;

#if SC_PLATFORM_WINDOWS
    int64_t ticks;
    if (not timeScaledDivide(ms.ms, static_cast<uint64_t>(part2), 1000, ticks))
        return false;
    return not timeAddWouldOverflow(part1, ticks);
#else
    const int64_t seconds = ms.ms / 1000;
    if (timeAddWouldOverflow(part1, seconds))
        return false;

    const int64_t adjustedSeconds = part1 + seconds;
    const int64_t nanoseconds     = part2 + (ms.ms % 1000) * 1000000;
    if (nanoseconds >= 1000000000)
        return not timeAddWouldOverflow(adjustedSeconds, 1);
    if (nanoseconds < 0)
        return not timeSubtractWouldOverflow(adjustedSeconds, 1);
    return true;
#endif
}

bool SC::Time::HighResolutionCounter::canSubtractExact(HighResolutionCounter other) const
{
    if (not isValid() or not other.isValid())
        return false;

#if SC_PLATFORM_WINDOWS
    return part2 == other.part2 and not timeSubtractWouldOverflow(part1, other.part1);
#else
    if (timeSubtractWouldOverflow(part1, other.part1))
        return false;
    const int64_t seconds = part1 - other.part1;
    if (part2 < other.part2)
        return not timeSubtractWouldOverflow(seconds, 1);
    return true;
#endif
}

bool SC::Time::HighResolutionCounter::canConvertToNanoseconds() const
{
    if (not isValid())
        return false;

#if SC_PLATFORM_WINDOWS
    int64_t scaled;
    return timeScaledDivide(part1, 1000000000, static_cast<uint64_t>(part2), scaled);
#else
    int64_t result;
    return timeScaleAndAdd(part1, 1000000000, static_cast<uint64_t>(part2), result);
#endif
}

bool SC::Time::HighResolutionCounter::canConvertToMilliseconds() const
{
    if (not isValid())
        return false;

#if SC_PLATFORM_WINDOWS
    int64_t scaled;
    return timeScaledDivide(part1, 1000, static_cast<uint64_t>(part2), scaled);
#else
    int64_t result;
    return timeScaleAndAdd(part1, 1000, static_cast<uint64_t>(part2 / 1000000), result);
#endif
}

bool SC::Time::HighResolutionCounter::canConvertToSeconds() const { return isValid(); }

SC::Time::HighResolutionCounter& SC::Time::HighResolutionCounter::snap()
{
#if SC_PLATFORM_WINDOWS
    LARGE_INTEGER performanceCounter;
    QueryPerformanceCounter(&performanceCounter);
    part1 = performanceCounter.QuadPart;
#else
    timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    part1 = ts.tv_sec;
    part2 = ts.tv_nsec;
#endif
    return *this;
}

SC::Time::HighResolutionCounter SC::Time::HighResolutionCounter::offsetBy(Milliseconds other) const
{
    HighResolutionCounter newCounter = *this;
#if SC_PLATFORM_WINDOWS
    int64_t ticks;
    if (not isValid() or not timeScaledDivide(other.ms, static_cast<uint64_t>(part2), 1000, ticks) or
        timeAddWouldOverflow(part1, ticks))
        return HighResolutionCounter();
    newCounter.part1 += ticks;
#else
    if (not canOffsetBy(other))
        return HighResolutionCounter();
    constexpr int32_t millisecondsToNanoseconds = 1e6;
    newCounter.part1 += other.ms / 1000;
    newCounter.part2 += (other.ms % 1000) * millisecondsToNanoseconds;
    // Normalization
    constexpr int32_t secondsToNanoseconds = 1e9;
    while (newCounter.part2 >= secondsToNanoseconds)
    {
        newCounter.part1 += 1;
        newCounter.part2 -= secondsToNanoseconds;
    }
    while (newCounter.part2 < 0)
    {
        newCounter.part1 -= 1;
        newCounter.part2 += secondsToNanoseconds;
    }
#endif
    return newCounter;
}

bool SC::Time::HighResolutionCounter::isLaterThanOrEqualTo(HighResolutionCounter other) const
{
#if SC_PLATFORM_WINDOWS
    return part1 >= other.part1;
#else
    return (part1 > other.part1) or ((part1 == other.part1) and (part2 >= other.part2));
#endif
}

SC::Time::Relative SC::Time::HighResolutionCounter::subtractApproximate(HighResolutionCounter other) const
{
    return subtractExact(other).getRelative();
}

SC::Time::Relative SC::Time::HighResolutionCounter::getRelative() const
{
    if (not isValid())
        return Relative();
#if SC_PLATFORM_WINDOWS
    return Relative::fromSeconds(static_cast<double>(part1) / static_cast<double>(part2));
#else
    constexpr int32_t secondsToNanoseconds = 1000000000;
    return Relative::fromSeconds(static_cast<double>(part1) + static_cast<double>(part2) / secondsToNanoseconds);
#endif
}

SC::Time::Nanoseconds SC::Time::HighResolutionCounter::toNanoseconds() const
{
#if SC_PLATFORM_WINDOWS
    if (not isValid())
        return Nanoseconds();
    int64_t scaled;
    if (not timeScaledDivide(part1, 1000000000, static_cast<uint64_t>(part2), scaled))
        return Nanoseconds();
    return Nanoseconds(scaled);
#else
    int64_t result;
    if (not isValid() or not timeScaleAndAdd(part1, 1000000000, static_cast<uint64_t>(part2), result))
        return Nanoseconds();
    return Nanoseconds(result);
#endif
}

SC::Time::Milliseconds SC::Time::HighResolutionCounter::toMilliseconds() const
{
#if SC_PLATFORM_WINDOWS
    if (not isValid())
        return Milliseconds();
    int64_t scaled;
    if (not timeScaledDivide(part1, 1000, static_cast<uint64_t>(part2), scaled))
        return Milliseconds();
    return Milliseconds(scaled);
#else
    int64_t result;
    if (not isValid() or not timeScaleAndAdd(part1, 1000, static_cast<uint64_t>(part2 / 1000000), result))
        return Milliseconds();
    return Milliseconds(result);
#endif
}

SC::Time::Seconds SC::Time::HighResolutionCounter::toSeconds() const
{
#if SC_PLATFORM_WINDOWS
    if (not isValid())
        return Seconds();
    return Seconds(part1 / part2);
#else
    if (not canConvertToSeconds())
        return Seconds();
    constexpr uint32_t secondsToNanoseconds = 1e9;
    return Seconds(static_cast<int64_t>(part1) + static_cast<int64_t>(part2) / secondsToNanoseconds);
#endif
}

[[nodiscard]] SC::Time::HighResolutionCounter SC::Time::HighResolutionCounter::subtractExact(
    HighResolutionCounter other) const
{
    if (not canSubtractExact(other))
        return HighResolutionCounter();

    HighResolutionCounter res;
#if SC_PLATFORM_WINDOWS
    res.part1 = part1 - other.part1;
    res.part2 = part2;
#else
    int64_t newSeconds     = part1 - other.part1;
    int64_t newNanoseconds = part2 - other.part2;
    // Normalization
    constexpr int32_t secondsToNanoseconds = 1e9;
    while (newNanoseconds < 0)
    {
        newNanoseconds += secondsToNanoseconds;
        newSeconds -= 1;
    }
    res.part1 = newSeconds;
    res.part2 = newNanoseconds;
#endif
    return res;
}
