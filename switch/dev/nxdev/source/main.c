// nxdev: Switch-side dev helper. Prints system info, then serves a small TCP
// command protocol on port 5555 for file transfer, listing, reboot and chainload.
#include <switch.h>
#include <stdio.h>
#include <stdlib.h>
#include <stdarg.h>
#include <string.h>
#include <errno.h>
#include <dirent.h>
#include <unistd.h>
#include <fcntl.h>
#include <sys/stat.h>
#include <sys/statvfs.h>
#include <sys/socket.h>
#include <netinet/in.h>
#include <netinet/tcp.h>
#include <arpa/inet.h>

#define PORT 5555
#define BUFSZ (1024 * 1024)

static char g_io[BUFSZ];
static bool g_quit;
static char g_next[FS_MAX_PATH];
static char g_next_args[1024];

static const SocketInitConfig s_sockcfg = {
    .tcp_tx_buf_size = 0x40000,
    .tcp_rx_buf_size = 0x80000,
    .tcp_tx_buf_max_size = 0x200000,
    .tcp_rx_buf_max_size = 0x400000,
    .udp_tx_buf_size = 0x2400,
    .udp_rx_buf_size = 0xA500,
    .sb_efficiency = 8,
    .num_bsd_sessions = 3,
    .bsd_service_type = BsdServiceType_User,
};

static int sendall(int fd, const void *p, size_t n) {
    const char *c = (const char *)p;
    while (n) {
        ssize_t w = send(fd, c, n, 0);
        if (w <= 0) return -1;
        c += w; n -= (size_t)w;
    }
    return 0;
}

static int sendf(int fd, const char *fmt, ...) {
    char b[2048];
    va_list ap; va_start(ap, fmt);
    int n = vsnprintf(b, sizeof b, fmt, ap);
    va_end(ap);
    if (n < 0) return -1;
    if (n > (int)sizeof b - 1) n = sizeof b - 1;
    if (fd == STDOUT_FILENO) { fwrite(b, 1, (size_t)n, stdout); return 0; }
    return sendall(fd, b, (size_t)n);
}

static int recvline(int fd, char *b, size_t cap) {
    size_t i = 0;
    while (i + 1 < cap) {
        char ch;
        ssize_t r = recv(fd, &ch, 1, 0);
        if (r <= 0) return -1;
        if (ch == '\n') break;
        if (ch != '\r') b[i++] = ch;
    }
    b[i] = 0;
    return (int)i;
}

static void mkdirs(const char *path) {
    char tmp[FS_MAX_PATH];
    snprintf(tmp, sizeof tmp, "%s", path);
    char *start = strstr(tmp, ":/");
    for (char *p = start ? start + 2 : tmp; *p; p++) {
        if (*p == '/') { *p = 0; mkdir(tmp, 0777); *p = '/'; }
    }
}

static int rm_rf(const char *path) {
    struct stat st;
    if (lstat(path, &st) != 0) return -1;
    if (S_ISDIR(st.st_mode)) {
        DIR *d = opendir(path);
        if (d) {
            struct dirent *e;
            char sub[FS_MAX_PATH];
            while ((e = readdir(d))) {
                if (!strcmp(e->d_name, ".") || !strcmp(e->d_name, "..")) continue;
                snprintf(sub, sizeof sub, "%s/%s", path, e->d_name);
                rm_rf(sub);
            }
            closedir(d);
        }
        return rmdir(path);
    }
    return unlink(path);
}

static void disable_sleep(int fd) {
    // Per-process: keep the console awake while this program runs.
    appletSetAutoSleepDisabled(true);
    appletSetMediaPlaybackState(true);
    appletSetIdleTimeDetectionExtension(AppletIdleTimeDetectionExtension_ExtendedUnsafe);
    // System-wide: auto-sleep plans to Never for handheld and TV.
    SetSysSleepSettings ss;
    if (R_SUCCEEDED(setsysGetSleepSettings(&ss))) {
        sendf(fd, "sleep settings were: flags=%u handheld=%d console=%d\n",
              ss.flags, ss.handheld_sleep_plan, ss.console_sleep_plan);
        ss.handheld_sleep_plan = SetSysHandheldSleepPlan_Never;
        ss.console_sleep_plan = SetSysConsoleSleepPlan_Never;
        Result rc = setsysSetSleepSettings(&ss);
        sendf(fd, "sleep settings -> Never: %s (0x%x)\n", R_SUCCEEDED(rc) ? "ok" : "failed", rc);
    }
}

