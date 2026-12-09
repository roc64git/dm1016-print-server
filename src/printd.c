/*
 * printd —— 把 USB 打印机变成网络打印机（raw/JetDirect，TCP 9100）
 *
 * 目标平台：Android 4.4 / armv7（大麦 DM1016），静态 musl
 * 原理：箱子内核没有 usblp，所以绕过内核打印驱动，直接对 /dev/bus/usb/BBB/DDD
 *      做 usbfs：claim interface → USBDEVFS_BULK 把 TCP 收到的原始字节灌进 bulk OUT 端点。
 *      Windows 侧用厂商驱动 + “标准 TCP/IP 端口(raw 9100)”，驱动生成的打印流原样进打印机。
 */
#define _GNU_SOURCE
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include <fcntl.h>
#include <errno.h>
#include <signal.h>
#include <dirent.h>
#include <sys/ioctl.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <sys/types.h>
#include <netinet/in.h>
#include <netinet/tcp.h>
#include <arpa/inet.h>
#include <time.h>

/* ---- usbfs ioctl 定义（内核 uapi，自己抄一份，不需要内核头文件）---- */
#define USBDEVFS_CLAIMINTERFACE    _IOR('U', 15, unsigned int)
#define USBDEVFS_RELEASEINTERFACE  _IOR('U', 16, unsigned int)
#define USBDEVFS_CLEAR_HALT        _IOR('U', 21, unsigned int)
#define USBDEVFS_RESET             _IO('U', 20)
#define USBDEVFS_BULK              _IOWR('U', 2, struct usbdevfs_bulktransfer)

struct usbdevfs_bulktransfer {
    unsigned int ep;
    unsigned int len;
    unsigned int timeout; /* ms */
    void *data;
};

#define BULK_TIMEOUT_MS 30000
#define CHUNK           (64 * 1024)
#define DEFAULT_PORT    9100

/* 超时策略：连上不发数据的客户端不许占着打印机；发一半停住的也不能无限等 */
#define FIRST_BYTE_TIMEOUT_S 15   /* 建连后这么久还没收到第一个字节 → 当空连接丢掉 */
#define IDLE_TIMEOUT_S       60   /* 作业进行中，两批数据之间最长间隔 */

#define PRINTD_VERSION  "1.1.0"

struct printer {
    char node[64];      /* /dev/bus/usb/003/002 */
    unsigned ep_out;    /* 0x01 */
    unsigned ep_in;     /* 0x82, 可能为 0 */
    int iface;          /* 0 */
    int vid, pid;
};

static void logts(const char *fmt, ...) __attribute__((format(printf, 1, 2)));

#include <stdarg.h>
static void logts(const char *fmt, ...) {
    time_t t = time(NULL);
    struct tm tm;
    localtime_r(&t, &tm);
    char ts[32];
    strftime(ts, sizeof ts, "%Y-%m-%d %H:%M:%S", &tm);
    printf("[%s] ", ts);
    va_list ap;
    va_start(ap, fmt);
    vprintf(fmt, ap);
    va_end(ap);
    printf("\n");
    fflush(stdout);
}

static int read_int(const char *dir, const char *name, int base, int dflt) {
    char path[512];
    snprintf(path, sizeof path, "%s/%s", dir, name);
    FILE *f = fopen(path, "r");
    if (!f) return dflt;
    char buf[64] = {0};
    if (!fgets(buf, sizeof buf, f)) { fclose(f); return dflt; }
    fclose(f);
    return (int)strtol(buf, NULL, base);
}

static int read_str(const char *dir, const char *name, char *out, int n) {
    char path[512];
    snprintf(path, sizeof path, "%s/%s", dir, name);
    FILE *f = fopen(path, "r");
    if (!f) return -1;
    if (!fgets(out, n, f)) { fclose(f); return -1; }
    fclose(f);
    int len = strlen(out);
    while (len > 0 && (out[len - 1] == '\n' || out[len - 1] == '\r')) out[--len] = 0;
    return 0;
}

