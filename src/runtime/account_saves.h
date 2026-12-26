// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include <cstdint>
#include <functional>
#include <mutex>
#include <optional>
#include <string>
#include <vector>

namespace playden::runtime {

// One game's saves on this console, as the account in use sees them.
struct SaveSet {
  std::string state_root;   // the game's save state folder; outlives an uninstall
  std::string prefix_root;  // the bottle (the folder holding drive_c); empty while the game has none
  std::string game_root;    // the installed game; empty for an uninstalled game's kept bottle
};

enum class SaveClaim {
  kOurs,     // the saves in place are this account's
  kUnknown,  // saves are here, and nothing says which account they belong to: the player is asked first
  kLater,    // no bottle to look at yet, or no account to give the saves to
  kFailed,   // they could not be put in place; message says why, and nothing was deleted
};

struct ClaimResult {
  SaveClaim status = SaveClaim::kLater;
  bool switched = false;       // another account's saves were put away and this one's brought back
  bool offered = false;        // saves without an owner were put away earlier, and this account hasn't said if they are its own
  bool uncertain = false;      // a file in the game's own folder may still be another account's: ask before the first upload
  std::string message;
};

struct ClaimOptions {
  bool fresh = false;     // the bottle was just made: whatever is in it is not a save of somebody else
  bool switching = false;  // the console just changed accounts: saves with no known owner are put away, not left in view
};

// Keeps each store account's saves apart. Only one account's saves are in place (in the bottle's Windows user folder,
// the Steam emulator's storage, and the Cloud save files a game keeps elsewhere); every other account's wait in
// <state_root>/accounts/<account key>, together with what Cloud sync knew about them. Claim swaps them.
//
// The bottle's user.reg (the Windows registry of the player, where some games keep settings and progress) is kept per
// account too. An account without one gets a copy with every other program's keys left out.
//
// Nothing here deletes a save: what is in the way is put aside in the account's folder. A swap is written down first
// (saves-owner.txt) and finished by the next Claim when Playden stopped in the middle. The caller makes sure the
// game isn't running. Safe to call from several threads.
class AccountSaves {
 public:
  // A Cloud save file outside the Windows user folder and the emulator's storage.
  struct LooseFile {
    bool in_game = false;  // relative to game_root, else to prefix_root
    std::string path;
  };
  // The loose files of a game, from the Cloud index in `index_folder`; nothing when there is no index to tell.
  using LooseFiles = std::function<std::optional<std::vector<LooseFile>>(const SaveSet&, const std::string& index_folder)>;

  // The key of a Steam ID, as Claim's `account`. With it, the Steam ID a game was last set up for (the emulator's
  // configs.user.ini) says whose saves without a recorded owner are, and nobody is asked.
  using AccountKey = std::function<std::string(std::uint64_t)>;

  explicit AccountSaves(LooseFiles loose = {}, std::function<void(const std::string&)> log = {}, AccountKey key = {});

  // Puts `account`'s saves in place. `account` is an opaque key (steam::cloud::AccountKey), never a name or ID.
  ClaimResult Claim(const SaveSet& set, const std::string& account, const ClaimOptions& options = {});
  // The player's answer for saves without an owner: their own, or somebody else's (put away, and offered to the other
  // accounts that play this game).
  ClaimResult Answer(const SaveSet& set, const std::string& account, bool mine);
  // The player confirmed this account for everything in place (ClaimResult::uncertain).
  void Confirm(const SaveSet& set, const std::string& account);
  // Forgets what Cloud sync knew about the saves in place, for saves the player deleted. backups: their older versions too.
  // The other accounts' saves stay.
  void Forget(const SaveSet& set, bool backups);
  // Whether `account`'s saves are in place with nothing left to move: Claim would change nothing.
  bool InPlace(const SaveSet& set, const std::string& account);
  // Whose saves are in place: empty when unknown.
  std::string Owner(const SaveSet& set);
  // Where the sync files of `account` are now: the state folder itself or its own folder. Empty when it has none here.
  static std::string SyncFolder(const std::string& state_root, const std::string& account);

 private:
  struct State;
  struct Item;
  static State Load(const std::string& state_root);
  static bool Save(const std::string& state_root, const State& state);
  std::vector<Item> Items(const SaveSet& set) const;
  bool HasSaves(const SaveSet& set) const;
  std::string Hint(const std::string& prefix_root, const std::string& slot) const;
  bool AdoptRegistry(const SaveSet& set, State* state, std::string* message);
  bool Swap(const SaveSet& set, State* state, const std::string& from, const std::string& to, const std::string& owner,
            std::string* message);
  bool Finish(const SaveSet& set, State* state, bool resuming, std::string* message);
  bool Park(const SaveSet& set, State* state, bool resuming, std::string* message);
  bool Restore(const SaveSet& set, const std::string& slot, std::string* message);
  bool RestoreLoose(const SaveSet& set, const std::string& slot, std::string* message);
  ClaimResult Result(const SaveSet& set, const State& state, const std::string& account, bool switched) const;
  void Log(const std::string& line) const;

  std::mutex mutex_;
  LooseFiles loose_;
  std::function<void(const std::string&)> log_;
  AccountKey key_;
};

}  // namespace playden::runtime
