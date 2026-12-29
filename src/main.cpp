#include <cstdio>
#include <cstdlib>
#include <cstdarg>
#include <cstring>
#include <cerrno>
#include <atomic>
#include <thread>
#include <algorithm>
#include <limits>

#include "platform.h"
#include "shared.h"

#include <string>
#include "proclaunch.h"

#ifdef _WIN32
    #ifndef NOMINMAX
        #define NOMINMAX
    #endif
    #include <windows.h>
#else
    #include <signal.h>
    #include <pthread.h>
#endif

static std::atomic<bool> stop{false};
static FILE* log_file = nullptr;

static pl_process child[2]{};
static bool running[2]{false, false};

static std::string executable_path;

#ifdef _WIN32

static BOOL WINAPI on_console_ctrl(DWORD type)
{
    if (type == CTRL_C_EVENT ||
        type == CTRL_BREAK_EVENT)
    {
        stop = true;

        HANDLE input = GetStdHandle(STD_INPUT_HANDLE);

        if (input != nullptr &&
            input != INVALID_HANDLE_VALUE)
        {
            CloseHandle(input);
        }

        return TRUE;
    }

    return FALSE;
}

#else

static_assert(std::atomic<bool>::is_always_lock_free);

static void on_sigint(int)
{
    stop = true;
}

#endif

// Запись сообщения в лог.
// Вызывается только под межпроцессным замком.
static void log_line(const char* format, ...)
{
    char time_buf[64];
    format_time(time_buf, sizeof(time_buf));

    std::fprintf(
        log_file, "%s [PID %ld] ",
        time_buf, my_pid()
    );

    va_list args;
    va_start(args, format);
    std::vfprintf(log_file, format, args);
    va_end(args);

    std::fprintf(log_file, "\n");
    std::fflush(log_file);
}

static void run_copy(int number)
{
    shared_lock();

    log_line("start (copy %d)", number);

    int64_t& counter = shared_data()->counter;

    if (number == 1)
    {
        // Защита от переполнения
        if (counter <=
            std::numeric_limits<int64_t>::max() - 10)
        {
            counter += 10;
        }
        else
        {
            log_line("counter overflow, addition skipped");
        }
    }
    else
    {
        // Защита от переполнения при умножении
        if (counter > std::numeric_limits<int64_t>::max() / 2 ||
            counter < std::numeric_limits<int64_t>::min() / 2)
        {
            log_line("counter overflow, multiplication skipped");
            log_line("exit (copy 2)");

            shared_unlock();
            return;
        }

        counter *= 2;
    }

    shared_unlock();

    if (number == 2)
    {
        sleep_ms(2000);

        shared_lock();
        shared_data()->counter /= 2;
        shared_unlock();
    }

    shared_lock();
    log_line("exit (copy %d)", number);
    shared_unlock();
}

// Проверка завершения дочерних процессов
static void poll_children()
{
    for (int i = 0; i < 2; i++)
    {
        if (!running[i])
            continue;

        int exit_code = 0;

        int result = pl_poll(&child[i], &exit_code);

        if (result > 0)
        {
            running[i] = false;
        }
    }
}

// Запуск дочерних копий.
// Вызывается только под межпроцессным замком.
static void launch_children()
{
    poll_children();

    for (int i = 0; i < 2; i++)
    {
        if (running[i])
        {
            log_line(
                "copy %d (pid %ld) is still running, not started",
                i + 1, child[i].pid
            );

            continue;
        }

        const char* args[] =
        {
            executable_path.c_str(),
            i == 0 ? "--copy1" : "--copy2",
            nullptr
        };

        if (pl_start(args, &child[i]) == 0)
        {
            running[i] = true;

            log_line(
                "launched copy %d (pid %ld)",
                i + 1, child[i].pid
            );
        }
        else
        {
            log_line("failed to launch copy %d", i + 1);
        }
    }
}

// Проверка и обновление роли ведущего.
// Вызывается только под межпроцессным замком.
static bool update_leader()
{
    SharedData* d = shared_data();

    int64_t pid = my_pid();
    int64_t now = mono_ms();

    // Мы уже являемся ведущим
    if (d->leader_pid == pid)
    {
        d->leader_beat = now;
        return true;
    }

    // Ведущего нет или он давно не проявлял активность
    if (d->leader_pid == 0 ||
        now - d->leader_beat > 1000)
    {
        d->leader_pid = pid;
        d->leader_beat = now;

        log_line("became the leader");

        return true;
    }

    // Другой процесс является ведущим
    return false;
}

