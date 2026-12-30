// guard.h - What Playden's Home guard decides, and what it and Playden agree on.
// Copyright (c) 2026 Playden contributors
// SPDX-License-Identifier: GPL-3.0-or-later
//
// A game's Home screen tile starts the game without Playden. Its bottle then holds the saves and the store account of
// whichever PS5 user Playden set it up for last. The guard (tools/home-guard, home-guard.elf in Playden's title) runs
// outside Playden, sees a tile started by another PS5 user, closes the game while its title shell still starts, and
// opens Playden instead, which puts that user's saves and account in place and starts the game.
//
// Playden writes one file per title, GUARD_USERS_DIR/<title ID>: "<PS5 user ID, 8 hex digits> <account>\n"
// (runtime/ps5_users.h). GUARD_NOBODY means nobody is known to own what is in place, so everybody goes through Playden.
// A title with no file starts as it is.
//
// Read by C (the guard) and C++ (Playden and the tests).
#ifndef PLAYDEN_HOME_GUARD_H
#define PLAYDEN_HOME_GUARD_H

#include <stdint.h>
#include <string.h>

#define GUARD_VERSION 5
// Next to the USB Ethernet daemon's ports, on 127.0.0.1 only: one request per connection, one line.
// "status" is answered "home-guard=<GUARD_VERSION>\n", "quit" too, and ends the guard. "model" is answered
// "model=<the console's model>\n" ("CFI-7021 B01Y"), empty when the system gave none: an app can't ask for it.
#define GUARD_ANSWER_BYTES 80
#define GUARD_PORT 9193
#define GUARD_STATE_DIR "/data/playden/runtime-state"
#define GUARD_USERS_DIR GUARD_STATE_DIR "/title-users"
// "<title ID> <PS5 user ID, 8 hex digits> <unix time>\n": the start Playden goes on with.
#define GUARD_REQUEST_PATH GUARD_STATE_DIR "/home-start"
// GUARD_AFTER_GAME_DIR/<PS5 user ID, 8 hex digits> is there while that user has Settings › Saves › "Open Playden when a
// game closes" on: the guard then opens Playden once a game of Playden's has closed, and Playden uploads its saves as
// it starts. Playden does not run while a game does, so nothing else can upload them then.
#define GUARD_AFTER_GAME_DIR GUARD_STATE_DIR "/after-game"
// "<PS5 user ID, 8 hex digits> <unix time>\n": written as the guard opens Playden after a game. Playden then only
// uploads the saves, says how it went in a notification, and closes itself (homebrew/after_game_upload.hpp).
#define GUARD_AFTER_GAME_START_PATH GUARD_STATE_DIR "/after-game-start"
// No app in front for this long after a game: it closed, and nothing else was started in its place.
#define GUARD_GONE_MS 1500
#define GUARD_LOG_PATH "/data/playden/logs/home-guard.log"

#define GUARD_NO_USER 0u
#define GUARD_NOBODY 0xffffffffu
// A request older than this when the guard starts is not one a game's title just left (guard_request).
#define GUARD_REQUEST_S 30

struct guard_state {
    int started;       // the first look only notes what already runs
    int app_id;        // the game or app in front at the last look
    int game_id;       // a game of Playden's that runs, 0 when none does
    int64_t gone_ms;   // since when no app is in front after it, 0 while it runs
};

static inline int guard_game_title(const char *title)
{
    size_t i;

    if (!title || strlen(title) != 9 || strncmp(title, "FAKE78", 6) != 0) return 0;
    for (i = 6; i < 9; ++i)
        if (title[i] < '0' || title[i] > '9') return 0;
    return 1;
}

// The PS5 user a title's file names; GUARD_NO_USER when it says nothing usable.
static inline uint32_t guard_title_user(const char *text)
{
    uint32_t user = 0;
    int i;

    for (i = 0; i < 8; ++i) {
        const char c = text[i];

        if (c >= '0' && c <= '9') user = user << 4 | (uint32_t)(c - '0');
        else if (c >= 'a' && c <= 'f') user = user << 4 | (uint32_t)(c - 'a' + 10);
        else return GUARD_NO_USER;
    }
    return text[8] == ' ' || text[8] == '\n' || text[8] == '\0' ? user : GUARD_NO_USER;
}

// Whether the app in front is one this look sees for the first time. Its title is only asked for then.
static inline int guard_new_app(struct guard_state *state, int app_id)
{
    const int fresh = state->started && app_id > 0 && app_id != state->app_id;

    state->started = 1;
    state->app_id = app_id;
    return fresh;
}

// Whether a title that just started goes to Playden. placed: whom the title is set up for; user: who is at the console.
// Every time: Playden starts a game only once its file names the user, so a start is never caught in a loop.
static inline int guard_redirect(const char *title, uint32_t placed, uint32_t user)
{
    return guard_game_title(title) && placed != GUARD_NO_USER && user != GUARD_NO_USER && user != GUARD_NOBODY && placed != user;
}

// The PS5 user of a request that a game's title left just now, before it sent this guard to the payload loader because
// none ran yet (after a console restart); GUARD_NO_USER when text is no such request. title: 10 bytes, filled in.
static inline uint32_t guard_request(const char *text, int64_t now_s, char *title)
{
    char user_text[9];
    uint32_t user;
    int64_t at = 0;
    const char *p;

    if (strlen(text) < 20 || text[9] != ' ' || text[18] != ' ') return GUARD_NO_USER;
    memcpy(title, text, 9);
    title[9] = '\0';
    memcpy(user_text, text + 10, 8);
    user_text[8] = '\0';
    user = guard_title_user(user_text);
    for (p = text + 19; *p >= '0' && *p <= '9' && at < 100000000000LL; ++p) at = at * 10 + (*p - '0');
    if (!guard_game_title(title) || user == GUARD_NOBODY || now_s - at < -5 || now_s - at > GUARD_REQUEST_S) return GUARD_NO_USER;
    return user;
}

// Whether a game of Playden's closed and left the console with no app: asked at every look, before guard_new_app.
// A game followed by another app says nothing: that app is not to be closed for Playden.
static inline int guard_game_closed(struct guard_state *state, int app_id, int64_t now_ms)
{
    if (!state->game_id) return 0;
    if (app_id == state->game_id) {
        state->gone_ms = 0;
        return 0;
    }
    if (app_id > 0) {
        state->game_id = 0;
        state->gone_ms = 0;
        return 0;
    }
    if (!state->gone_ms) {
        state->gone_ms = now_ms ? now_ms : 1;
        return 0;
    }
    if (now_ms - state->gone_ms < GUARD_GONE_MS) return 0;
    state->game_id = 0;
    state->gone_ms = 0;
    return 1;
}

#endif
