/* usbprobe: 验证 usbfs 在这台盒子上能不能 claim + bulk 收发
 * 用法: usbprobe <devnode> <iface> <ep_out_hex> <ep_in_hex>
 * 不带参数时自动找第一个 bulk 接口。对 U 盘会发 SCSI INQUIRY 并把返回前 36 字节打出来。
 */
#define _GNU_SOURCE
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include <fcntl.h>
#include <errno.h>
#include <dirent.h>
#include <sys/ioctl.h>

#define USBDEVFS_CLAIMINTERFACE    _IOR('U', 15, unsigned int)
#define USBDEVFS_RELEASEINTERFACE  _IOR('U', 16, unsigned int)
#define USBDEVFS_BULK              _IOWR('U', 2, struct usbdevfs_bulktransfer)
struct usbdevfs_bulktransfer { unsigned int ep, len, timeout; void *data; };

static int rd(const char *dir, const char *n, int base) {
    char p[512]; snprintf(p, sizeof p, "%s/%s", dir, n);
    FILE *f = fopen(p, "r"); if (!f) return -1;
    char b[64] = {0}; if (!fgets(b, sizeof b, f)) { fclose(f); return -1; }
    fclose(f); return (int)strtol(b, NULL, base);
}

int main(int argc, char **argv) {
    char node[64] = {0}; int iface = 0, ep_out = 0, ep_in = 0;
    if (argc >= 5) {
        snprintf(node, sizeof node, "%s", argv[1]);
        iface = atoi(argv[2]);
        ep_out = (int)strtol(argv[3], NULL, 16);
        ep_in  = (int)strtol(argv[4], NULL, 16);
    } else {
        DIR *d = opendir("/sys/bus/usb/devices"); if (!d) { puts("no sysfs"); return 1; }
        struct dirent *e;
        while ((e = readdir(d))) {
            if (!strchr(e->d_name, ':')) continue;
            char idir[512], ddir[512];
            snprintf(idir, sizeof idir, "/sys/bus/usb/devices/%s", e->d_name);
            snprintf(ddir, sizeof ddir, "%s", idir);
            char *c = strrchr(ddir, ':'); if (c) *c = 0;
            int bus = rd(ddir, "busnum", 10), dev = rd(ddir, "devnum", 10);
            if (bus <= 0 || dev <= 0) continue;
            snprintf(node, sizeof node, "/dev/bus/usb/%03d/%03d", bus, dev);
            iface = rd(idir, "bInterfaceNumber", 16);
            if (iface < 0) iface = atoi(strrchr(e->d_name, ':') + 1);
            DIR *id = opendir(idir); if (!id) continue;
            struct dirent *ee;
            while ((ee = readdir(id))) {
                if (strncmp(ee->d_name, "ep_", 3)) continue;
                char edir[600]; snprintf(edir, sizeof edir, "%s/%s", idir, ee->d_name);
                int a = rd(edir, "bEndpointAddress", 16), at = rd(edir, "bmAttributes", 16);
                if (a < 0 || at < 0 || (at & 3) != 2) continue;
                if (a & 0x80) { if (!ep_in) ep_in = a; } else { if (!ep_out) ep_out = a; }
            }
            closedir(id);
            if (ep_out) break;
        }
        closedir(d);
    }
    printf("node=%s iface=%d ep_out=0x%02x ep_in=0x%02x\n", node, iface, ep_out, ep_in);
    int fd = open(node, O_RDWR);
    if (fd < 0) { printf("open: %s\n", strerror(errno)); return 1; }
    unsigned int i = iface;
    if (ioctl(fd, USBDEVFS_CLAIMINTERFACE, &i) < 0) {
        printf("claim: %s (errno=%d)\n", strerror(errno), errno);
        if (errno != EBUSY) return 2;
    } else printf("claim ok\n");

    unsigned char cdb[6] = {0x12, 0, 0, 0, 36, 0}; /* INQUIRY */
    unsigned char buf[128]; memset(buf, 0, sizeof buf);
    struct usbdevfs_bulktransfer t = { ep_out, sizeof cdb, 3000, cdb };
    int n = ioctl(fd, USBDEVFS_BULK, &t);
    printf("bulk OUT cdb -> %d (%s)\n", n, n < 0 ? strerror(errno) : "ok");
    memset(buf, 0, sizeof buf);
    t.ep = ep_in; t.len = 36; t.data = buf; t.timeout = 3000;
    n = ioctl(fd, USBDEVFS_BULK, &t);
    printf("bulk IN -> %d (%s)\n", n, n < 0 ? strerror(errno) : "ok");
    if (n > 0) {
        printf("raw: "); for (int k = 0; k < n; k++) printf("%02x ", buf[k]); printf("\n");
        printf("vendor='%s' product='%s'\n", buf + 8, buf + 16);
    }
    ioctl(fd, USBDEVFS_RELEASEINTERFACE, &i);
    close(fd);
    return n > 0 ? 0 : 3;
}
