/* SPDX-License-Identifier: MIT */
/* Positive control for the Android host's UDMABUF interface.  It creates a
 * sealed memfd (F_SEAL_SHRINK, no F_SEAL_WRITE) and tries UDMABUF_CREATE and
 * UDMABUF_CREATE_LIST.  The UML physmem fd needs its own test. */
#include <errno.h>
#include <fcntl.h>
#include <linux/memfd.h>
#include <linux/udmabuf.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/ioctl.h>
#include <sys/syscall.h>
#include <sys/types.h>
#include <unistd.h>

static int make_memfd(void) {
    int fd = syscall(SYS_memfd_create, "uml-gpu-udmabuf-probe",
                     MFD_CLOEXEC | MFD_ALLOW_SEALING);
    if (fd < 0) return -1;
    if (ftruncate(fd, 4096) < 0) return -1;
    if (write(fd, "x", 1) != 1) return -1;
    if (fcntl(fd, F_ADD_SEALS, F_SEAL_SHRINK) < 0) return -1;
    return fd;
}

int main(void) {
    int dev = open("/dev/udmabuf", O_RDWR | O_CLOEXEC);
    printf("UDMABUF_DEVICE_OPEN=%d errno=%d (%s)\n", dev, errno, strerror(errno));
    if (dev < 0) return 1;
    int memfd = make_memfd();
    printf("UDMABUF_MEMFD=%d errno=%d (%s)\n", memfd, errno, strerror(errno));
    if (memfd < 0) return 1;
    struct udmabuf_create create = {
        .memfd = (uint32_t)memfd, .flags = 0, .offset = 0, .size = 4096};
    errno = 0;
    int dmabuf = ioctl(dev, UDMABUF_CREATE, &create);
    int error = errno;
    printf("UDMABUF_CREATE=%d errno=%d (%s)\n", dmabuf, error, strerror(error));
    if (dmabuf >= 0) close(dmabuf);
    struct udmabuf_create_list *list = calloc(
        1, sizeof(*list) + sizeof(struct udmabuf_create_item));
    if (!list) return 1;
    list->flags = 0;
    list->count = 1;
    list->list[0] = (struct udmabuf_create_item){
        .memfd = (uint32_t)memfd, .offset = 0, .size = 4096};
    errno = 0;
    dmabuf = ioctl(dev, UDMABUF_CREATE_LIST, list);
    error = errno;
    printf("UDMABUF_CREATE_LIST=%d errno=%d (%s)\n", dmabuf, error, strerror(error));
    if (dmabuf >= 0) close(dmabuf);
    free(list);
    close(memfd);
    close(dev);
    return 0;
}