/* 扫 sysfs 找“打印类接口”（bInterfaceClass=07）的设备，返回 0 成功 */
static int find_printer(int vid_want, int pid_want, struct printer *p) {
    DIR *d = opendir("/sys/bus/usb/devices");
    if (!d) return -1;
    struct dirent *e;
    int found = -1;
    while ((e = readdir(d))) {
        if (strchr(e->d_name, ':') == NULL) continue;   /* 只要接口目录 xxx:1.0 */
        char idir[512], devdir[512];
        snprintf(idir, sizeof idir, "/sys/bus/usb/devices/%s", e->d_name);
        int cls = read_int(idir, "bInterfaceClass", 16, -1);
        if (cls != 0x07) continue;                       /* 只要 Printer class */

        /* 设备目录 = 接口目录去掉 ":1.0" */
        snprintf(devdir, sizeof devdir, "%s", idir);
        char *colon = strrchr(devdir, ':');
        if (colon) *colon = 0;

        int vid = read_int(devdir, "idVendor", 16, 0);
        int pid = read_int(devdir, "idProduct", 16, 0);
        if (vid_want > 0 && vid != vid_want) continue;
        if (pid_want > 0 && pid != pid_want) continue;

        int bus = read_int(devdir, "busnum", 10, 0);
        int dev = read_int(devdir, "devnum", 10, 0);
        if (bus <= 0 || dev <= 0) continue;

        p->vid = vid; p->pid = pid;
        snprintf(p->node, sizeof p->node, "/dev/bus/usb/%03d/%03d", bus, dev);
        p->iface = read_int(idir, "bInterfaceNumber", 16, 0);

        /* 端点：从接口目录里 ep_xx 读 bEndpointAddress / bmAttributes */
        p->ep_out = 0; p->ep_in = 0;
        DIR *id = opendir(idir);
        if (id) {
            struct dirent *ee;
            while ((ee = readdir(id))) {
                if (strncmp(ee->d_name, "ep_", 3) != 0) continue;
                char edir[600];
                snprintf(edir, sizeof edir, "%s/%s", idir, ee->d_name);
                int addr = read_int(edir, "bEndpointAddress", 16, -1);
                int attr = read_int(edir, "bmAttributes", 16, -1);
                if (addr < 0 || attr < 0) continue;
                if ((attr & 0x03) != 0x02) continue;          /* 只取 bulk */
                if (addr & 0x80) { if (!p->ep_in) p->ep_in = addr; }
                else             { if (!p->ep_out) p->ep_out = addr; }
            }
            closedir(id);
        }
        if (!p->ep_out) continue;
        found = 0;
        break;
    }
    closedir(d);
    return found;
}

static int usb_open_claim(struct printer *p, int *out_iface) {
    int fd = open(p->node, O_RDWR);
    if (fd < 0) return -1;
    unsigned int iface = p->iface;
    if (ioctl(fd, USBDEVFS_CLAIMINTERFACE, &iface) < 0) {
        if (errno != EBUSY) { close(fd); return -2; }
        /* 已被别人占着：先 release 再 claim */
        ioctl(fd, USBDEVFS_RELEASEINTERFACE, &iface);
        if (ioctl(fd, USBDEVFS_CLAIMINTERFACE, &iface) < 0) { close(fd); return -2; }
    }
    *out_iface = (int)iface;
    return fd;
}

/* 把 len 字节送进 bulk OUT；返回实际写入字节数 */
static int usb_write(int fd, struct printer *p, const unsigned char *buf, int len) {
    int done = 0;
    while (done < len) {
        struct usbdevfs_bulktransfer t;
        t.ep = p->ep_out;
        t.len = (unsigned)(len - done);
        t.timeout = BULK_TIMEOUT_MS;
        t.data = (void *)(buf + done);
        int n = ioctl(fd, USBDEVFS_BULK, &t);
        if (n < 0) {
            if (errno == EINTR) continue;
            if (errno == EPIPE || errno == EILSEQ || errno == EPROTO) {
                /* stall：清 halt 再重试一次 */
                unsigned int ep = p->ep_out;
                ioctl(fd, USBDEVFS_CLEAR_HALT, &ep);
                logts("USB stall on ep 0x%02x, cleared", p->ep_out);
                continue;
            }
            return done > 0 ? done : -errno;
        }
        done += n;
    }
    return done;
}