// Поток таймера
static void timer_thread()
{
    int64_t now = mono_ms();

    int64_t next_tick = now + 300;
    int64_t next_log = now + 1000;
    int64_t next_launch = now + 3000;

    while (!stop)
    {
        now = mono_ms();

        // Счётчик и выбор ведущего
        if (now >= next_tick)
        {
            next_tick += 300;

            shared_lock();

            if (shared_data()->counter <
                std::numeric_limits<int64_t>::max())
            {
                shared_data()->counter++;
            }

            update_leader();

            shared_unlock();

            // Проверяем завершение дочерних процессов
            poll_children();
        }

        // Логирование
        if (now >= next_log)
        {
            next_log += 1000;

            shared_lock();

            if (shared_data()->leader_pid == my_pid())
            {
                log_line(
                    "counter = %lld",
                    static_cast<long long>(
                        shared_data()->counter
                    )
                );
            }

            shared_unlock();
        }

        // Запуск дочерних копий
        if (now >= next_launch)
        {
            next_launch += 3000;

            shared_lock();

            if (shared_data()->leader_pid == my_pid())
            {
                launch_children();
            }

            shared_unlock();
        }

        // Ожидание ближайшего события
        int64_t next_event = std::min(
            next_tick,
            std::min(next_log, next_launch)
        );

        int64_t left = next_event - mono_ms();

        if (left > 0)
            sleep_ms(left);
    }
}

// Обработка пользовательского ввода
static void input_loop()
{
    char buf[256];

    while (!stop && std::fgets(buf, sizeof(buf), stdin))
    {
        // Удаляем символы конца строки
        buf[std::strcspn(buf, "\r\n")] = '\0';

        if (std::strcmp(buf, "q") == 0)
            break;

        // Преобразуем строку в целое число
        char* end = nullptr;
        errno = 0;

        long long value = std::strtoll(buf, &end, 10);

        // Проверяем корректность введённого числа
        if (end == buf || *end != '\0' ||
            errno == ERANGE)
        {
            std::printf("Enter an integer or q.\n");
            continue;
        }

        shared_lock();

        shared_data()->counter =
            static_cast<int64_t>(value);

        shared_unlock();

        std::printf("Counter set to %lld\n", value);
    }
}

int main(int argc, char* argv[])
{
    int copy_number = 0;

    // Определяем режим работы программы
    if (argc > 1)
    {
        if (std::strcmp(argv[1], "--copy1") == 0)
            copy_number = 1;
        else if (std::strcmp(argv[1], "--copy2") == 0)
            copy_number = 2;
        else
        {
            std::fprintf(stderr, "Unknown argument\n");
            return 1;
        }
    }

    if (copy_number != 0)
    {
    #ifdef _WIN32
        SetConsoleCtrlHandler(nullptr, TRUE);
    #else
        struct sigaction sa{};

        sa.sa_handler = SIG_IGN;
        sigemptyset(&sa.sa_mask);

        sigaction(SIGINT, &sa, nullptr);
    #endif
    }

    // Подключаемся к общей памяти
    if (!shared_open("lab3"))
    {
        std::fprintf(stderr, "Shared memory error\n");
        return 1;
    }

    // Открываем лог-файл
    log_file = std::fopen("lab3.log", "a");

    if (log_file == nullptr)
    {
        std::fprintf(stderr, "Cannot open log file\n");
        shared_close();
        return 1;
    }

    // Режим дочерней копии
    if (copy_number != 0)
    {
        run_copy(copy_number);

        std::fclose(log_file);
        shared_close();

        return 0;
    }

    // Режим обычного экземпляра
    executable_path = self_path();

    if (executable_path.empty())
    {
        std::fprintf(stderr, "Cannot get executable path\n");

        std::fclose(log_file);
        shared_close();

        return 1;
    }

    shared_lock();
    log_line("start");
    shared_unlock();

    std::printf("PID: %ld\n", my_pid());
    std::printf("Enter an integer to set the counter.\n");
    std::printf("Enter q to exit.\n");

    #ifdef _WIN32

        if (!SetConsoleCtrlHandler(on_console_ctrl, TRUE))
        {
            std::fprintf(stderr, "Cannot register Ctrl+C handler\n");
        }

        std::thread timer(timer_thread);

    #else

        // Временно блокируем SIGINT
        sigset_t set, old;

        sigemptyset(&set);
        sigaddset(&set, SIGINT);

        pthread_sigmask(SIG_BLOCK, &set, &old);

        // Устанавливаем обработчик сигнала
        struct sigaction sa{};

        sa.sa_handler = on_sigint;
        sigemptyset(&sa.sa_mask);
        sa.sa_flags = 0;

        if (sigaction(SIGINT, &sa, nullptr) == -1)
        {
            std::perror("sigaction");
        }

        // Поток таймера наследует блокировку SIGINT
        std::thread timer(timer_thread);

        // Разблокируем SIGINT в основном потоке
        pthread_sigmask(SIG_SETMASK, &old, nullptr);

    #endif

    input_loop();

    stop = true;
    timer.join();

    // Дожидаемся завершения собственных копий
    for (int i = 0; i < 2; i++)
    {
        if (running[i])
        {
            int exit_code = 0;

            pl_wait(&child[i], &exit_code);

            running[i] = false;
        }
    }

    shared_lock();

    if (shared_data()->leader_pid == my_pid())
    {
        shared_data()->leader_pid = 0;
        shared_data()->leader_beat = 0;

        log_line("released leadership");
    }

    log_line("exit");

    shared_unlock();

    std::fclose(log_file);
    shared_close();

    return 0;
}
