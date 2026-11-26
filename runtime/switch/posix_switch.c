// POSIX calls the shared runtime uses that devkitA64's newlib leaves out.
#include <switch.h>
#include <sys/iosupport.h>
#include <errno.h>
#include <malloc.h>
#include <pthread.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

// What libnx's fs_dev.c keeps for each open file: the FS service's file comes
// first, and it is all a positional read needs.
typedef struct
{
    FsFile file;
} FsdevFileHead;

static FsFile* FsdevFile(int fd)
{
    __handle* handle = __get_handle(fd);
    if (!handle || !handle->fileStruct) return NULL;
    // Every fsdev mount (sdmc:, romfs-on-fs, ...) has the same read function.
    const devoptab_t* sdmc = GetDeviceOpTab("sdmc");
    const devoptab_t* device = devoptab_list[handle->device];
    if (!sdmc || !device || device->read_r != sdmc->read_r) return NULL;
    return &((FsdevFileHead*)handle->fileStruct)->file;
}

// The FS service takes the buffer as an IPC mapping, which some memory -- the
// guest's views of its own pages -- may not allow; those reads go through here.
static ssize_t BouncedRead(FsFile* file, char* out, size_t count, s64 offset)
{
    enum { kBounce = 1 << 20 };
    char* bounce = memalign(0x1000, kBounce);
    if (!bounce) { errno = ENOMEM; return -1; }
    size_t done = 0;
    while (done < count)
    {
        const size_t want = count - done < kBounce ? count - done : kBounce;
        u64 got = 0;
        if (R_FAILED(fsFileRead(file, offset + (s64)done, bounce, want, FsReadOption_None, &got)))
        {
            free(bounce);
            if (done) return (ssize_t)done;
            errno = EIO;
            return -1;
        }
        memcpy(out + done, bounce, got);
        done += got;
        if (got < want) break;
    }
    free(bounce);
    return (ssize_t)done;
}

static pthread_mutex_t g_seekLock = PTHREAD_MUTEX_INITIALIZER;

// At a position, leaving the descriptor's own alone: kernel/volume.cpp lets
// several threads read one descriptor at once.
ssize_t pread(int fd, void* buf, size_t count, off_t offset)
{
    if (offset < 0) { errno = EINVAL; return -1; }
    if (!count) return 0;
    FsFile* file = FsdevFile(fd);
    if (file)
    {
        u64 got = 0;
        if (R_SUCCEEDED(fsFileRead(file, (s64)offset, buf, count, FsReadOption_None, &got))) return (ssize_t)got;
        return BouncedRead(file, buf, count, (s64)offset);
    }
    // Another device's descriptor: one reader at a time around its offset.
    pthread_mutex_lock(&g_seekLock);
    ssize_t got = -1;
    const off_t was = lseek(fd, 0, SEEK_CUR);
    if (was >= 0 && lseek(fd, offset, SEEK_SET) >= 0)
    {
        got = read(fd, buf, count);
        lseek(fd, was, SEEK_SET);
    }
    pthread_mutex_unlock(&g_seekLock);
    return got;
}
