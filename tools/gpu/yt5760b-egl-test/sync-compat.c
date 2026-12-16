#include <dlfcn.h>
#include <errno.h>
#include <pthread.h>

struct sync_file_info;

static pthread_once_t sync_once = PTHREAD_ONCE_INIT;
static int (*system_wait)(int, int);
static int (*system_merge)(const char *, int, int);
static struct sync_file_info *(*system_file_info)(int);
static void (*system_file_info_free)(struct sync_file_info *);

static void load_system_sync(void)
{
    void *handle = dlopen("libsync.so", RTLD_NOW | RTLD_LOCAL);

    if (handle == NULL)
        return;

    system_wait = dlsym(handle, "sync_wait");
    system_merge = dlsym(handle, "sync_merge");
    system_file_info = dlsym(handle, "sync_file_info");
    system_file_info_free = dlsym(handle, "sync_file_info_free");
}

int sync_wait(int fd, int timeout)
{
    pthread_once(&sync_once, load_system_sync);
    if (system_wait != NULL)
        return system_wait(fd, timeout);
    errno = ENOSYS;
    return -1;
}

int sync_merge(const char *name, int first, int second)
{
    pthread_once(&sync_once, load_system_sync);
    if (system_merge != NULL)
        return system_merge(name, first, second);
    errno = ENOSYS;
    return -1;
}

struct sync_file_info *sync_file_info(int fd)
{
    pthread_once(&sync_once, load_system_sync);
    if (system_file_info != NULL && system_file_info_free != NULL)
        return system_file_info(fd);
    errno = ENOSYS;
    return NULL;
}

void sync_file_info_free(struct sync_file_info *info)
{
    pthread_once(&sync_once, load_system_sync);
    if (system_file_info_free != NULL)
        system_file_info_free(info);
}