/* 后台把 IN 端点（打印机回传状态）读掉，免得设备侧缓冲塞满阻塞 */
static void *drain_in(void *arg) {
    struct { int fd; struct printer *p; } *a = arg;
    unsigned char tmp[512];
    while (1) {
        struct usbdevfs_bulktransfer t;
        t.ep = a->p->ep_in;
        t.len = sizeof tmp;
        t.timeout = 1000;
        t.data = tmp;
        int n = ioctl(a->fd, USBDEVFS_BULK, &t);
        if (n < 0 && (errno == EPIPE || errno == EILSEQ)) {
            unsigned int ep = a->p->ep_in;
            ioctl(a->fd, USBDEVFS_CLEAR_HALT, &ep);
        }
    }
    return NULL;
}

static int serve_one(int cfd, struct printer *p, const char *peer) {
    /* 1) 先等第一个字节再占打印机：空连接（spooler 渲染失败、连上就关）不碰 USB */
    unsigned char *buf = malloc(CHUNK);
    if (!buf) return -1;

    struct timeval tv;
    tv.tv_sec = FIRST_BYTE_TIMEOUT_S; tv.tv_usec = 0;
    setsockopt(cfd, SOL_SOCKET, SO_RCVTIMEO, &tv, sizeof tv);

    ssize_t n;
    for (;;) {
        n = recv(cfd, buf, CHUNK, 0);
        if (n < 0 && errno == EINTR) continue;
        break;
    }
    if (n == 0) {
        logts("empty connection from %s (closed without data)", peer);
        free(buf);
        return 0;
    }
    if (n < 0) {
        int e = errno;
        if (e == EAGAIN || e == EWOULDBLOCK) {
            logts("empty connection from %s (no data in %ds, dropped)", peer, FIRST_BYTE_TIMEOUT_S);
            free(buf);
            return 0;
        }
        logts("recv error from %s: %s", peer, strerror(e));
        free(buf);
        return -1;
    }

    /* 2) 确实有数据，才去要打印机 */
    int fd = usb_open_claim(p, &p->iface);
    if (fd < 0) {
        logts("open/claim %s failed: %s", p->node, strerror(errno));
        free(buf);
        return -1;
    }

    struct timespec t0, t1;
    clock_gettime(CLOCK_MONOTONIC, &t0);
    logts("job start: %s from %s iface=%d ep_out=0x%02x ep_in=0x%02x (%04x:%04x)",
          p->node, peer, p->iface, p->ep_out, p->ep_in, p->vid, p->pid);

    long total = 0;
    int rc = 0;
    for (;;) {
        int w = usb_write(fd, p, buf, (int)n);
        if (w < 0) {
            logts("usb write failed at %ld: %s", total, strerror(-w));
            rc = -1;
            break;
        }
        total += w;
        if (w != n) {
            logts("short write: %d/%zd at %ld", w, n, total);
        }

        /* 后续收包用空闲超时，避免客户端卡住时把服务无限期占着 */
        tv.tv_sec = IDLE_TIMEOUT_S; tv.tv_usec = 0;
        setsockopt(cfd, SOL_SOCKET, SO_RCVTIMEO, &tv, sizeof tv);

        for (;;) {
            n = recv(cfd, buf, CHUNK, 0);
            if (n < 0 && errno == EINTR) continue;
            break;
        }
        if (n == 0) break;                              /* 客户端收工 */
        if (n < 0) {
            if (errno == EAGAIN || errno == EWOULDBLOCK) {
                logts("idle %ds, job aborted at %ld bytes", IDLE_TIMEOUT_S, total);
                rc = -2;
            } else {
                logts("recv error from %s: %s", peer, strerror(errno));
                rc = -1;
            }
            break;
        }
    }

    clock_gettime(CLOCK_MONOTONIC, &t1);
    double secs = (double)(t1.tv_sec - t0.tv_sec) + (double)(t1.tv_nsec - t0.tv_nsec) / 1e9;

    free(buf);
    unsigned int iface = p->iface;
    ioctl(fd, USBDEVFS_RELEASEINTERFACE, &iface);
    close(fd);
    logts("job done: %ld bytes, rc=%d, %.1fs", total, rc, secs);
    return rc;
}

