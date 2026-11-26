// The read-only, private file mappings runtime/switch/compat/sys/mman.h
// declares: the bytes read into the heap.
#include "compat/sys/mman.h"

#include <cstdlib>
#include <unistd.h>

extern "C" void* aw_nx_mmap(void*, size_t length, int, int, int descriptor, off_t offset)
{
    if (length == 0) return MAP_FAILED;
    auto* bytes = static_cast<unsigned char*>(std::malloc(length));
    if (!bytes) return MAP_FAILED;
    if (lseek(descriptor, offset, SEEK_SET) != offset)
    {
        std::free(bytes);
        return MAP_FAILED;
    }
    for (size_t done = 0; done < length;)
    {
        const ssize_t got = read(descriptor, bytes + done, length - done);
        if (got <= 0)
        {
            std::free(bytes);
            return MAP_FAILED;
        }
        done += size_t(got);
    }
    return bytes;
}

extern "C" int aw_nx_munmap(void* address, size_t)
{
    std::free(address);
    return 0;
}
