#include "shared.h"

#include <cstring>
#include <string>
#include <cstdlib>

#ifdef _WIN32
    #include <windows.h>
#else
    #include <fcntl.h>
    #include <sys/mman.h>
    #include <sys/stat.h>
    #include <semaphore.h>
    #include <unistd.h>
    #include <cerrno>
#endif

static constexpr uint32_t MAGIC = 0x4C414233;

static SharedData* data = nullptr;

#ifdef _WIN32
    static HANDLE mutex = nullptr;
    static HANDLE mapping = nullptr;
#else
    static sem_t* sem = SEM_FAILED;
    static std::string shm_name;
#endif

// Захват межпроцессного замка
void shared_lock()
{
#ifdef _WIN32
    DWORD result = WaitForSingleObject(mutex, INFINITE);

    if (result != WAIT_OBJECT_0 &&
        result != WAIT_ABANDONED)
    {
        std::abort();
    }
#else
    while (sem_wait(sem) == -1)
    {
        if (errno != EINTR)
            std::abort();
    }
#endif
}

// Освобождение межпроцессного замка
void shared_unlock()
{
#ifdef _WIN32
    if (!ReleaseMutex(mutex))
        std::abort();
#else
    if (sem_post(sem) == -1)
        std::abort();
#endif
}

// Создание общей памяти или подключение к ней
bool shared_open(const char* name)
{
#ifdef _WIN32
    std::string mutex_name =
        std::string("Local\\") + name + "_mutex";

    std::string mapping_name =
        std::string("Local\\") + name + "_shm";

    mutex = CreateMutexA(
        nullptr, FALSE, mutex_name.c_str()
    );

    if (mutex == nullptr)
        return false;

    shared_lock();

    mapping = CreateFileMappingA(
        INVALID_HANDLE_VALUE,
        nullptr,
        PAGE_READWRITE,
        0,
        sizeof(SharedData),
        mapping_name.c_str()
    );

    if (mapping == nullptr)
    {
        shared_unlock();
        CloseHandle(mutex);
        mutex = nullptr;
        return false;
    }

    data = static_cast<SharedData*>(
        MapViewOfFile(
            mapping,
            FILE_MAP_ALL_ACCESS,
            0, 0,
            sizeof(SharedData)
        )
    );

    if (data == nullptr)
    {
        CloseHandle(mapping);
        shared_unlock();
        CloseHandle(mutex);

        mapping = nullptr;
        mutex = nullptr;
        return false;
    }

#else
    std::string sem_name =
        std::string("/") + name + "_sem";

    shm_name =
        std::string("/") + name + "_shm";

    sem = sem_open(
        sem_name.c_str(), O_CREAT, 0600, 1
    );

    if (sem == SEM_FAILED)
        return false;

    shared_lock();

    int fd = shm_open(
        shm_name.c_str(),
        O_CREAT | O_RDWR,
        0600
    );

    if (fd == -1)
    {
        shared_unlock();
        sem_close(sem);
        sem = SEM_FAILED;
        return false;
    }

    if (ftruncate(fd, sizeof(SharedData)) == -1)
    {
        close(fd);
        shared_unlock();
        sem_close(sem);
        sem = SEM_FAILED;
        return false;
    }

    void* ptr = mmap(
        nullptr,
        sizeof(SharedData),
        PROT_READ | PROT_WRITE,
        MAP_SHARED,
        fd,
        0
    );

    close(fd);

    if (ptr == MAP_FAILED)
    {
        shared_unlock();
        sem_close(sem);
        sem = SEM_FAILED;
        return false;
    }

    data = static_cast<SharedData*>(ptr);
#endif

    // Инициализация при первом подключении
    if (data->magic != MAGIC)
    {
        std::memset(data, 0, sizeof(SharedData));
        data->magic = MAGIC;
    }

    data->attached++;

    shared_unlock();

    return true;
}

// Отключение от общей памяти
void shared_close()
{
    if (data == nullptr)
        return;

    shared_lock();

    data->attached--;

#ifdef _WIN32
    UnmapViewOfFile(data);
    CloseHandle(mapping);

    shared_unlock();
    CloseHandle(mutex);

    mapping = nullptr;
    mutex = nullptr;
#else
    if (data->attached == 0)
        shm_unlink(shm_name.c_str());

    munmap(data, sizeof(SharedData));

    shared_unlock();
    sem_close(sem);

    sem = SEM_FAILED;
#endif

    data = nullptr;
}

// Получение указателя на общую память
SharedData* shared_data()
{
    return data;
}