static void usage(void) {
    printf("printd - USB printer -> TCP raw print server\n"
           "  -p PORT       监听端口 (默认 9100)\n"
           "  -v VENDOR     USB 厂商号(hex)，0=不限\n"
           "  -d PRODUCT    USB 产品号(hex)，0=不限\n"
           "  -l           只列出找到的打印机设备后退出\n"
           "  -f           前台运行(默认也是前台，给 init 脚本用)\n");
}

int main(int argc, char **argv) {
    int port = DEFAULT_PORT, vid = 0, pid = 0, list_only = 0;
    int c;
    while ((c = getopt(argc, argv, "p:v:d:lfh")) != -1) {
        switch (c) {
            case 'p': port = atoi(optarg); break;
            case 'v': vid = (int)strtol(optarg, NULL, 16); break;
            case 'd': pid = (int)strtol(optarg, NULL, 16); break;
            case 'l': list_only = 1; break;
            default: usage(); return 1;
        }
    }

    struct printer p;
    memset(&p, 0, sizeof p);
    logts("printd %s starting (first-byte timeout %ds, idle timeout %ds)",
          PRINTD_VERSION, FIRST_BYTE_TIMEOUT_S, IDLE_TIMEOUT_S);
    if (find_printer(vid, pid, &p) != 0) {
        logts("no printer-class USB device found (vid=%04x pid=%04x)", vid, pid);
        return 2;
    }
    logts("printer: %04x:%04x at %s iface=%d ep_out=0x%02x ep_in=0x%02x",
          p.vid, p.pid, p.node, p.iface, p.ep_out, p.ep_in);
    if (list_only) return 0;

    signal(SIGPIPE, SIG_IGN);

    int lfd = socket(AF_INET, SOCK_STREAM, 0);
    if (lfd < 0) { logts("socket: %s", strerror(errno)); return 1; }
    int on = 1;
    setsockopt(lfd, SOL_SOCKET, SO_REUSEADDR, &on, sizeof on);
    struct sockaddr_in sa;
    memset(&sa, 0, sizeof sa);
    sa.sin_family = AF_INET;
    sa.sin_addr.s_addr = htonl(INADDR_ANY);
    sa.sin_port = htons(port);
    if (bind(lfd, (struct sockaddr *)&sa, sizeof sa) < 0) {
        logts("bind %d: %s", port, strerror(errno));
        return 1;
    }
    listen(lfd, 8);
    logts("listening on 0.0.0.0:%d (raw/JetDirect)", port);

    for (;;) {
        struct sockaddr_in ca;
        unsigned cl = sizeof ca;
        int cfd = accept(lfd, (struct sockaddr *)&ca, &cl);
        if (cfd < 0) { if (errno == EINTR) continue; logts("accept: %s", strerror(errno)); continue; }
        char ip[INET_ADDRSTRLEN] = "?";
        inet_ntop(AF_INET, &ca.sin_addr, ip, sizeof ip);
        logts("connection from %s:%d", ip, ntohs(ca.sin_port));

        int nd = 1;
        setsockopt(cfd, IPPROTO_TCP, TCP_NODELAY, &nd, sizeof nd);

        serve_one(cfd, &p, ip);
        close(cfd);
        /* 打完一份可能重新枚举，重新找一遍 */
        memset(&p, 0, sizeof p);
        if (find_printer(vid, pid, &p) != 0) {
            logts("printer disappeared, waiting for replug");
            while (find_printer(vid, pid, &p) != 0) usleep(500000);
            logts("printer back at %s", p.node);
        }
    }
    return 0;
}
