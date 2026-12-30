// main.c - Playden's Home guard payload (guard.h says what it is for).
// Copyright (c) 2026 Playden contributors
// SPDX-License-Identifier: GPL-3.0-or-later
//
// Playden sends it to the payload loader on 127.0.0.1:9021 once after the console started; it then stays, also after
// Playden closes. It looks at the app in front four times a second: a game's title shell needs a second or more for its
// root grant before Wine starts, so a game sent to Playden has not read a save yet. When anything it asks the system
// fails, it does nothing and the game starts as it always did.
#include "guard.h"

#include <arpa/inet.h>
#include <dlfcn.h>
#include <errno.h>
#include <fcntl.h>
#include <netinet/in.h>
#include <poll.h>
#include <signal.h>
#include <stdarg.h>
#include <stdio.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <sys/time.h>
#include <time.h>
#include <unistd.h>

#define PLAYDEN_TITLE "FAKE77031"
#define LOOK_MS 250
#define CLOSE_WAIT_MS 15000
#define LOG_LIMIT (256 * 1024)

typedef struct {
    uint32_t size;
    uint32_t user_id;
    uint32_t app_opt;
    uint32_t pad;
    uint64_t crash_report;
    uint64_t check_flag;
} launch_params;

typedef struct {
    int type, req_id, priority, msg_id, target_id, user_id, unk1, unk2, app_id, error_num, unk3;
    char use_icon_image_uri;
    char message[1024];
    char icon_uri[1024];
    char unk[1024];
} notify_request;

int sceKernelSendNotificationRequest(int, notify_request *, size_t, int);
int sceUserServiceInitialize(void *);
int sceUserServiceGetForegroundUser(uint32_t *);
int sceLncUtilInitialize(void);
uint32_t sceLncUtilLaunchApp(const char *, const char **, launch_params *);
uint32_t sceSystemServiceLaunchApp(const char *, const char **, launch_params *);
int sceSystemServiceGetAppIdOfRunningBigApp(void);
int sceSystemServiceGetAppTitleId(int app_id, char *title_id);
int sceSystemServiceKillApp(int app_id, int how, int reason, int core_dump);

static void say(const char *format, ...)
{
    char line[256];
    struct stat info;
    va_list arguments;
    time_t now = time(NULL);
    struct tm when;
    FILE *out = fopen(GUARD_LOG_PATH, stat(GUARD_LOG_PATH, &info) == 0 && info.st_size > LOG_LIMIT ? "w" : "a");

    if (!out) return;
    va_start(arguments, format);
    vsnprintf(line, sizeof line, format, arguments);
    va_end(arguments);
    gmtime_r(&now, &when);
    fprintf(out, "%04d-%02d-%02dT%02d:%02d:%02dZ %s\n", when.tm_year + 1900, when.tm_mon + 1, when.tm_mday, when.tm_hour,
            when.tm_min, when.tm_sec, line);
    fchmod(fileno(out), 0666);
    fclose(out);
}

static int64_t now_ms(void)
{
    struct timespec t;

    clock_gettime(CLOCK_MONOTONIC, &t);
    return (int64_t)t.tv_sec * 1000 + t.tv_nsec / 1000000;
}

static uint32_t user_in_front(void)
{
    uint32_t user = GUARD_NO_USER;

    return sceUserServiceGetForegroundUser(&user) == 0 ? user : GUARD_NO_USER;
}

static uint32_t placed_user(const char *title)
{
    char path[128], text[64] = "";
    ssize_t got;
    int fd;

    snprintf(path, sizeof path, GUARD_USERS_DIR "/%s", title);
    if ((fd = open(path, O_RDONLY | O_NOFOLLOW)) < 0) return GUARD_NO_USER;
    got = read(fd, text, sizeof text - 1);
    close(fd);
    return got > 8 ? guard_title_user(text) : GUARD_NO_USER;
}