static void sysinfo(int fd) {
    SetSysFirmwareVersion fw;
    if (R_SUCCEEDED(setsysGetFirmwareVersion(&fw)))
        sendf(fd, "firmware: %s (%u.%u.%u)\n", fw.display_version, fw.major, fw.minor, fw.micro);
    u64 ams = 0;
    if (R_SUCCEEDED(splGetConfig((SplConfigItem)65000, &ams)))
        sendf(fd, "atmosphere: %u.%u.%u (target fw %u.%u.%u)\n",
              (unsigned)((ams >> 56) & 0xff), (unsigned)((ams >> 48) & 0xff), (unsigned)((ams >> 40) & 0xff),
              (unsigned)((ams >> 24) & 0xff), (unsigned)((ams >> 16) & 0xff), (unsigned)((ams >> 8) & 0xff));
    u64 emummc = 0;
    if (R_SUCCEEDED(splGetConfig((SplConfigItem)65007, &emummc)))
        sendf(fd, "exosphere is_emummc: %llu\n", (unsigned long long)emummc);
    u64 hw = 0;
    if (R_SUCCEEDED(splGetConfig(SplConfigItem_HardwareType, &hw)))
        sendf(fd, "hardware type: %llu (0=Icosa 1=Copper 2=Hoag 3=Iowa 4=Calcio 5=Aula/OLED)\n", (unsigned long long)hw);
    sendf(fd, "applet type: %d (0=Application/full memory, else applet)\n", (int)appletGetAppletType());
    u64 tot = 0, used = 0;
    svcGetInfo(&tot, InfoType_TotalMemorySize, CUR_PROCESS_HANDLE, 0);
    svcGetInfo(&used, InfoType_UsedMemorySize, CUR_PROCESS_HANDLE, 0);
    sendf(fd, "process memory: total %llu MB, used %llu MB\n", (unsigned long long)(tot >> 20), (unsigned long long)(used >> 20));
    struct statvfs sv;
    if (statvfs("sdmc:/", &sv) == 0) {
        unsigned long long bs = sv.f_frsize ? sv.f_frsize : sv.f_bsize;
        sendf(fd, "sdmc: total %llu MB, free %llu MB\n",
              (unsigned long long)(sv.f_blocks * bs >> 20), (unsigned long long)(sv.f_bavail * bs >> 20));
    }
    char ip[32];
    u32 a = gethostid();
    inet_ntop(AF_INET, &a, ip, sizeof ip);
    sendf(fd, "ip: %s port %d\n", ip, PORT);
}

static void cmd_list(int fd, const char *path) {
    DIR *d = opendir(path);
    if (!d) { sendf(fd, "ERR %d %s\nEND\n", errno, strerror(errno)); return; }
    struct dirent *e;
    char sub[FS_MAX_PATH];
    while ((e = readdir(d))) {
        if (!strcmp(e->d_name, ".") || !strcmp(e->d_name, "..")) continue;
        snprintf(sub, sizeof sub, "%s/%s", path, e->d_name);
        struct stat st;
        if (stat(sub, &st) == 0)
            sendf(fd, "%c %12lld %s\n", S_ISDIR(st.st_mode) ? 'd' : 'f', (long long)st.st_size, e->d_name);
        else
            sendf(fd, "? %12d %s\n", 0, e->d_name);
    }
    closedir(d);
    sendf(fd, "END\n");
}

