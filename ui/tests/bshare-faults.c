#define _GNU_SOURCE
#include <dlfcn.h>
#include <errno.h>
#include <fcntl.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

static const char *fault_dir(void) { return getenv("BSHARE_FAULT_DIR"); }

int unlink(const char *path)
{
    static int (*real_unlink)(const char *);
    if (!real_unlink) real_unlink = dlsym(RTLD_NEXT, "unlink");
    const char *dir = fault_dir();
    if (dir && strstr(path, ".race.blob.part"))
    {
        char control[512], entered[512], release[512];
        snprintf(control, sizeof(control), "%s/block", dir);
        if (access(control, F_OK) == 0)
        {
            snprintf(entered, sizeof(entered), "%s/entered", dir);
            snprintf(release, sizeof(release), "%s/release", dir);
            int fd = open(entered, O_WRONLY | O_CREAT | O_TRUNC, 0600);
            if (fd >= 0) close(fd);
            while (access(release, F_OK) != 0) usleep(1000);
            unlink(release);
            unlink(control);
        }
    }
    return real_unlink(path);
}

int rename(const char *from, const char *to)
{
    static int (*real_rename)(const char *, const char *);
    if (!real_rename) real_rename = dlsym(RTLD_NEXT, "rename");
    if (strstr(from, ".rename-fail.blob.part") && strstr(to, "rename-fail.blob"))
    {
        errno = EIO;
        return -1;
    }
    return real_rename(from, to);
}
