// SPDX-License-Identifier: GPL-3.0-or-later
// Each store account's saves stay apart on one console (issue 290): switching, unknown owners, games that keep Cloud
// saves in their own folder, uninstalled games, and a switch that stopped half way.
#include "runtime/account_saves.h"

#include <sys/stat.h>
#include <sys/time.h>
#include <unistd.h>

#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <string>

using namespace playden::runtime;
namespace fs = std::filesystem;

#define CHECK(condition)                                                                  \
  do {                                                                                    \
    if (!(condition)) {                                                                   \
      std::fprintf(stderr, "%s:%d: CHECK failed: %s\n", __FILE__, __LINE__, #condition); \
      std::exit(1);                                                                       \
    }                                                                                     \
  } while (false)

namespace {

const std::string kLuke(64, 'a'), kWife(64, 'b');
constexpr const char* kUser = "drive_c/users/prospero";
constexpr const char* kSteam = "drive_c/Program Files (x86)/Steam/userdata/0";

struct Console {
  fs::path root;
  SaveSet set;
  bool index = true;  // the Cloud index lists save.dat in the game's folder
  AccountSaves saves;
  Console()
      : root(fs::temp_directory_path() / ("playden-account-saves-" + std::to_string(::getpid()) + "-" + std::to_string(++count))),
        saves([this](const SaveSet& from, const std::string& folder) -> std::optional<std::vector<AccountSaves::LooseFile>> {
          if (!index || !fs::exists(folder + "/cloud-index.txt")) return std::nullopt;
          std::vector<AccountSaves::LooseFile> files;
          if (fs::exists(from.game_root + "/save.dat")) files.push_back({true, "save.dat"});
          return files;
        }, {}, [](std::uint64_t id) { return id == 1 ? kLuke : id == 2 ? kWife : std::string(); }) {
    set = {(root / "state/1145350").string(), (root / "bottle/library/prefixes/game").string(), (root / "game").string()};
    fs::create_directories(set.game_root);
    Bottle();
  }
  ~Console() { fs::remove_all(root); }
  void Bottle() {
    fs::create_directories(set.prefix_root + "/" + kUser + "/Saved Games");
    fs::create_directories(set.prefix_root + "/" + kUser + "/AppData/LocalLow");
  }
  void Write(const std::string& path, const std::string& text) {
    fs::create_directories(fs::path(path).parent_path());
    std::ofstream(path, std::ios::binary) << text;
  }
  std::string Read(const std::string& path) {
    std::ifstream file(path, std::ios::binary);
    return std::string(std::istreambuf_iterator<char>(file), {});
  }
  std::string User(const std::string& path) { return set.prefix_root + "/" + kUser + "/" + path; }
  std::string State(const std::string& path) { return set.state_root + "/" + path; }
  void Baseline(const std::string& account) { Write(State("cloud-baseline.txt"), "version=1\naccount=" + account + "\nchange=4\n"); }
  static int count;
};
int Console::count = 0;

// The case of issue 290: one player's saves are never in the other's bottle, and both come back unharmed.
void EachAccountSeesItsOwnSaves() {
  Console c;
  CHECK(c.saves.Claim(c.set, kLuke).status == SaveClaim::kOurs);  // nothing there yet: no question
  c.Write(c.User("Saved Games/Hades II/Profile1.sav"), "luke");
  c.Write(c.set.prefix_root + "/" + kSteam + "/1145350/remote/slot", "luke-remote");
  c.Write(c.set.game_root + "/save.dat", "luke-game");
  c.Write(c.set.game_root + "/game.exe", "program");
  c.Write(c.State("cloud-index.txt"), "luke-index");
  c.Write(c.State("backup/100/prefix/x"), "luke-backup");
  c.Write((c.root / "bottle.saves/users/a.sav").string(), "luke-copy");
  c.Baseline(kLuke);

  const auto wife = c.saves.Claim(c.set, kWife);
  CHECK(wife.status == SaveClaim::kOurs && wife.switched && !wife.offered && !wife.uncertain);
  CHECK(!fs::exists(c.User("Saved Games/Hades II")));
  CHECK(!fs::exists(c.set.prefix_root + "/" + kSteam));
  CHECK(!fs::exists(c.set.game_root + "/save.dat"));
  CHECK(c.Read(c.set.game_root + "/game.exe") == "program");  // the game itself is shared
  CHECK(!fs::exists(c.root / "bottle.saves"));
  CHECK(!fs::exists(c.State("cloud-baseline.txt")) && !fs::exists(c.State("backup")));
  CHECK(fs::is_directory(c.User("AppData/LocalLow")) && fs::is_directory(c.User("Documents")));  // Unity stops without it
  CHECK(c.saves.Owner(c.set) == kWife);
  CHECK(AccountSaves::SyncFolder(c.set.state_root, kWife) == c.set.state_root);
  CHECK(c.Read(AccountSaves::SyncFolder(c.set.state_root, kLuke) + "/cloud-index.txt") == "luke-index");

  c.Write(c.User("Saved Games/Hades II/Profile1.sav"), "wife");
  c.Write(c.State("cloud-index.txt"), "wife-index");
  CHECK(c.saves.Claim(c.set, kLuke).switched);
  CHECK(c.Read(c.User("Saved Games/Hades II/Profile1.sav")) == "luke");
  CHECK(c.Read(c.set.prefix_root + "/" + kSteam + "/1145350/remote/slot") == "luke-remote");
  CHECK(c.Read(c.set.game_root + "/save.dat") == "luke-game");
  CHECK(c.Read(c.State("backup/100/prefix/x")) == "luke-backup");
  CHECK(c.Read((c.root / "bottle.saves/users/a.sav").string()) == "luke-copy");
  const auto again = c.saves.Claim(c.set, kLuke);
  CHECK(again.status == SaveClaim::kOurs && !again.switched);
  CHECK(c.saves.Claim(c.set, kWife).switched);
  CHECK(c.Read(c.User("Saved Games/Hades II/Profile1.sav")) == "wife");
}

// Saves from before owners were recorded belong to the account that last synced them.
void OlderSavesFollowTheirLastSync() {
  Console c;
  c.Write(c.User("Saved Games/a.sav"), "luke");
  c.Baseline(kLuke);
  CHECK(c.saves.Owner(c.set) == kLuke);
  const auto wife = c.saves.Claim(c.set, kWife);
  CHECK(wife.status == SaveClaim::kOurs && wife.switched && !fs::exists(c.User("Saved Games/a.sav")));
  // No index said which files in the game's folder are saves, so her first upload asks.
  CHECK(wife.uncertain && c.saves.Claim(c.set, kWife).uncertain);
  c.saves.Confirm(c.set, kLuke);  // not the account in place
  CHECK(c.saves.Claim(c.set, kWife).uncertain);
  c.saves.Confirm(c.set, kWife);
  CHECK(!c.saves.Claim(c.set, kWife).uncertain);
}

// Nobody is known to own the saves: nothing moves until the player answers.
void UnknownOwnerIsAsked() {
  Console c;
  c.Write(c.User("Saved Games/a.sav"), "whose");
  CHECK(c.saves.Claim(c.set, kWife).status == SaveClaim::kUnknown);
  CHECK(c.Read(c.User("Saved Games/a.sav")) == "whose" && !fs::exists(c.State("saves-owner.txt")));
  const auto answered = c.saves.Answer(c.set, kWife, false);
  CHECK(answered.status == SaveClaim::kOurs && !answered.offered && !fs::exists(c.User("Saved Games/a.sav")));
  c.Write(c.User("Saved Games/a.sav"), "wife");
  CHECK(!c.saves.Claim(c.set, kWife).offered);  // asked once
  // The other player is offered them, and gets them with what they played since kept aside.
  CHECK(c.saves.Claim(c.set, kLuke).offered);
  c.Write(c.User("Saved Games/a.sav"), "luke-new");
  CHECK(c.saves.Answer(c.set, kLuke, true).status == SaveClaim::kOurs);
  CHECK(c.Read(c.User("Saved Games/a.sav")) == "whose");
  CHECK(!c.saves.Claim(c.set, kLuke).offered);
  CHECK(c.Read(c.State("accounts/replaced-1/user/Saved Games/a.sav")) == "luke-new");
  CHECK(c.saves.Claim(c.set, kWife).status == SaveClaim::kOurs && c.Read(c.User("Saved Games/a.sav")) == "wife");

  Console mine;
  mine.Write(mine.User("Saved Games/a.sav"), "mine");
  CHECK(mine.saves.Answer(mine.set, kLuke, true).status == SaveClaim::kOurs);
  CHECK(mine.saves.Owner(mine.set) == kLuke && mine.Read(mine.User("Saved Games/a.sav")) == "mine");
}

// The account changed while saves had no owner: the new one must not see them, also from the Home screen.
void SwitchingHidesUnownedSaves() {
  Console c;
  c.Write(c.User("Saved Games/a.sav"), "whose");
  const auto wife = c.saves.Claim(c.set, kWife, {false, true});
  CHECK(wife.status == SaveClaim::kOurs && wife.offered && !fs::exists(c.User("Saved Games/a.sav")));
  CHECK(!c.saves.Answer(c.set, kWife, false).offered);
  CHECK(c.saves.Answer(c.set, kLuke, true).status == SaveClaim::kOurs);
  CHECK(c.Read(c.User("Saved Games/a.sav")) == "whose");
  // A bottle Playden just made holds nobody's saves, whatever setup wrote there.
  Console made;
  made.Write(made.User("AppData/Local/setup.log"), "x");
  CHECK(made.saves.Claim(made.set, kLuke, {true, false}).status == SaveClaim::kOurs);
}

// A game with no bottle keeps its recorded owner, and saves from its own folder wait for it to be installed.
void UninstalledGames() {
  Console c;
  CHECK(c.saves.Claim(c.set, kLuke).status == SaveClaim::kOurs);
  c.Write(c.State("cloud-index.txt"), "luke-index");
  c.Write(c.set.game_root + "/save.dat", "luke-game");
  CHECK(c.saves.Claim(c.set, kWife).switched);
  auto gone = c.set;
  gone.prefix_root.clear();
  CHECK(c.saves.Claim(gone, kLuke).status == SaveClaim::kLater && c.saves.Owner(c.set) == kWife);
  auto kept = c.set;
  kept.game_root.clear();  // only the kept bottle is left
  CHECK(c.saves.Claim(kept, kLuke).switched && !fs::exists(c.set.game_root + "/save.dat"));
  CHECK(c.saves.Claim(c.set, kLuke).status == SaveClaim::kOurs && c.Read(c.set.game_root + "/save.dat") == "luke-game");
  // Deleting one account's saves leaves the other's.
  c.Write(c.User("Saved Games/a.sav"), "luke");
  CHECK(c.saves.Claim(c.set, kWife).switched);
  fs::remove_all(c.root / "bottle");
  c.saves.Forget(c.set, true);
  c.Bottle();
  CHECK(c.saves.Claim(c.set, kLuke).switched && c.Read(c.User("Saved Games/a.sav")) == "luke");
}

// Playden stopped between two steps of a switch, at every point: the next claim ends in the same place.
void InterruptedSwitchFinishes() {
  for (int stop = 0; stop < 3; ++stop) {
    Console c;
    CHECK(c.saves.Claim(c.set, kLuke).status == SaveClaim::kOurs);
    c.Write(c.User("Saved Games/a.sav"), "luke");
    c.Write(c.State("cloud-index.txt"), "luke-index");
    c.Write(c.set.game_root + "/save.dat", "luke-game");
    const auto slot = c.State("accounts/" + kLuke);
    c.Write(c.State("accounts/" + kWife + "/user/Saved Games/a.sav"), "wife");
    std::string text = "version=1\nowner=" + kLuke + "\nfrom=" + kLuke + "\nto=" + kWife + "\nnext=" + kWife + "\n";
    if (stop >= 1) {
      fs::create_directories(slot + "/sync");
      fs::rename(c.User(""), slot + "/user");
      fs::rename(c.State("cloud-index.txt"), slot + "/sync/cloud-index.txt");
    }
    if (stop == 1) c.Write(c.User("Saved Games/a.sav"), "home");  // started from Home meanwhile
    if (stop == 2) {
      fs::create_directories(slot + "/files/game");
      fs::rename(c.set.game_root + "/save.dat", slot + "/files/game/save.dat");
      text += "parked=1\n";
    }
    c.Write(c.State("saves-owner.txt"), text);
    const auto claimed = c.saves.Claim(c.set, kWife);
    CHECK(claimed.status == SaveClaim::kOurs && claimed.switched);
    CHECK(c.Read(c.User("Saved Games/a.sav")) == "wife" && !fs::exists(c.set.game_root + "/save.dat"));
    if (stop == 1) CHECK(c.Read(slot + "/aside-1/user/Saved Games/a.sav") == "home");
    CHECK(c.saves.Claim(c.set, kLuke).switched);
    CHECK(c.Read(c.User("Saved Games/a.sav")) == "luke" && c.Read(c.set.game_root + "/save.dat") == "luke-game");
  }
}

// Saves that can't be put away stay where they are, and the claim says so rather than showing them to the other account.
void FailureKeepsEverything() {
  if (::geteuid() == 0) return;  // root ignores the folder's mode
  Console c;
  CHECK(c.saves.Claim(c.set, kLuke).status == SaveClaim::kOurs);
  c.Write(c.User("Saved Games/a.sav"), "luke");
  const auto users = c.set.prefix_root + "/drive_c/users";
  CHECK(::chmod(users.c_str(), 0500) == 0);
  const auto refused = c.saves.Claim(c.set, kWife);
  CHECK(refused.status == SaveClaim::kFailed && !refused.message.empty());
  CHECK(::chmod(users.c_str(), 0700) == 0);
  CHECK(c.Read(c.User("Saved Games/a.sav")) == "luke");
  CHECK(c.saves.Claim(c.set, kWife).status == SaveClaim::kOurs && !fs::exists(c.User("Saved Games/a.sav")));
}

}  // namespace

constexpr const char* kSettings = "Game_Data/Plugins/x86_64/steam_settings";

// The first console test: a game without Steam Cloud, last played by one account, opened by the other. Nobody is asked,
// the game's log is no save, and the registry where it keeps its progress follows the account.
void LastPlayerOwnsUnrecordedSaves() {
  Console console;
  const auto user = console.set.prefix_root + "/" + kUser;
  const auto registry = console.set.prefix_root + "/user.reg";
  console.Write(user + "/AppData/LocalLow/Studio/Game/save.dat", "luke's");
  // Playden set the game up again for the wife when she signed in, and noted who it was set up for before. The
  // emulator's own copy of its settings names nobody, as on the console.
  console.Write(console.set.game_root + "/" + kSettings + "/configs.user.ini",
                "[user::general]\naccount_name=wife\naccount_steamid=2\nlanguage=english\n");
  console.Write(console.set.game_root + "/" + kSettings + "/previous-account.txt", "account_steamid=1\n");
  console.Write(console.set.prefix_root + "/" + kSteam + "/settings/configs.user.ini", "[user::general]\nip_country=US\n");
  console.Write(registry,
                "WINE REGISTRY Version 2\n;; All keys relative to \\\\User\\\\S-1-5-21-0-0-0-1000\n\n#arch=win64\n\n"
                "[Control Panel\\\\Desktop] 1700000000\n\"FontSmoothing\"=\"2\"\n\n"
                "[Software\\\\Studio\\\\Game] 1700000000\n\"Progress_h123\"=dword:00000007\n\n"
                "[Software\\\\Wine\\\\DllOverrides] 1700000000\n\"dxgi\"=\"native\"\n\n"
                "[Software\\\\Winery] 1700000000\n\"x\"=\"y\"\n");
  const auto lukes_registry = console.Read(registry);

  // The wife opens Playden: the saves are known to be Luke's, so she isn't asked and sees none of them.
  auto claim = console.saves.Claim(console.set, kWife);
  CHECK(claim.status == SaveClaim::kOurs && claim.switched && !claim.offered);
  CHECK(!fs::exists(user + "/AppData/LocalLow/Studio"));
  CHECK(console.saves.Owner(console.set) == kWife);
  const auto hers = console.Read(registry);
  CHECK(console.Read(console.set.state_root + "/registry-before-accounts") == lukes_registry);  // as it was, for good
  CHECK(hers.find("Progress_h123") == std::string::npos && hers.find("Winery") == std::string::npos);
  CHECK(hers.find("[Software\\\\Wine\\\\DllOverrides]") != std::string::npos && hers.find("FontSmoothing") != std::string::npos &&
        hers.rfind("WINE REGISTRY Version 2", 0) == 0);
  // She plays: her progress is hers.
  console.Write(registry, hers + "\n[Software\\\\Studio\\\\Game] 1700000001\n\"Progress_h123\"=dword:00000001\n");
  const auto her_registry = console.Read(registry);

  // Luke is back: his save and his registry, byte for byte.
  claim = console.saves.Claim(console.set, kLuke);
  CHECK(claim.status == SaveClaim::kOurs && claim.switched);
  CHECK(console.Read(user + "/AppData/LocalLow/Studio/Game/save.dat") == "luke's");
  CHECK(console.Read(registry) == lukes_registry);
  claim = console.saves.Claim(console.set, kWife);
  CHECK(console.Read(registry) == her_registry);
  CHECK(console.Read(console.set.state_root + "/registry-before-accounts") == lukes_registry);
}

// A game's log and the emulator's settings are not saves: with only those, nobody is asked whose they are.
void LogsAreNotSaves() {
  Console console;
  const auto user = console.set.prefix_root + "/" + kUser;
  console.Write(user + "/AppData/LocalLow/Studio/Game/Player.log", "log");
  console.Write(user + "/AppData/LocalLow/Studio/Game/Player-prev.log", "log");
  const auto claim = console.saves.Claim(console.set, kWife);
  CHECK(claim.status == SaveClaim::kOurs && !claim.switched);
}

// The console after the first test: Luke's saves were put away as nobody's by the build before this one, the registry
// was never swapped, and Luke is the one signed in again. His registry stays his whatever he answers, the wife starts
// without his game keys, and a copy of the registry as it was is kept.
void PutAwaySavesFindTheirOwner() {
  Console console;
  const auto user = console.set.prefix_root + "/" + kUser;
  const auto registry = console.set.prefix_root + "/user.reg";
  const auto unclaimed = console.set.state_root + "/accounts/unclaimed";
  console.Write(registry, "WINE REGISTRY Version 2\n\n[Software\\\\Studio\\\\Game] 1700000000\n\"Progress\"=dword:00000007\n");
  const auto lukes_registry = console.Read(registry);
  struct timeval old[2] = {{1'700'000'000, 0}, {1'700'000'000, 0}};
  CHECK(::utimes(registry.c_str(), old) == 0);
  console.Write(unclaimed + "/user/AppData/LocalLow/Studio/Game/save.dat", "luke's");
  console.Write(unclaimed + "/steam/settings/configs.user.ini", "[user::general]\nip_country=US\n");
  // The wife's own (empty) folders, put away when Luke signed in again: newer than the registry.
  console.Write(console.set.state_root + "/accounts/" + kWife + "/user/Saved Games/desktop.ini", "");
  console.Write(console.set.state_root + "/saves-owner.txt", "version=1\nowner=" + kLuke + "\ndeclined=" + kWife + "\n");

  auto claim = console.saves.Claim(console.set, kLuke);
  CHECK(claim.status == SaveClaim::kOurs && !claim.switched && claim.offered);
  CHECK(console.Read(registry) == lukes_registry);
  CHECK(console.Read(console.set.state_root + "/registry-before-accounts") == lukes_registry);
  CHECK(!fs::exists(console.set.state_root + "/accounts/" + kWife + "/registry"));

  CHECK(console.saves.Answer(console.set, kLuke, true).status == SaveClaim::kOurs);
  CHECK(console.Read(user + "/AppData/LocalLow/Studio/Game/save.dat") == "luke's");
  CHECK(console.Read(registry) == lukes_registry);
  CHECK(!fs::exists(unclaimed + "/user"));

  claim = console.saves.Claim(console.set, kWife);
  CHECK(claim.status == SaveClaim::kOurs && claim.switched && !claim.offered);
  CHECK(console.Read(registry).find("Progress") == std::string::npos);
  CHECK(!fs::exists(user + "/AppData/LocalLow/Studio"));
  claim = console.saves.Claim(console.set, kLuke);
  CHECK(console.Read(registry) == lukes_registry && console.Read(user + "/AppData/LocalLow/Studio/Game/save.dat") == "luke's");
}

// A game still set up for the account that played it (nobody signed in since): the saves are that account's, and a
// game that only saves in the registry is not handed to whoever asks first.
void GameSetUpForAnotherAccount() {
  Console console;
  const auto registry = console.set.prefix_root + "/user.reg";
  console.Write(console.set.game_root + "/" + kSettings + "/configs.user.ini", "[user::general]\naccount_steamid=1\n");
  console.Write(registry, "WINE REGISTRY Version 2\n\n[Software\\\\Studio\\\\Game] 1700000000\n\"Progress\"=dword:00000007\n");
  const auto lukes_registry = console.Read(registry);
  auto claim = console.saves.Claim(console.set, kWife);
  CHECK(claim.status == SaveClaim::kOurs && claim.switched);
  CHECK(console.Read(registry).find("Progress") == std::string::npos);
  claim = console.saves.Claim(console.set, kLuke);
  CHECK(console.Read(registry) == lukes_registry);

  // Set up for the one who asks and nobody before: theirs.
  Console own;
  own.Write(own.set.game_root + "/" + kSettings + "/configs.user.ini", "[user::general]\naccount_steamid=2\n");
  own.Write(own.set.prefix_root + "/" + kUser + "/Saved Games/a.sav", "hers");
  claim = own.saves.Claim(own.set, kWife);
  CHECK(claim.status == SaveClaim::kUnknown);  // nothing says they aren't somebody else's from before: asked
  // She doesn't answer, and the other account signs in: the game is set up again and the note now names her. The
  // question stands, and the saves are not taken for hers.
  own.Write(own.set.game_root + "/" + kSettings + "/configs.user.ini", "[user::general]\naccount_steamid=1\n");
  own.Write(own.set.game_root + "/" + kSettings + "/previous-account.txt", "account_steamid=2\n");
  claim = own.saves.Claim(own.set, kLuke);
  CHECK(claim.status == SaveClaim::kUnknown && own.Read(own.set.prefix_root + "/" + kUser + "/Saved Games/a.sav") == "hers");

  // The same with progress only in the registry, and the settings deep in an Unreal game's folders.
  Console registry_only;
  registry_only.Write(registry_only.set.prefix_root + "/user.reg",
                      "WINE REGISTRY Version 2\n\n[Software\\\\Wine\\\\Fonts] 1\n\n[Software\\\\Studio\\\\Game] 1\n\"P\"=dword:00000007\n");
  CHECK(registry_only.saves.Claim(registry_only.set, kWife).status == SaveClaim::kUnknown);
  fs::remove(registry_only.set.state_root + "/owner-asked");  // as if nobody had been asked yet
  registry_only.Write(registry_only.set.game_root + "/Engine/Binaries/ThirdParty/Steamworks/Steamv153/Win64/steam_settings/configs.user.ini",
                      "account_steamid=1\n");
  CHECK(registry_only.saves.Claim(registry_only.set, kWife).status == SaveClaim::kOurs);
  CHECK(registry_only.Read(registry_only.set.prefix_root + "/user.reg").find("Studio") == std::string::npos);
  // The first owner came back before the owner was recorded: the note names them, and they keep their own.
  Console back;
  back.Write(back.set.game_root + "/" + kSettings + "/configs.user.ini", "account_steamid=1\n");
  back.Write(back.set.game_root + "/" + kSettings + "/previous-account.txt", "account_steamid=1\n");
  back.Write(back.set.prefix_root + "/" + kUser + "/Saved Games/a.sav", "luke's");
  claim = back.saves.Claim(back.set, kLuke);
  CHECK(claim.status == SaveClaim::kOurs && !claim.switched && back.Read(back.set.prefix_root + "/" + kUser + "/Saved Games/a.sav") == "luke's");
}

int main() {
  LastPlayerOwnsUnrecordedSaves();
  LogsAreNotSaves();
  PutAwaySavesFindTheirOwner();
  GameSetUpForAnotherAccount();
  EachAccountSeesItsOwnSaves();
  OlderSavesFollowTheirLastSync();
  UnknownOwnerIsAsked();
  SwitchingHidesUnownedSaves();
  UninstalledGames();
  InterruptedSwitchFinishes();
  FailureKeepsEverything();
  std::puts("account saves tests passed");
}
