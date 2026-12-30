// ps5_users.h - Each PS5 user's own Playden, and whom a game's title is set up for.
// Copyright (c) 2026 Playden contributors
// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include <cstdint>
#include <filesystem>
#include <optional>
#include <string>
#include <string_view>

namespace playden::runtime {

// A PS5 user as the console numbers them; the same after a restart. 0: not known.
using Ps5UserId = std::uint32_t;
inline constexpr Ps5UserId kNoPs5User = 0;
// Marks a title set up before anybody said whose Playden it was.
inline constexpr Ps5UserId kUnclaimedPs5User = 0xffffffffu;

std::string Ps5UserText(Ps5UserId user);  // "10a3b2c1"
std::optional<Ps5UserId> ParsePs5User(std::string_view text);

// Sign-ins, preferences, collections and play history are each PS5 user's own. Playden's first PS5 user keeps them
// where they always were, in <shared> (/data/playden/user), so nothing has to move and an older Playden still finds
// them; ps5-owner.v1 there says who that is. Everybody else's are in <shared>/ps5-users/<id>. Games, their settings and
// the recipes they use stay shared, in <shared>.
struct Ps5UserData {
  enum class Status {
    kReady,   // root is this user's
    kAsk,     // <shared> is set up and nobody has said whose it is: the player is asked (AnswerPs5User)
    kFailed,  // the folder can't be used; message says why, and nobody else's is opened instead
  };
  Status status = Status::kFailed;
  std::filesystem::path root;
  bool first = false;  // root is <shared>
  std::string message;
};

Ps5UserData FindPs5UserData(const std::filesystem::path& shared, Ps5UserId user);
// The player's answer. Not theirs: they get a folder of their own, and the next PS5 user is asked.
Ps5UserData AnswerPs5User(const std::filesystem::path& shared, Ps5UserId user, bool mine);
// Whose <shared> is; kNoPs5User while nobody has said.
Ps5UserId FirstPs5User(const std::filesystem::path& shared);

// The slot AccountSaves keeps a PS5 user's saves under, for games of stores without one account per save.
std::string Ps5UserSaveSlot(const std::filesystem::path& shared, Ps5UserId user);

// Whom a game's title is set up for: the PS5 user whose saves and store account are in its bottle. A Home screen tile
// starts the game without Playden, so home-guard.elf reads this (tools/home-guard/guard.h) and sends another PS5 user
// through Playden first.
struct TitleUser {
  Ps5UserId user = kNoPs5User;
  std::string account;  // the store account's key; empty when signed out, or for a store without one
  friend bool operator==(const TitleUser& a, const TitleUser& b) { return a.user == b.user && a.account == b.account; }
};
// `state_root` is Playden's runtime-state folder.
std::optional<TitleUser> ReadTitleUser(const std::filesystem::path& state_root, const std::string& title_id);
bool WriteTitleUser(const std::filesystem::path& state_root, const std::string& title_id, const TitleUser& user);
void RemoveTitleUser(const std::filesystem::path& state_root, const std::string& title_id);
// Whether the guard opened Playden just now because a game of this user's closed (GUARD_AFTER_GAME_START_PATH). The
// request is removed, so it counts once; one that is old, or another user's, counts for nothing.
bool TakeAfterGameStart(const std::filesystem::path& state_root, Ps5UserId user, std::int64_t unix_now);
// Settings › Games › "Upload saves when a game closes", for the guard: on while the user's file is there
// (GUARD_AFTER_GAME_DIR). False when it could not be made or removed.
bool SetOpenAfterGame(const std::filesystem::path& state_root, Ps5UserId user, bool on);

// The console's model as the guard last named it ("console-model"), for the time before it answers.
bool KeepConsoleModel(const std::filesystem::path& state_root, const std::string& model);
std::optional<std::string> KeptConsoleModel(const std::filesystem::path& state_root);

// The game home-guard.elf sent to Playden, to be started once this user's saves and account are in place. The request
// is gone after this; one that is old or another user's is dropped.
std::optional<std::string> TakeHomeStart(const std::filesystem::path& state_root, Ps5UserId user, std::int64_t unix_now);

}  // namespace playden::runtime
