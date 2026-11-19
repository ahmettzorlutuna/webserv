// Linked with the objects of the server to make its memory run out on purpose: the global
// operator new counts the allocations and fails the ones the test asks for.
//
// The test (tests/tools/oom_sweep.py) and the server share three numbers in the file named
// by the environment variable OOM_CONTROL, mapped into both:
//   [0] the number of allocations so far (the test sets it back to 0);
//   [1] fail the allocation with this number, once (0: none);
//   [2] fail every allocation from this number on (0: none).
// Without OOM_CONTROL nothing ever fails.
#include <fcntl.h>
#include <sys/mman.h>
#include <unistd.h>

#include <cstddef>
#include <cstdlib>
#include <new>

namespace
{
    volatile long* g_control = NULL;
    bool           g_looked = false;

    // Mapped at the first allocation: no allocation is made here, that would be a loop.
    volatile long* control()
    {
        if (!g_looked)
        {
            g_looked = true;
            const char* path = std::getenv("OOM_CONTROL");
            const int   fd = (path != NULL) ? open(path, O_RDWR) : -1;
            if (fd != -1)
            {
                void* memory = mmap(NULL, 3 * sizeof(long), PROT_READ | PROT_WRITE, MAP_SHARED, fd, 0);
                if (memory != MAP_FAILED)
                    g_control = static_cast<volatile long*>(memory);
                close(fd);
            }
        }
        return g_control;
    }

    bool mustFail()
    {
        volatile long* numbers = control();
        if (numbers == NULL)
            return false;
        const long number = ++numbers[0];
        return number == numbers[1] || (numbers[2] != 0 && number >= numbers[2]);
    }

    void* allocate(std::size_t size)
    {
        if (mustFail())
            throw std::bad_alloc();
        void* memory = std::malloc(size != 0 ? size : 1);
        if (memory == NULL)
            throw std::bad_alloc();
        return memory;
    }
}

void* operator new(std::size_t size) throw(std::bad_alloc)
{
    return allocate(size);
}

void* operator new[](std::size_t size) throw(std::bad_alloc)
{
    return allocate(size);
}

void operator delete(void* memory) throw()
{
    std::free(memory);
}

void operator delete[](void* memory) throw()
{
    std::free(memory);
}