static int write_request(const char *title, uint32_t user)
{
    FILE *out;
    int ok;

    unlink(GUARD_REQUEST_PATH);
    if (!(out = fopen(GUARD_REQUEST_PATH, "wx"))) return 0;
    ok = fprintf(out, "%s %08x %lld\n", title, (unsigned)user, (long long)time(NULL)) > 0;
    fchmod(fileno(out), 0666);
    return fclose(out) == 0 && ok;
}

static void notify(const char *text)
{
    notify_request request;

    memset(&request, 0, sizeof request);
    strncpy(request.message, text, sizeof request.message - 1);
    sceKernelSendNotificationRequest(0, &request, sizeof request, 0);
}

static uint32_t open_playden(uint32_t user)
{
    launch_params params = {sizeof params, user, 0, 0, 0, 0}, fallback = {sizeof fallback, user, 0, 0, 0, 1};
    uint32_t rc = sceLncUtilLaunchApp(PLAYDEN_TITLE, NULL, &params);

    if (rc & 0x80000000u) rc = sceSystemServiceLaunchApp(PLAYDEN_TITLE, NULL, &fallback);
    return rc;
}

static void send_to_playden(int app_id, const char *title, uint32_t user)
{
    const int64_t began = now_ms();
    uint32_t rc;

    // Closed first: were Playden not to open, the game must still not run with somebody else's saves.
    rc = (uint32_t)sceSystemServiceKillApp(app_id, -1, 0, 0);
    say("title=%s set up for another PS5 user: close rc=0x%08x", title, (unsigned)rc);
    if (rc) return;
    while (sceSystemServiceGetAppIdOfRunningBigApp() == app_id && now_ms() - began < CLOSE_WAIT_MS) usleep(100000);
    if (!write_request(title, user)) say("title=%s request not written errno=%d", title, errno);
    rc = open_playden(user);
    say("title=%s open Playden rc=0x%08x after_ms=%lld", title, (unsigned)rc, (long long)(now_ms() - began));
    if (rc & 0x80000000u) notify("This game is set up for another PS5 user. Open Playden and start it from there.");
}

// A title that found out by itself that it is set up for somebody else (the console restarted, and no guard ran) left a
// request, sent this payload and ends: Playden opens in its place. Playden removes the request as it starts.
static void go_on_for_title(void)
{
    const int64_t began = now_ms();
    char text[64] = "", title[10], running[32];
    uint32_t user, rc;
    ssize_t got;
    int app_id, fd = open(GUARD_REQUEST_PATH, O_RDONLY | O_NOFOLLOW);

    if (fd < 0) return;
    got = read(fd, text, sizeof text - 1);
    close(fd);
    if (got <= 0 || (user = guard_request(text, (int64_t)time(NULL), title)) == GUARD_NO_USER) return;
    while ((app_id = sceSystemServiceGetAppIdOfRunningBigApp()) > 0 && now_ms() - began < CLOSE_WAIT_MS) {
        memset(running, 0, sizeof running);
        if (sceSystemServiceGetAppTitleId(app_id, running) != 0 || strcmp(running, title)) return;  // something else runs
        usleep(100000);
    }
    rc = open_playden(user);
    say("title=%s asked by itself: open Playden rc=0x%08x after_ms=%lld", title, (unsigned)rc, (long long)(now_ms() - began));
    if (rc & 0x80000000u) notify("This game is set up for another PS5 user. Open Playden and start it from there.");
}

// Whether this PS5 user wants Playden opened when a game closes.
static int after_game(uint32_t user)
{
    char path[128];

    if (user == GUARD_NO_USER || user == GUARD_NOBODY) return 0;
    snprintf(path, sizeof path, GUARD_AFTER_GAME_DIR "/%08x", (unsigned)user);
    return access(path, F_OK) == 0;
}

