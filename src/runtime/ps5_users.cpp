// ps5_users.cpp - Each PS5 user's own Playden, and whom a game's title is set up for.
// Copyright (c) 2026 Playden contributors
// SPDX-License-Identifier: GPL-3.0-or-later
#include "runtime/ps5_users.h"

#include "home-guard/guard.h"
#include "platform/storage.h"

#include <cstdio>
#include <cstdlib>
#include <sys/stat.h>

namespace playden::runtime {
namespace fs = std::filesystem;
namespace {

constexpr const char* kOwnerFile = "ps5-owner.v1";
constexpr const char* kUsersFolder = "ps5-users";
constexpr const char* kTitleUsersFolder = "title-users";
constexpr const char* kHomeStartFile = "home-start";
// A game sent to Playden longer ago than this is not started any more: the player has moved on.
constexpr std::int64_t kHomeStartSeconds = 180;

bool ValidUser(Ps5UserId user) { return user != kNoPs5User && user != kUnclaimedPs5User; }

bool IsFile(const fs::path& path) {
  struct stat info {};
  return ::lstat(path.c_str(), &info) == 0 && S_ISREG(info.st_mode);
}

std::optional<std::string> ReadText(const fs::path& folder, const std::string& name) {
  const auto read = Storage(folder.string()).Read(name, 256);
  if (!read.ok()) return std::nullopt;
  return std::string(read.value().begin(), read.value().end());
}

bool WriteText(const fs::path& folder, const std::string& name, const std::string& text) {
  return Storage(folder.string()).WriteAtomicOpen(name, Bytes(text.begin(), text.end())).ok();
}

// Whether somebody has set Playden up in <shared>: an install from before PS5 users had their own.
bool SetUp(const fs::path& shared) {
  for (const char* name : {"session.v1", "saved-sessions.v1", "preferences.conf", "organization.v2", "gog/session", "epic/session"})
    if (IsFile(shared / name)) return true;
  return false;
}

bool SignedIn(const fs::path& root) {
  for (const char* name : {"session.v1", "saved-sessions.v1", "gog/session", "epic/session"})
    if (IsFile(root / name)) return true;
  return false;
}

fs::path OwnRoot(const fs::path& shared, Ps5UserId user) { return shared / kUsersFolder / Ps5UserText(user); }

Ps5UserData Failed(std::string message) {
  Ps5UserData data;
  data.message = std::move(message);
  return data;
}

Ps5UserData Shared(const fs::path& shared) {
  Ps5UserData data;
  data.status = Ps5UserData::Status::kReady;
  data.root = shared;
  data.first = true;
  return data;
}

Ps5UserData Own(const fs::path& shared, Ps5UserId user) {
  const auto root = OwnRoot(shared, user);
  if (!Storage((shared / kUsersFolder).string()).EnsureRootDirectory().ok() ||
      !Storage(root.string()).EnsureRootDirectory().ok())
    return Failed("Playden can't make this PS5 user's folder: " + root.string());
  Ps5UserData data;
  data.status = Ps5UserData::Status::kReady;
  data.root = root;
  return data;
}

// The file is there but unreadable or damaged: nobody is taken for the owner, and nobody claims it silently.
enum class Owner { kNone, kKnown, kUnreadable };
Owner ReadOwner(const fs::path& shared, Ps5UserId* user) {
  const auto read = Storage(shared.string()).Read(kOwnerFile, 256);
  if (!read.ok()) return read.error() == StorageError::kNotFound ? Owner::kNone : Owner::kUnreadable;
  const auto parsed = ParsePs5User(std::string(read.value().begin(), read.value().end()));
  if (!parsed || !ValidUser(*parsed)) return Owner::kUnreadable;
  *user = *parsed;
  return Owner::kKnown;
}

bool GameTitle(const std::string& title_id) { return guard_game_title(title_id.c_str()) != 0; }

}  // namespace

std::string Ps5UserText(Ps5UserId user) {
  char text[9];
  std::snprintf(text, sizeof text, "%08x", static_cast<unsigned>(user));
  return text;
}

std::optional<Ps5UserId> ParsePs5User(std::string_view text) {
  while (!text.empty() && (text.back() == '\n' || text.back() == '\r' || text.back() == ' ')) text.remove_suffix(1);
  if (text.size() != 8) return std::nullopt;
  const auto user = guard_title_user(std::string(text).c_str());
  if (user == kNoPs5User) return std::nullopt;
  return user;
}

Ps5UserData FindPs5UserData(const fs::path& shared, Ps5UserId user) {
  if (!ValidUser(user)) return Failed("Playden can't tell which PS5 user is using it.");
  Ps5UserId owner = kNoPs5User;
  const auto state = ReadOwner(shared, &owner);
  if (state == Owner::kKnown) return owner == user ? Shared(shared) : Own(shared, user);
  // They said earlier that the first one isn't theirs, and signed in to their own. Without a sign-in there the answer
  // may have been a slip, and they are asked again.
  if (SignedIn(OwnRoot(shared, user))) return Own(shared, user);
  if (state == Owner::kNone && !SetUp(shared)) {
    if (!WriteText(shared, kOwnerFile, Ps5UserText(user) + "\n"))
      return Failed("Playden can't write to its user folder: " + shared.string());
    return Shared(shared);
  }
  Ps5UserData data;
  data.status = Ps5UserData::Status::kAsk;
  data.root = shared;
  return data;
}

Ps5UserData AnswerPs5User(const fs::path& shared, Ps5UserId user, bool mine) {
  if (!ValidUser(user)) return Failed("Playden can't tell which PS5 user is using it.");
  if (!mine) return Own(shared, user);
  if (!WriteText(shared, kOwnerFile, Ps5UserText(user) + "\n"))
    return Failed("Playden can't write to its user folder: " + shared.string());
  return Shared(shared);
}

Ps5UserId FirstPs5User(const fs::path& shared) {
  Ps5UserId owner = kNoPs5User;
  return ReadOwner(shared, &owner) == Owner::kKnown ? owner : kNoPs5User;
}

std::string Ps5UserSaveSlot(const fs::path& shared, Ps5UserId user) {
  // The first user's name doesn't hold their ID: saves from before belong to them even while nobody has said who that is.
  return user == FirstPs5User(shared) ? "ps5-first" : "ps5-" + Ps5UserText(user);
}

std::optional<TitleUser> ReadTitleUser(const fs::path& state_root, const std::string& title_id) {
  if (!GameTitle(title_id)) return std::nullopt;
  auto text = ReadText(state_root / kTitleUsersFolder, title_id);
  if (!text) return std::nullopt;
  while (!text->empty() && (text->back() == '\n' || text->back() == '\r')) text->pop_back();
  const auto user = ParsePs5User(std::string_view(*text).substr(0, 8));
  if (!user || text->size() < 10 || (*text)[8] != ' ') return std::nullopt;
  TitleUser result{*user, text->substr(9)};
  if (result.account == "-") result.account.clear();
  return result;
}

bool WriteTitleUser(const fs::path& state_root, const std::string& title_id, const TitleUser& user) {
  if (!GameTitle(title_id) || user.user == kNoPs5User) return false;
  const auto folder = state_root / kTitleUsersFolder;
  if (!Storage(folder.string()).EnsureRootDirectory().ok()) return false;
  return WriteText(folder, title_id, Ps5UserText(user.user) + " " + (user.account.empty() ? "-" : user.account) + "\n");
}

void RemoveTitleUser(const fs::path& state_root, const std::string& title_id) {
  if (GameTitle(title_id)) (void)Storage((state_root / kTitleUsersFolder).string()).Remove(title_id);
}

bool TakeAfterGameStart(const fs::path& state_root, Ps5UserId user, std::int64_t unix_now) {
  constexpr const char* kFile = "after-game-start";
  const auto text = ReadText(state_root, kFile);
  if (!text) return false;
  if (!Storage(state_root.string()).Remove(kFile).ok()) return false;
  if (text->size() < 10 || (*text)[8] != ' ') return false;
  const auto requested_by = ParsePs5User(std::string_view(*text).substr(0, 8));
  const auto age = unix_now - std::strtoll(text->c_str() + 9, nullptr, 10);
  return requested_by && *requested_by == user && user != kNoPs5User && age >= -5 && age <= 60;
}

bool SetOpenAfterGame(const fs::path& state_root, Ps5UserId user, bool on) {
  if (user == kNoPs5User || user == kUnclaimedPs5User) return false;
  const auto folder = state_root / "after-game";
  if (!on) {
    const auto removed = Storage(folder.string()).Remove(Ps5UserText(user));
    return removed.ok() || removed.error() == StorageError::kNotFound;
  }
  if (!Storage(folder.string()).EnsureRootDirectory().ok()) return false;
  return WriteText(folder, Ps5UserText(user), "1\n");
}

bool KeepConsoleModel(const fs::path& state_root, const std::string& model) {
  if (KeptConsoleModel(state_root) == model) return true;
  return WriteText(state_root, "console-model", model + "\n");
}

std::optional<std::string> KeptConsoleModel(const fs::path& state_root) {
  auto text = ReadText(state_root, "console-model");
  if (!text || text->size() < 2 || text->back() != '\n') return std::nullopt;
  text->pop_back();
  return text;
}

std::optional<std::string> TakeHomeStart(const fs::path& state_root, Ps5UserId user, std::int64_t unix_now) {
  const auto text = ReadText(state_root, kHomeStartFile);
  if (!text) return std::nullopt;
  // Removed first: a request that can't be cleared would start the game at every start of Playden.
  if (!Storage(state_root.string()).Remove(kHomeStartFile).ok()) return std::nullopt;
  if (text->size() < 20 || (*text)[9] != ' ' || (*text)[18] != ' ') return std::nullopt;
  const auto title = text->substr(0, 9);
  const auto requested_by = ParsePs5User(std::string_view(*text).substr(10, 8));
  const auto age = unix_now - std::strtoll(text->c_str() + 19, nullptr, 10);
  if (!GameTitle(title) || !requested_by || *requested_by != user || age < -5 || age > kHomeStartSeconds) return std::nullopt;
  return title;
}

}  // namespace playden::runtime
