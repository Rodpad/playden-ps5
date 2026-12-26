// SPDX-License-Identifier: GPL-3.0-or-later
#include "runtime/account_saves.h"

#include "runtime/profile_save_folder.h"

#include <dirent.h>
#include <fcntl.h>
#include <sys/stat.h>
#if !PLAYDEN_PLATFORM_PS5
#include <sys/time.h>
#endif
#include <unistd.h>

#include <algorithm>
#include <cerrno>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <utility>

namespace playden::runtime {
namespace {

constexpr const char* kStateFile = "saves-owner.txt";
constexpr const char* kAccounts = "accounts";
constexpr const char* kUnclaimed = "unclaimed";  // the slot of saves nobody has claimed yet
constexpr const char* kUserFolder = "drive_c/users/prospero";
constexpr const char* kEmulatorFolder = "drive_c/Program Files (x86)/Steam/userdata/0";
constexpr const char* kSteamSignIn = "AppData/Local/Steam/local.vdf";
constexpr const char* kRegistry = "user.reg";
constexpr const char* kRegistryItem = "registry";
// Playden writes the emulator's settings beside a game's Steam library, in steam_settings (runtime/steamworks.cpp):
// configs.user.ini names the Steam ID the game is set up for, and previous-account.txt the one before it.
constexpr const char* kSettingsFolder = "steam_settings";
constexpr const char* kSettingsFile = "configs.user.ini";
constexpr const char* kPreviousAccount = "previous-account.txt";
constexpr std::size_t kMaxRegistryBytes = 64u * 1024 * 1024;
// What Cloud sync keeps about the saves in place (steam/backend/cloud_sync.cpp, steam/cloud_service.cpp).
constexpr const char* kSyncFiles[] = {"cloud-baseline.txt", "cloud-index.txt", "cloud-status.txt", "cloud-restored.txt",
                                      "backup", "cloud-damaged"};
constexpr int kMaxDepth = 48;
constexpr std::size_t kCopyBlock = 64 * 1024;

bool Exists(const std::string& path, struct stat* info = nullptr) {
  struct stat ignored {};
  return ::lstat(path.c_str(), info ? info : &ignored) == 0;
}

bool IsFolder(const std::string& path) {
  struct stat info {};
  return Exists(path, &info) && S_ISDIR(info.st_mode);
}

std::string Parent(const std::string& path) {
  const auto slash = path.find_last_of('/');
  return slash == std::string::npos || slash == 0 ? std::string() : path.substr(0, slash);
}

// Makes the missing folders of path. `mode` is set whatever the umask.
bool MakeFolders(const std::string& path, mode_t mode = 0777) {
  if (path.empty()) return false;
  struct stat info {};
  if (::stat(path.c_str(), &info) == 0) return S_ISDIR(info.st_mode);
  const auto parent = Parent(path);
  if (!parent.empty() && !MakeFolders(parent, mode)) return false;
  if (::mkdir(path.c_str(), mode) != 0) return errno == EEXIST && IsFolder(path);
  ::chmod(path.c_str(), mode);
  return true;
}

std::vector<std::string> Names(const std::string& folder) {
  std::vector<std::string> names;
  if (DIR* directory = ::opendir(folder.c_str())) {
    while (const dirent* entry = ::readdir(directory)) {
      const std::string name = entry->d_name;
      if (name != "." && name != "..") names.push_back(name);
    }
    ::closedir(directory);
  }
  std::sort(names.begin(), names.end());
  return names;
}

void FlushFolder(const std::string& path) {
  const int fd = ::open(path.c_str(), O_RDONLY | O_CLOEXEC);
  if (fd < 0) return;
  ::fsync(fd);
  ::close(fd);
}

// Removes a tree without following links. Used for copies whose original is in place, and for sync files.
bool RemoveTree(const std::string& path, int depth = 0) {
  struct stat info {};
  if (!Exists(path, &info)) return errno == ENOENT;
  if (!S_ISDIR(info.st_mode)) return ::unlink(path.c_str()) == 0;
  if (depth > kMaxDepth) return false;
  bool ok = true;
  for (const auto& name : Names(path)) ok = RemoveTree(path + "/" + name, depth + 1) && ok;
  return ::rmdir(path.c_str()) == 0 && ok;
}

bool CopyFile(const std::string& from, const std::string& to, const struct stat& info) {
  const int in = ::open(from.c_str(), O_RDONLY | O_CLOEXEC);
  if (in < 0) return false;
  const int out = ::open(to.c_str(), O_WRONLY | O_CREAT | O_TRUNC | O_CLOEXEC, 0600);
  bool ok = out >= 0;
  off_t copied = 0;
  std::vector<char> buffer(kCopyBlock);
  while (ok) {
    const auto count = ::read(in, buffer.data(), buffer.size());
    if (count < 0 && errno == EINTR) continue;
    if (count <= 0) {
      ok = count == 0;
      break;
    }
    for (ssize_t offset = 0; ok && offset < count;) {
      const auto written = ::write(out, buffer.data() + offset, static_cast<std::size_t>(count - offset));
      if (written < 0 && errno == EINTR) continue;
      ok = written > 0;
      offset += written > 0 ? written : 0;
    }
    copied += count;
  }
  ok = ok && copied == info.st_size && ::fchmod(out, info.st_mode & 0777) == 0 && ::fsync(out) == 0;
  const int error = errno;
  ::close(in);
  if (out >= 0) ok = ::close(out) == 0 && ok;
#if !PLAYDEN_PLATFORM_PS5
  if (ok) {
    struct timeval times[2] = {{info.st_mtime, 0}, {info.st_mtime, 0}};
    ::utimes(to.c_str(), times);
  }
#endif
  if (!ok) errno = error;
  return ok;
}

bool CopyTree(const std::string& from, const std::string& to, int depth = 0) {
  struct stat info {};
  if (depth > kMaxDepth || !Exists(from, &info)) return false;
  // A link is never followed, and none is made on another drive: the move stops, with everything where it was.
  if (S_ISLNK(info.st_mode)) return false;
  if (S_ISREG(info.st_mode)) return CopyFile(from, to, info);
  if (!S_ISDIR(info.st_mode)) return true;  // a socket or pipe is no save
  if (::mkdir(to.c_str(), 0700) != 0 && errno != EEXIST) return false;
  for (const auto& name : Names(from))
    if (!CopyTree(from + "/" + name, to + "/" + name, depth + 1)) return false;
  return ::chmod(to.c_str(), info.st_mode & 0777) == 0;
}

// Renames, or copies whole and then removes the original when the two are on different drives. The target appears in
// one step either way, and the original goes only after it.
bool Move(const std::string& from, const std::string& to) {
  if (!MakeFolders(Parent(to))) return false;
  if (::rename(from.c_str(), to.c_str()) == 0) return true;
  if (errno != EXDEV) return false;
  const auto temporary = to + ".playden-partial";
  if (!RemoveTree(temporary) || !CopyTree(from, temporary) || ::rename(temporary.c_str(), to.c_str()) != 0) {
    const int error = errno;
    RemoveTree(temporary);
    errno = error;
    return false;
  }
  FlushFolder(Parent(to));
  return RemoveTree(from);
}

// Whether a folder holds a file a game could have saved. Windows' own folder settings and temporary files are none.
bool HasFiles(const std::string& folder, const std::string& relative = {}, int depth = 0) {
  if (depth > 16) return false;
  for (const auto& name : Names(relative.empty() ? folder : folder + "/" + relative)) {
    const auto child = relative.empty() ? name : relative + "/" + name;
    if (child == "AppData/Local/Temp" || child == kSteamSignIn || name == "desktop.ini") continue;
    struct stat info {};
    if (!Exists(folder + "/" + child, &info)) continue;
    // A game's log (Unity's Player.log) and the emulator's copy of its settings are no saves.
    if (S_ISREG(info.st_mode) && (child == "settings/configs.user.ini" || (name.size() > 4 && name.compare(name.size() - 4, 4, ".log") == 0)))
      continue;
    if (S_ISREG(info.st_mode)) return true;
    if (S_ISDIR(info.st_mode) && HasFiles(folder, child, depth + 1)) return true;
  }
  return false;
}

// Every file below a folder, relative to it.
void ListFiles(const std::string& folder, const std::string& relative, std::vector<std::string>* out, int depth = 0) {
  if (depth > kMaxDepth) return;
  for (const auto& name : Names(relative.empty() ? folder : folder + "/" + relative)) {
    const auto child = relative.empty() ? name : relative + "/" + name;
    if (IsFolder(folder + "/" + child)) ListFiles(folder, child, out, depth + 1);
    else if (name.find(".playden-partial") == std::string::npos) out->push_back(child);
  }
}

std::vector<std::string> ReadLines(const std::string& path) {
  std::vector<std::string> lines;
  FILE* file = std::fopen(path.c_str(), "rb");
  if (!file) return lines;
  std::vector<char> line(4096);
  while (std::fgets(line.data(), static_cast<int>(line.size()), file))
    lines.emplace_back(line.data(), std::strcspn(line.data(), "\r\n"));
  std::fclose(file);
  return lines;
}

bool Below(const std::string& path, const char* folder) {
  const std::string root = folder;
  return path.compare(0, root.size(), root) == 0 && (path.size() == root.size() || path[root.size()] == '/');
}

// A folder name of ours: an account key, or a name this file makes. Never a path.
bool IsSlot(const std::string& name) {
  return !name.empty() && name.size() <= 128 && name.front() != '.' &&
         name.find_first_not_of("abcdefghijklmnopqrstuvwxyz0123456789-") == std::string::npos;
}

// The account the last sync used, for saves from before owners were recorded.
std::string BaselineAccount(const std::string& state_root) {
  const auto lines = ReadLines(state_root + "/cloud-baseline.txt");
  if (lines.empty() || lines.front() != "version=1") return {};
  for (const auto& line : lines)
    if (line.rfind("account=", 0) == 0 && IsSlot(line.substr(8))) return line.substr(8);
  return {};
}

// The Steam ID in an emulator settings file; 0 when there is none.
std::uint64_t SettingsSteamId(const std::string& path) {
  for (const auto& line : ReadLines(path)) {
    if (line.rfind("account_steamid=", 0) != 0) continue;
    const auto digits = line.substr(16);
    if (digits.empty() || digits.size() > 20 || digits.find_first_not_of("0123456789") != std::string::npos) return 0;
    return std::strtoull(digits.c_str(), nullptr, 10);
  }
  return 0;
}

// The first steam_settings folder with a settings file in a game's folder; empty when there is none.
std::string FindSettings(const std::string& folder, int depth = 0) {
  if (depth > 8) return {};
  const auto here = folder + "/" + kSettingsFolder;
  if (Exists(here + "/" + kSettingsFile)) return here;
  for (const auto& name : Names(folder))
    if (name != kSettingsFolder && IsFolder(folder + "/" + name))
      if (auto found = FindSettings(folder + "/" + name, depth + 1); !found.empty()) return found;
  return {};
}

// Whether a registry key is kept for an account that gets a new registry: Windows' and the bottle's own, never a game's.
bool SharedKey(const std::string& key) {
  static const char* const kKept[] = {"Software\\\\Wine", "Software\\\\Microsoft", "Software\\\\Classes", "Software\\\\Policies",
                                      "Software\\\\Valve", "Software\\\\Khronos"};
  if (key.rfind("Software", 0) != 0 || (key.size() > 8 && key[8] != '\\')) return true;
  if (key.size() == 8) return true;
  for (const char* kept : kKept) {
    const std::size_t size = std::strlen(kept);
    if (key.compare(0, size, kept) == 0 && (key.size() == size || key[size] == '\\')) return true;
  }
  return false;
}

// Whether a registry holds a key a program made: where a game without save files keeps its progress.
bool HasProgramKeys(const std::string& path) {
  FILE* in = std::fopen(path.c_str(), "rb");
  if (!in) return false;
  std::vector<char> block(kCopyBlock);
  bool whole = true, found = false;
  while (!found && std::fgets(block.data(), static_cast<int>(block.size()), in)) {
    const std::size_t size = std::strlen(block.data());
    if (whole && block[0] == '[') {
      const char* end = std::strrchr(block.data(), ']');
      found = end && !SharedKey(std::string(block.data() + 1, static_cast<std::size_t>(end - block.data() - 1)));
    }
    whole = size > 0 && block[size - 1] == '\n';
  }
  std::fclose(in);
  return found;
}

// Writes `to` as the registry `from` without the keys programs made: what a bottle nobody played in would hold.
bool NewRegistry(const std::string& from, const std::string& to) {
  struct stat info {};
  if (!Exists(from, &info) || !S_ISREG(info.st_mode) || static_cast<std::uint64_t>(info.st_size) > kMaxRegistryBytes) return false;
  FILE* in = std::fopen(from.c_str(), "rb");
  if (!in) return false;
  const auto temporary = to + ".playden-partial";
  FILE* out = std::fopen(temporary.c_str(), "wb");
  if (!out) {
    std::fclose(in);
    return false;
  }
  std::string line;
  std::vector<char> block(kCopyBlock);
  bool keep = true, ok = true, whole = true;
  // A line longer than the block comes in pieces: only a piece that starts a line can start a key.
  while (ok && std::fgets(block.data(), static_cast<int>(block.size()), in)) {
    const std::size_t size = std::strlen(block.data());
    if (whole && block[0] == '[') {
      const char* end = std::strrchr(block.data(), ']');
      keep = !end || SharedKey(std::string(block.data() + 1, static_cast<std::size_t>(end - block.data() - 1)));
    }
    whole = size > 0 && block[size - 1] == '\n';
    if (keep) ok = std::fwrite(block.data(), 1, size, out) == size;
  }
  ok = ok && !std::ferror(in);
  std::fclose(in);
  ok = ok && std::fflush(out) == 0 && ::fchmod(::fileno(out), info.st_mode & 0777) == 0 && ::fsync(::fileno(out)) == 0;
  ok = std::fclose(out) == 0 && ok;
  if (!ok || std::rename(temporary.c_str(), to.c_str()) != 0) {
    const int error = errno;
    std::remove(temporary.c_str());
    errno = error;
    return false;
  }
  FlushFolder(Parent(to));
  return true;
}

// Before a bottle's registry is first split between accounts, a copy of it as it was is kept beside the saves' state,
// for good: the console's own backup of something Playden never wrote to before.
bool KeepFirstRegistry(const std::string& state_root, const std::string& prefix_root) {
  struct stat info {};
  const auto kept = state_root + "/registry-before-accounts";
  if (prefix_root.empty() || !Exists(prefix_root + "/" + kRegistry, &info) || !S_ISREG(info.st_mode) || Exists(kept)) return true;
  const auto temporary = kept + ".playden-partial";
  if (!MakeFolders(state_root) || !CopyFile(prefix_root + "/" + kRegistry, temporary, info) ||
      ::rename(temporary.c_str(), kept.c_str()) != 0) {
    const int error = errno;
    std::remove(temporary.c_str());
    errno = error;
    return false;
  }
  FlushFolder(state_root);
  return true;
}

std::string SlotFolder(const std::string& state_root, const std::string& slot) {
  return state_root + "/" + kAccounts + "/" + slot;
}

// The copy of the saves the player made with Back up saves: beside the bottle, <install>.saves (runtime_host.cpp). A kept
// bottle's is the same one.
std::string CopiesFolder(std::string prefix_root) {
  const std::string inside = "/library/prefixes/game", kept = ".kept";
  const auto ends = [&](const std::string& end) {
    return prefix_root.size() > end.size() && prefix_root.compare(prefix_root.size() - end.size(), end.size(), end) == 0;
  };
  if (!ends(inside)) return {};
  prefix_root.resize(prefix_root.size() - inside.size());
  if (ends(kept)) prefix_root.resize(prefix_root.size() - kept.size());
  return prefix_root + ".saves";
}

std::string FreeName(const std::string& folder, const std::string& stem) {
  for (int number = 1;; ++number) {
    const auto name = stem + std::to_string(number);
    if (!Exists(folder + "/" + name)) return name;
  }
}

// Puts what is in the way of `slot`'s own copy into the slot's aside folder.
bool PutAside(const std::string& path, const std::string& slot, const std::string& name) {
  const auto folder = slot + "/" + FreeName(slot, "aside-");
  return Move(path, folder + "/" + name);
}

std::string Why(const std::string& what) {
  if (errno == ENOSPC) return "There isn't enough free space to keep each account's saves apart. Free up space, then try again.";
  return what;
}

}  // namespace

struct AccountSaves::State {
  bool known = false;  // the file was there
  std::string owner;
  bool uncertain = false;
  std::vector<std::string> declined;  // accounts that said the unclaimed saves aren't theirs
  bool registry = false;  // user.reg is kept per account; without it, the one in place is from before it was
  // A swap under way: the slot the saves in place go to, the slot brought back, and whose that is.
  bool moving = false, parked = false;
  std::string from, to, next_owner;
};

struct AccountSaves::Item {
  std::string name;  // in the account's folder
  std::string live;
  bool save = false;  // saves themselves, rather than what sync knows about them
};

AccountSaves::AccountSaves(LooseFiles loose, std::function<void(const std::string&)> log, AccountKey key)
    : loose_(std::move(loose)), log_(std::move(log)), key_(std::move(key)) {}

void AccountSaves::Log(const std::string& line) const {
  if (log_) log_(line);
}

AccountSaves::State AccountSaves::Load(const std::string& state_root) {
  State state;
  const auto lines = ReadLines(state_root + "/" + kStateFile);
  if (lines.empty() || lines.front() != "version=1") return state;
  state.known = true;
  for (const auto& line : lines) {
    const auto equals = line.find('=');
    if (equals == std::string::npos) continue;
    const auto key = line.substr(0, equals), value = line.substr(equals + 1);
    if (key == "uncertain") state.uncertain = value == "1";
    else if (key == "registry") state.registry = value == "1";
    else if (key == "parked") state.parked = value == "1";
    else if (!IsSlot(value)) continue;
    else if (key == "owner") state.owner = value;
    else if (key == "declined") state.declined.push_back(value);
    else if (key == "from") state.from = value;
    else if (key == "to") state.to = value;
    else if (key == "next") state.next_owner = value;
  }
  state.moving = !state.from.empty() && !state.to.empty() && !state.next_owner.empty();
  return state;
}

bool AccountSaves::Save(const std::string& state_root, const State& state) {
  if (!MakeFolders(state_root)) return false;
  std::string text = "version=1\n";
  if (!state.owner.empty()) text += "owner=" + state.owner + "\n";
  if (state.uncertain) text += "uncertain=1\n";
  if (state.registry) text += "registry=1\n";
  for (const auto& account : state.declined) text += "declined=" + account + "\n";
  if (state.moving) {
    text += "from=" + state.from + "\nto=" + state.to + "\nnext=" + state.next_owner + "\n";
    if (state.parked) text += "parked=1\n";
  }
  const auto path = state_root + "/" + kStateFile;
  const auto temporary = path + ".playden-partial";
  FILE* file = std::fopen(temporary.c_str(), "wb");
  if (!file) return false;
  bool ok = std::fwrite(text.data(), 1, text.size(), file) == text.size() && std::fflush(file) == 0 &&
            ::fsync(::fileno(file)) == 0;
  ok = std::fclose(file) == 0 && ok;
  if (!ok || std::rename(temporary.c_str(), path.c_str()) != 0) {
    const int error = errno;
    std::remove(temporary.c_str());
    errno = error;
    return false;
  }
  FlushFolder(state_root);
  return true;
}

std::vector<AccountSaves::Item> AccountSaves::Items(const SaveSet& set) const {
  std::vector<Item> items;
  if (!set.prefix_root.empty()) {
    items.push_back({"user", set.prefix_root + "/" + kUserFolder, true});
    items.push_back({"steam", set.prefix_root + "/" + kEmulatorFolder, true});
    items.push_back({kRegistryItem, set.prefix_root + "/" + kRegistry, false});
  }
  if (const auto copies = CopiesFolder(set.prefix_root); !copies.empty()) items.push_back({"copies", copies, false});
  for (const char* name : kSyncFiles) items.push_back({std::string("sync/") + name, set.state_root + "/" + name, false});
  return items;
}

bool AccountSaves::HasSaves(const SaveSet& set) const {
  for (const auto& item : Items(set))
    if (item.save && HasFiles(item.live)) return true;
  if (!set.prefix_root.empty() && HasProgramKeys(set.prefix_root + "/" + kRegistry)) return true;
  if (loose_)
    if (const auto files = loose_(set, set.state_root)) return !files->empty();
  return false;
}

bool AccountSaves::Park(const SaveSet& set, State* state, bool resuming, std::string* message) {
  const auto slot = SlotFolder(set.state_root, state->from);
  // One copy per name in a slot. A swap that stopped in the middle had already put the real one there, so what is in
  // place now was made since; otherwise what is in place is the newer one.
  const auto park = [&](const std::string& live, const std::string& name) {
    const auto target = slot + "/" + name;
    if (Exists(target)) {
      if (resuming) return PutAside(live, slot, name);
      if (!PutAside(target, slot, name)) return false;
    }
    return Move(live, target);
  };
  // The loose files first: the index that lists them is parked below.
  const bool index_here = Exists(set.state_root + "/cloud-index.txt");
  const auto loose = loose_ ? loose_(set, index_here ? set.state_root : slot + "/sync") : std::nullopt;
  if (loose) {
    for (const auto& file : *loose) {
      const auto& root = file.in_game ? set.game_root : set.prefix_root;
      if (root.empty() || (!file.in_game && (Below(file.path, kUserFolder) || Below(file.path, kEmulatorFolder)))) continue;
      const auto live = root + "/" + file.path;
      if (!Exists(live)) continue;
      if (!park(live, std::string("files/") + (file.in_game ? "game/" : "prefix/") + file.path)) {
        *message = Why("A save in the game's folder could not be put away for the other account.");
        return false;
      }
    }
  } else if (loose_ && !resuming) {
    state->uncertain = true;
  }
  if (!set.prefix_root.empty()) ::unlink((set.prefix_root + "/" + kUserFolder + "/" + kSteamSignIn).c_str());
  for (const auto& item : Items(set)) {
    if (!Exists(item.live)) continue;
    if (!park(item.live, item.name)) {
      *message = Why("The other account's saves could not be put away.");
      Log("account saves park failed item=" + item.name + " errno=" + std::to_string(errno));
      return false;
    }
  }
  return true;
}

bool AccountSaves::RestoreLoose(const SaveSet& set, const std::string& slot, std::string* message) {
  for (const bool in_game : {true, false}) {
    const auto& root = in_game ? set.game_root : set.prefix_root;
    const auto folder = slot + "/files/" + (in_game ? "game" : "prefix");
    if (root.empty() || !IsFolder(folder)) continue;  // brought back once the game is installed again
    std::vector<std::string> files;
    ListFiles(folder, {}, &files);
    for (const auto& file : files) {
      const auto live = root + "/" + file;
      if ((Exists(live) && !PutAside(live, slot, std::string("files/") + (in_game ? "game/" : "prefix/") + file)) ||
          !Move(folder + "/" + file, live)) {
        *message = Why("This account's saves could not be put back in the game's folder.");
        return false;
      }
    }
    RemoveTree(folder);  // only empty folders are left
  }
  ::rmdir((slot + "/files").c_str());
  return true;
}

bool AccountSaves::Restore(const SaveSet& set, const std::string& name, std::string* message) {
  const auto slot = SlotFolder(set.state_root, name);
  if (!RestoreLoose(set, slot, message)) return false;
  for (const auto& item : Items(set)) {
    const auto parked = slot + "/" + item.name;
    if (!Exists(parked)) continue;
    // Something is in the way: a game started from the Home screen while a swap was half done, or the empty folders
    // made for it.
    if (Exists(item.live)) {
      const bool empty = IsFolder(item.live) && !HasFiles(item.live);
      if (empty ? !RemoveTree(item.live) : !PutAside(item.live, slot, item.name)) {
        *message = Why("This account's saves could not be put back.");
        return false;
      }
    }
    if (!Move(parked, item.live)) {
      *message = Why("This account's saves could not be put back.");
      Log("account saves restore failed item=" + item.name + " errno=" + std::to_string(errno));
      return false;
    }
  }
  ::rmdir((slot + "/sync").c_str());
  ::rmdir(slot.c_str());
  // An account that never played here starts with the empty Windows folders a new bottle has: a game stops without them.
  struct stat users {};
  if (!set.prefix_root.empty() && Exists(set.prefix_root + "/drive_c/users", &users)) {
    for (const char* folder : kProfileFolders)
      if (!MakeFolders(set.prefix_root + "/" + kUserFolder + "/" + folder, users.st_mode & 0777)) {
        *message = Why("The Windows folders for this account's saves could not be made.");
        return false;
      }
  }
  return true;
}

bool AccountSaves::Finish(const SaveSet& set, State* state, bool resuming, std::string* message) {
  if (!state->parked) {
    if (!state->registry && !KeepFirstRegistry(set.state_root, set.prefix_root)) {
      *message = Why("A copy of the Windows registry could not be kept, so nothing was moved.");
      return false;
    }
    if (!Park(set, state, resuming, message)) return false;
    state->parked = true;
    if (!Save(set.state_root, *state)) {
      *message = Why("Whose saves these are could not be recorded.");
      return false;
    }
  }
  if (!Restore(set, state->to, message)) return false;
  // An account that never played here gets a registry without the other's games in it; a bottle is not started without one.
  if (const auto live = set.prefix_root + "/" + kRegistry; !set.prefix_root.empty() && !Exists(live)) {
    const auto parked = SlotFolder(set.state_root, state->from) + "/" + kRegistryItem;
    if (Exists(parked) && !NewRegistry(parked, live)) {
      *message = Why("The Windows registry for this account could not be made.");
      return false;
    }
  }
  state->registry = true;
  state->owner = state->next_owner;
  state->moving = state->parked = false;
  state->from.clear();
  state->to.clear();
  state->next_owner.clear();
  if (!Save(set.state_root, *state)) {
    *message = Why("Whose saves these are could not be recorded.");
    return false;
  }
  return true;
}

bool AccountSaves::Swap(const SaveSet& set, State* state, const std::string& from, const std::string& to,
                        const std::string& owner, std::string* message) {
  state->known = true;
  state->uncertain = false;
  state->moving = true;
  state->parked = false;
  state->from = from;
  state->to = to;
  state->next_owner = owner;
  if (!Save(set.state_root, *state)) {
    *message = Why("Whose saves these are could not be recorded.");
    return false;
  }
  return Finish(set, state, false, message);
}

// Whose saves without a recorded owner are, going by the Steam account their game was set up for. Playden sets a game
// up again for whoever signs in, and notes the first account it was set up for before: so a game set up for `account`
// with a note belonged to the noted one, and a game set up for somebody else is theirs. Empty when nothing says.
std::string AccountSaves::Hint(const SaveSet& set, const std::string& account) const {
  if (!key_ || set.game_root.empty()) return {};
  const auto settings = FindSettings(set.game_root);
  if (settings.empty()) return {};
  const auto key = [&](std::uint64_t id) {
    const auto value = id ? key_(id) : std::string();
    return IsSlot(value) ? value : std::string();
  };
  const auto current = key(SettingsSteamId(settings + "/" + kSettingsFile));
  if (current.empty()) return {};
  if (current != account) return current;
  return key(SettingsSteamId(settings + "/" + kPreviousAccount));
}

// Saves swapped before the registry was: the one in place was last written by whoever played last. When that was
// before the newest of the accounts put away, it is theirs and goes to them; the account in place gets a new one.
bool AccountSaves::AdoptRegistry(const SaveSet& set, State* state, std::string* message) {
  const auto live = set.prefix_root + "/" + kRegistry;
  if (!KeepFirstRegistry(set.state_root, set.prefix_root)) {
    *message = Why("A copy of the Windows registry could not be kept, so nothing was moved.");
    return false;
  }
  struct stat registry {};
  std::string newest;
  struct stat newest_info {};
  if (Exists(live, &registry)) {
    const auto accounts = set.state_root + "/" + kAccounts;
    for (const auto& name : Names(accounts)) {
      struct stat info {};
      const auto slot = accounts + "/" + name;
      if (!IsSlot(name) || name == state->owner || !Exists(slot, &info) || !S_ISDIR(info.st_mode)) continue;
      if (!IsFolder(slot + "/user") && !IsFolder(slot + "/steam")) continue;
      if (newest.empty() || info.st_mtime > newest_info.st_mtime) {
        newest = slot;
        newest_info = info;
      }
    }
  }
  if (!newest.empty() && !Exists(newest + "/" + kRegistryItem) && registry.st_mtime <= newest_info.st_mtime) {
    const auto parked = newest + "/" + kRegistryItem;
    if (!Move(live, parked) || !NewRegistry(parked, live)) {
      // Back where it was: the bottle keeps a registry whatever happened.
      if (!Exists(live) && Exists(parked)) Move(parked, live);
      *message = Why("The Windows registry could not be kept apart for each account.");
      return false;
    }
    Log("account saves registry given to the account that played last");
  }
  state->registry = true;
  if (!Save(set.state_root, *state)) {
    *message = Why("Whose saves these are could not be recorded.");
    return false;
  }
  return true;
}

ClaimResult AccountSaves::Result(const SaveSet& set, const State& state, const std::string& account, bool switched) const {
  ClaimResult result;
  result.status = SaveClaim::kOurs;
  result.switched = switched;
  result.uncertain = state.uncertain;
  const auto unclaimed = SlotFolder(set.state_root, kUnclaimed);
  for (const char* name : {"user", "steam", "files"}) result.offered = result.offered || IsFolder(unclaimed + "/" + name);
  if (std::find(state.declined.begin(), state.declined.end(), account) != state.declined.end()) result.offered = false;
  return result;
}

ClaimResult AccountSaves::Claim(const SaveSet& set, const std::string& account, const ClaimOptions& options) {
  std::lock_guard<std::mutex> lock(mutex_);
  ClaimResult result;
  if (set.state_root.empty() || !IsSlot(account)) return result;
  // With no bottle there is nothing to swap yet: the owner stays as recorded, for the bottle that comes.
  if (set.prefix_root.empty() || !IsFolder(set.prefix_root + "/drive_c")) return result;
  auto state = Load(set.state_root);
  const auto failed = [&](std::string message) {
    Log("account saves failed: " + message);
    result.status = SaveClaim::kFailed;
    result.message = std::move(message);
    return result;
  };
  std::string message;
  bool switched = false;
  if (state.moving) {
    Log("account saves finish an earlier switch");
    if (!Finish(set, &state, true, &message)) return failed(message);
    switched = true;
  }
  if (!state.known) {
    state.owner = BaselineAccount(set.state_root);
    // Once somebody was asked, the question stands: a game set up again since then says nothing about who played before.
    const auto asked = set.state_root + "/owner-asked";
    if (state.owner.empty() && !options.fresh && !Exists(asked)) {
      state.owner = Hint(set, account);
      if (!state.owner.empty()) Log("account saves owner taken from the game's Steam settings");
    }
    if (state.owner.empty()) {
      if (options.fresh || !HasSaves(set)) {
        state.owner = account;
      } else if (options.switching) {
        if (!Swap(set, &state, kUnclaimed, account, account, &message)) return failed(message);
        Log("account saves put away without an owner");
        return Result(set, state, account, true);
      } else {
        if (!Exists(asked) && MakeFolders(set.state_root))
          if (FILE* file = std::fopen(asked.c_str(), "wb")) std::fclose(file);
        result.status = SaveClaim::kUnknown;
        return result;
      }
    }
    if (!Save(set.state_root, state)) return failed(Why("Whose saves these are could not be recorded."));
  }
  if (!state.registry && !AdoptRegistry(set, &state, &message)) return failed(message);
  if (state.owner != account) {
    if (!Swap(set, &state, state.owner, account, account, &message)) return failed(message);
    Log("account saves switched");
    switched = true;
  } else if (IsFolder(SlotFolder(set.state_root, account) + "/files")) {
    // Files of the game's own folder that waited for the game to be installed again.
    if (!RestoreLoose(set, SlotFolder(set.state_root, account), &message)) return failed(message);
    ::rmdir(SlotFolder(set.state_root, account).c_str());
  }
  return Result(set, state, account, switched);
}

ClaimResult AccountSaves::Answer(const SaveSet& set, const std::string& account, bool mine) {
  auto result = Claim(set, account);
  if (result.status != SaveClaim::kUnknown && !(result.status == SaveClaim::kOurs && result.offered)) return result;
  std::lock_guard<std::mutex> lock(mutex_);
  auto state = Load(set.state_root);
  std::string message;
  bool ok = true;
  if (result.status == SaveClaim::kUnknown) {
    state.known = true;
    if (mine) {
      state.owner = account;
      ok = Save(set.state_root, state);
      if (!ok) message = Why("Whose saves these are could not be recorded.");
    } else {
      state.declined.push_back(account);
      ok = Swap(set, &state, kUnclaimed, account, account, &message);
    }
  } else if (mine) {
    // This account's own saves since then are kept beside the ones it gets back.
    const auto accounts = set.state_root + "/" + kAccounts;
    state.declined.clear();
    ok = Swap(set, &state, FreeName(accounts, "replaced-"), kUnclaimed, account, &message);
  } else {
    state.declined.push_back(account);
    ok = Save(set.state_root, state);
    if (!ok) message = Why("Whose saves these are could not be recorded.");
  }
  if (!ok) {
    result.status = SaveClaim::kFailed;
    result.message = message;
    return result;
  }
  Log(std::string("account saves answered ") + (mine ? "mine" : "not mine"));
  return Result(set, state, account, true);
}

void AccountSaves::Confirm(const SaveSet& set, const std::string& account) {
  std::lock_guard<std::mutex> lock(mutex_);
  auto state = Load(set.state_root);
  if (!state.known || state.moving || state.owner != account || !state.uncertain) return;
  state.uncertain = false;
  Save(set.state_root, state);
}

void AccountSaves::Forget(const SaveSet& set, bool backups) {
  std::lock_guard<std::mutex> lock(mutex_);
  if (set.state_root.empty()) return;
  for (const std::string name : kSyncFiles)
    if (backups || (name != "backup" && name != "cloud-damaged")) RemoveTree(set.state_root + "/" + name);
}

bool AccountSaves::InPlace(const SaveSet& set, const std::string& account) {
  std::lock_guard<std::mutex> lock(mutex_);
  const auto state = Load(set.state_root);
  return state.known && state.registry && !state.moving && state.owner == account &&
         !IsFolder(SlotFolder(set.state_root, account) + "/files") && !IsFolder(SlotFolder(set.state_root, kUnclaimed));
}

std::string AccountSaves::Owner(const SaveSet& set) {
  std::lock_guard<std::mutex> lock(mutex_);
  const auto state = Load(set.state_root);
  return state.known ? state.owner : BaselineAccount(set.state_root);
}

std::string AccountSaves::SyncFolder(const std::string& state_root, const std::string& account) {
  const auto state = Load(state_root);
  const auto owner = state.known ? state.owner : BaselineAccount(state_root);
  if (!state.moving && (owner == account || (!state.known && owner.empty()))) return state_root;
  if (!IsSlot(account)) return {};
  const auto slot = SlotFolder(state_root, account) + "/sync";
  return IsFolder(slot) ? slot : std::string();
}

}  // namespace playden::runtime