// The file from `offset` on, which must be where it ends now: a transfer cut
// short resumes rather than starting again. Offset 0 makes a new file.
static int cmd_put(int fd, const char *path, long long size, long long offset) {
    mkdirs(path);
    FILE *f = fopen(path, offset ? "r+b" : "wb");
    if (!f) { sendf(fd, "ERR %d %s\n", errno, strerror(errno)); return 0; }
    if (offset) {
        fseek(f, 0, SEEK_END);
        long long have = ftell(f);
        if (have != offset || fseek(f, offset, SEEK_SET)) {
            fclose(f);
            sendf(fd, "ERR the file is %lld bytes, not %lld\n", have, offset);
            return 0;
        }
    }
    setvbuf(f, NULL, _IONBF, 0);
    sendf(fd, "READY\n");
    long long left = size;
    int ok = 1;
    while (left > 0) {
        size_t want = left > BUFSZ ? BUFSZ : (size_t)left;
        size_t got = 0;
        while (got < want) {
            ssize_t r = recv(fd, g_io + got, want - got, 0);
            if (r <= 0) { ok = 0; break; }
            got += (size_t)r;
        }
        if (!ok) break;
        if (fwrite(g_io, 1, got, f) != got) { ok = 0; break; }
        left -= (long long)got;
    }
    fclose(f);
    if (ok) { sendf(fd, "OK %lld\n", size); return 0; }
    // The peer may still be sending this file: whatever follows is not a
    // command, so the connection ends here rather than reading it as ones.
    sendf(fd, "ERR write/recv failed at %lld\n", size - left);
    return -1;
}

static void cmd_get(int fd, const char *path) {
    FILE *f = fopen(path, "rb");
    if (!f) { sendf(fd, "ERR %d %s\n", errno, strerror(errno)); return; }
    fseek(f, 0, SEEK_END);
    long long sz = ftell(f);
    fseek(f, 0, SEEK_SET);
    sendf(fd, "SIZE %lld\n", sz);
    size_t n;
    while ((n = fread(g_io, 1, BUFSZ, f)) > 0)
        if (sendall(fd, g_io, n)) break;
    fclose(f);
}

static void handle(int fd) {
    char line[FS_MAX_PATH + 64];
    int one = 1;
    setsockopt(fd, IPPROTO_TCP, TCP_NODELAY, &one, sizeof one);
    while (recvline(fd, line, sizeof line) >= 0) {
        char *arg = strchr(line, ' ');
        if (arg) *arg++ = 0; else arg = (char *)"";
        printf("> %s %s\n", line, arg);
        consoleUpdate(NULL);
        if (!strcmp(line, "INFO")) { sysinfo(fd); sendf(fd, "END\n"); }
        else if (!strcmp(line, "NOSLEEP")) { disable_sleep(fd); sendf(fd, "END\n"); }
        else if (!strcmp(line, "LIST")) cmd_list(fd, *arg ? arg : "sdmc:/");
        else if (!strcmp(line, "PUT")) {
            char *p = strchr(arg, ' ');
            if (!p) { sendf(fd, "ERR usage: PUT <size> <path>\n"); continue; }
            *p++ = 0;
            if (cmd_put(fd, p, atoll(arg), 0)) return;
        }
        else if (!strcmp(line, "APPEND")) {
            // APPEND <offset> <size> <path>: `size` more bytes after `offset`.
            char *s = strchr(arg, ' ');
            char *p = s ? strchr(s + 1, ' ') : NULL;
            if (!p) { sendf(fd, "ERR usage: APPEND <offset> <size> <path>\n"); continue; }
            *s++ = 0; *p++ = 0;
            if (cmd_put(fd, p, atoll(s), atoll(arg))) return;
        }
        else if (!strcmp(line, "GET")) cmd_get(fd, arg);
        else if (!strcmp(line, "DEL")) { int r = rm_rf(arg); sendf(fd, r ? "ERR %d\n" : "OK\n", errno); }
        else if (!strcmp(line, "MKDIR")) { mkdirs(arg); int r = mkdir(arg, 0777); sendf(fd, (r && errno != EEXIST) ? "ERR %d\n" : "OK\n", errno); }
        else if (!strcmp(line, "MOVE")) {
            char *p = strchr(arg, ' ');
            if (!p) { sendf(fd, "ERR usage: MOVE <from> <to>\n"); continue; }
            *p++ = 0; mkdirs(p);
            int r = rename(arg, p);
            sendf(fd, r ? "ERR %d\n" : "OK\n", errno);
        }
        else if (!strcmp(line, "LAUNCH")) {
            char *p = strchr(arg, ' ');
            if (p) *p++ = 0;
            snprintf(g_next, sizeof g_next, "%s", arg);
            snprintf(g_next_args, sizeof g_next_args, "%s%s%s", arg, p ? " " : "", p ? p : "");
            sendf(fd, "OK launching %s\n", g_next);
            g_quit = true;
            return;
        }
        else if (!strcmp(line, "REBOOT")) {
            sendf(fd, "OK rebooting\n");
            spsmInitialize();
            spsmShutdown(true);
        }
        else if (!strcmp(line, "QUIT")) { sendf(fd, "OK\n"); g_quit = true; return; }
        else if (!strcmp(line, "BYE")) { sendf(fd, "OK\n"); return; }
        else { sendf(fd, "ERR unknown command\n"); return; }
    }
}

