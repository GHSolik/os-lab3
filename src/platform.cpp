#include "platform.h"

#include <cstdio>

#ifdef _WIN32
    #include <windows.h>
#else
    #include <unistd.h>
    #include <time.h>
    #include <cerrno>
#endif

// Текущая дата и время с миллисекундами
void format_time(char* buf, std::size_t size)
{
#ifdef _WIN32
    SYSTEMTIME t;
    GetLocalTime(&t);

    std::snprintf(
        buf, size,
        "%04u-%02u-%02u %02u:%02u:%02u.%03u",
        t.wYear, t.wMonth, t.wDay,
        t.wHour, t.wMinute, t.wSecond,
        t.wMilliseconds
    );
#else
    struct timespec ts;
    clock_gettime(CLOCK_REALTIME, &ts);

    struct tm tm;
    localtime_r(&ts.tv_sec, &tm);

    char date[32];
    strftime(date, sizeof(date),
             "%Y-%m-%d %H:%M:%S", &tm);

    std::snprintf(
        buf, size, "%s.%03ld",
        date, ts.tv_nsec / 1000000
    );
#endif
}

// Монотонное время в миллисекундах
int64_t mono_ms()
{
#ifdef _WIN32
    return static_cast<int64_t>(GetTickCount64());
#else
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);

    return static_cast<int64_t>(ts.tv_sec) * 1000
           + ts.tv_nsec / 1000000;
#endif
}

// Приостановка текущего потока
void sleep_ms(int64_t ms)
{
    if (ms <= 0)
        return;

#ifdef _WIN32
    Sleep(static_cast<DWORD>(ms));
#else
    struct timespec ts;

    ts.tv_sec = ms / 1000;
    ts.tv_nsec = (ms % 1000) * 1000000;

    while (nanosleep(&ts, &ts) == -1 &&
           errno == EINTR)
    {
        // Продолжаем ожидание после прерывания
    }
#endif
}

// PID текущего процесса
long my_pid()
{
#ifdef _WIN32
    return static_cast<long>(GetCurrentProcessId());
#else
    return static_cast<long>(getpid());
#endif
}

// Полный путь к исполняемому файлу
std::string self_path()
{
    char buf[4096];

#ifdef _WIN32
    DWORD len = GetModuleFileNameA(
        nullptr, buf, sizeof(buf)
    );

    if (len == 0 || len >= sizeof(buf))
        return {};
#else
    ssize_t len = readlink(
        "/proc/self/exe", buf, sizeof(buf)
    );

    if (len < 0 ||
        static_cast<std::size_t>(len) >= sizeof(buf))
        return {};
#endif

    return std::string(buf, len);
}