static void look(struct guard_state *state)
{
    const int app_id = sceSystemServiceGetAppIdOfRunningBigApp();
    char title[32] = "";
    uint32_t placed, user;

    if (guard_game_closed(state, app_id, now_ms())) {
        user = user_in_front();
        if (after_game(user)) {
            uint32_t rc;
            FILE *out;

            unlink(GUARD_AFTER_GAME_START_PATH);
            if ((out = fopen(GUARD_AFTER_GAME_START_PATH, "wx"))) {
                fprintf(out, "%08x %lld\n", (unsigned)user, (long long)time(NULL));
                fchmod(fileno(out), 0666);
                fclose(out);
            }
            rc = open_playden(user);

            say("game closed: open Playden rc=0x%08x", (unsigned)rc);
        }
    }
    if (!guard_new_app(state, app_id)) return;
    if (sceSystemServiceGetAppTitleId(app_id, title) != 0) return;
    title[sizeof title - 1] = '\0';
    if (!guard_game_title(title)) return;
    placed = placed_user(title);
    user = user_in_front();
    if (guard_redirect(title, placed, user)) {
        send_to_playden(app_id, title, user);
        return;
    }
    state->game_id = app_id;
    state->gone_ms = 0;
}

static int listen_here(void)
{
    struct sockaddr_in address;
    const int fd = socket(AF_INET, SOCK_STREAM, 0), one = 1;

    if (fd < 0) return -1;
    memset(&address, 0, sizeof address);
    address.sin_family = AF_INET;
    address.sin_port = htons(GUARD_PORT);
    address.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
    setsockopt(fd, SOL_SOCKET, SO_REUSEADDR, &one, sizeof one);
    if (bind(fd, (struct sockaddr *)&address, sizeof address) != 0 || listen(fd, 4) != 0) {
        close(fd);
        return -1;
    }
    return fd;
}

static void console_model(char out[64])
{
    // The system says nothing about the length; its names are short ones.
    static char name[1024];
    // Looked up, not imported: were a system to lack it, the guard would not start at all.
    int (*const model_name)(char *) = (int (*)(char *))(uintptr_t)dlsym(RTLD_DEFAULT, "sceKernelGetHwModelName");
    size_t at = 0;

    memset(name, 0, sizeof name);
    if (!model_name || model_name(name) != 0) name[0] = '\0';
    for (; at < 63 && name[at] >= 0x20 && name[at] <= 0x7e; ++at) out[at] = name[at];
    out[at] = '\0';
}

// Returns 1 when the guard was asked to end.
static int answer(int listener)
{
    const struct timeval limit = {0, 200000};
    char line[32] = "", text[GUARD_ANSWER_BYTES], model[64];
    const int fd = accept(listener, NULL, NULL);
    ssize_t got;
    int size;

    if (fd < 0) return 0;
    setsockopt(fd, SOL_SOCKET, SO_RCVTIMEO, &limit, sizeof limit);
    setsockopt(fd, SOL_SOCKET, SO_SNDTIMEO, &limit, sizeof limit);
    got = recv(fd, line, sizeof line - 1, 0);
    if (got > 0 && strncmp(line, "model\n", 6) == 0) {
        console_model(model);
        size = snprintf(text, sizeof text, "model=%s\n", model);
    } else {
        size = snprintf(text, sizeof text, "home-guard=%d\n", GUARD_VERSION);
    }
    if (got > 0) send(fd, text, (size_t)size, 0);
    close(fd);
    return got > 0 && strncmp(line, "quit\n", 5) == 0;
}

int main(void)
{
    struct guard_state state;
    int listener = -1, tries;

    signal(SIGPIPE, SIG_IGN);
    memset(&state, 0, sizeof state);
    sceUserServiceInitialize(NULL);
    sceLncUtilInitialize();
    go_on_for_title();
    // One guard at a time. An older one that was just asked to end may still hold the port for a moment.
    for (tries = 0; tries < 20 && (listener = listen_here()) < 0; ++tries) usleep(100000);
    if (listener < 0) return 0;
    say("started version=%d", GUARD_VERSION);
    for (;;) {
        struct pollfd ready = {listener, POLLIN, 0};

        if (poll(&ready, 1, LOOK_MS) > 0 && answer(listener)) break;
        look(&state);
    }
    close(listener);
    say("ended");
    return 0;
}