static int make_listener(void) {
    int srv = socket(AF_INET, SOCK_STREAM, 0);
    if (srv < 0) return -1;
    int one = 1;
    setsockopt(srv, SOL_SOCKET, SO_REUSEADDR, &one, sizeof one);
    struct sockaddr_in sa = { .sin_family = AF_INET, .sin_port = htons(PORT), .sin_addr.s_addr = INADDR_ANY };
    if (bind(srv, (struct sockaddr *)&sa, sizeof sa) || listen(srv, 4)) {
        printf("bind/listen failed: %d\n", errno);
        close(srv);
        return -1;
    }
    fcntl(srv, F_SETFL, fcntl(srv, F_GETFL, 0) | O_NONBLOCK);
    return srv;
}

int main(int argc, char **argv) {
    consoleInit(NULL);
    padConfigureInput(1, HidNpadStyleSet_NpadStandard);
    PadState pad;
    padInitializeDefault(&pad);
    setsysInitialize();
    splInitialize();
    socketInitialize(&s_sockcfg);
    int nxl = nxlinkStdio();

    printf("nxdev - Switch dev helper (port %d)\n\n", PORT);
    disable_sleep(STDOUT_FILENO);
    sysinfo(STDOUT_FILENO);
    printf("nxlink stdio: %s\n", nxl >= 0 ? "connected" : "not connected");
    printf("\nWaiting for PC commands. Press + to exit.\n");
    consoleUpdate(NULL);

    int srv = make_listener();
    u64 frame = 0, t0 = armGetSystemTick();

    while (appletMainLoop() && !g_quit) {
        padUpdate(&pad);
        if (padGetButtonsDown(&pad) & HidNpadButton_Plus) break;
        int c = srv >= 0 ? accept(srv, NULL, NULL) : -1;
        if (c >= 0) {
            fcntl(c, F_SETFL, fcntl(c, F_GETFL, 0) & ~O_NONBLOCK);
            struct timeval tv = { .tv_sec = 120, .tv_usec = 0 };
            setsockopt(c, SOL_SOCKET, SO_RCVTIMEO, &tv, sizeof tv);
            setsockopt(c, SOL_SOCKET, SO_SNDTIMEO, &tv, sizeof tv);
            printf("client connected\n");
            consoleUpdate(NULL);
            handle(c);
            close(c);
            printf("client done\n");
        } else if (srv < 0 || (errno != EAGAIN && errno != EWOULDBLOCK)) {
            printf("listener error %d, recreating\n", errno);
            if (srv >= 0) close(srv);
            svcSleepThread(500 * 1000 * 1000);
            srv = make_listener();
        }
        // Heartbeat in the top-right corner so a frozen app is visible in screenshots.
        u64 secs = armTicksToNs(armGetSystemTick() - t0) / 1000000000ULL;
        printf("\x1b[s\x1b[1;56H[up %5llus f%7llu]\x1b[u", (unsigned long long)secs, (unsigned long long)++frame);
        consoleUpdate(NULL);
        svcSleepThread(16 * 1000 * 1000);
    }
    close(srv);
    if (g_next[0]) envSetNextLoad(g_next, g_next_args);
    socketExit();
    splExit();
    setsysExit();
    consoleExit(NULL);
    return 0;
}
