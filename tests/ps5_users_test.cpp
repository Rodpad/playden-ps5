// SPDX-License-Identifier: GPL-3.0-or-later
// Each PS5 user has their own Playden, nobody opens somebody else's by accident, and a game's Home tile started by another
// PS5 user goes through Playden.
#include "home-guard/guard.h"
#include "homebrew/after_game_upload.hpp"
#include "platform/ps5/home_guard.h"
#include "homebrew/home_start.hpp"
#include "runtime/ps5_users.h"

#include <sys/stat.h>
#include <unistd.h>

#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <string>
#include <vector>

using namespace playden::runtime;
namespace fs = std::filesystem;
using Status = Ps5UserData::Status;

#define CHECK(x) do { if (!(x)) { std::fprintf(stderr, "%s:%d: CHECK failed: %s\n", __FILE__, __LINE__, #x); std::exit(1); } } while (0)

namespace {

constexpr Ps5UserId kLuke = 0x10a3b2c1, kWife = 0x1f000002, kGuest = 0x00000003;

struct Folder {
  fs::path root;
  Folder() : root(fs::temp_directory_path() / ("playden-ps5-users-" + std::to_string(::getpid()) + "-" + std::to_string(++count))) {
    fs::create_directories(root);
  }
  ~Folder() { fs::remove_all(root); }
  void Write(const std::string& name, const std::string& text) const {
    fs::create_directories((root / name).parent_path());
    std::ofstream(root / name) << text;
  }
  static int count;
};
int Folder::count = 0;

void FreshInstallBelongsToWhoOpensItFirst() {
  Folder shared;
  auto luke = FindPs5UserData(shared.root, kLuke);
  CHECK(luke.status == Status::kReady && luke.first && luke.root == shared.root);
  CHECK(FirstPs5User(shared.root) == kLuke);
  const auto wife = FindPs5UserData(shared.root, kWife);
  CHECK(wife.status == Status::kReady && !wife.first && wife.root == shared.root / "ps5-users/1f000002");
  struct stat info {};
  CHECK(::stat(wife.root.c_str(), &info) == 0 && (info.st_mode & 0777) == 0777);
  luke = FindPs5UserData(shared.root, kLuke);
  CHECK(luke.root == shared.root);
}

void ExistingSetupIsAskedAbout() {
  for (const char* file : {"session.v1", "saved-sessions.v1", "preferences.conf", "gog/session", "epic/session"}) {
    Folder shared;
    shared.Write(file, "x");
    CHECK(FindPs5UserData(shared.root, kWife).status == Status::kAsk);
    CHECK(FirstPs5User(shared.root) == kNoPs5User);
  }
  Folder shared;
  shared.Write("session.v1", "luke");
  // Not the wife's: they start fresh, and the setup still waits for its owner.
  auto wife = AnswerPs5User(shared.root, kWife, false);
  CHECK(wife.status == Status::kReady && !wife.first && !fs::exists(wife.root / "session.v1"));
  // Nobody signed in there yet, so a slip can be put right; after a sign-in nobody asks again.
  CHECK(FindPs5UserData(shared.root, kWife).status == Status::kAsk);
  shared.Write("ps5-users/1f000002/session.v1", "wife");
  CHECK(FindPs5UserData(shared.root, kWife).root == wife.root);
  CHECK(FindPs5UserData(shared.root, kLuke).status == Status::kAsk);
  const auto luke = AnswerPs5User(shared.root, kLuke, true);
  CHECK(luke.status == Status::kReady && luke.first && luke.root == shared.root);
  CHECK(FindPs5UserData(shared.root, kLuke).root == shared.root);
  CHECK(FindPs5UserData(shared.root, kWife).root == wife.root);
  CHECK(FindPs5UserData(shared.root, kGuest).root == shared.root / "ps5-users/00000003");
}

void NobodyGetsAnothersOnFailure() {
  Folder shared;
  CHECK(FindPs5UserData(shared.root, kNoPs5User).status == Status::kFailed);
  CHECK(FindPs5UserData(shared.root, kUnclaimedPs5User).status == Status::kFailed);
  CHECK(!fs::exists(shared.root / "ps5-owner.v1"));
  // A damaged owner file: asked, not claimed.
  shared.Write("ps5-owner.v1", "?");
  CHECK(FindPs5UserData(shared.root, kLuke).status == Status::kAsk);
  CHECK(AnswerPs5User(shared.root, kLuke, true).first);
  // Something in the way of the folder: refused rather than opening Luke's.
  shared.Write("ps5-users", "a file");
  const auto wife = FindPs5UserData(shared.root, kWife);
  CHECK(wife.status == Status::kFailed && !wife.message.empty() && wife.root.empty());
}

void SaveSlots() {
  Folder shared;
  CHECK(Ps5UserSaveSlot(shared.root, kLuke) == "ps5-10a3b2c1");
  AnswerPs5User(shared.root, kLuke, true);
  CHECK(Ps5UserSaveSlot(shared.root, kLuke) == "ps5-first");
  CHECK(Ps5UserSaveSlot(shared.root, kWife) == "ps5-1f000002");
}

void TitleUsers() {
  Folder state;
  CHECK(!ReadTitleUser(state.root, "FAKE78001"));
  const std::string key(64, 'a');
  CHECK(WriteTitleUser(state.root, "FAKE78001", {kLuke, key}));
  CHECK((*ReadTitleUser(state.root, "FAKE78001") == TitleUser{kLuke, key}));
  CHECK(WriteTitleUser(state.root, "FAKE78001", {kUnclaimedPs5User, ""}));
  CHECK((*ReadTitleUser(state.root, "FAKE78001") == TitleUser{kUnclaimedPs5User, ""}));
  CHECK(!WriteTitleUser(state.root, "../FAKE78001", {kLuke, ""}));
  CHECK(!WriteTitleUser(state.root, "FAKE77031", {kLuke, ""}));
  CHECK(!WriteTitleUser(state.root, "FAKE78001", {kNoPs5User, ""}));
  RemoveTitleUser(state.root, "FAKE78001");
  CHECK(!ReadTitleUser(state.root, "FAKE78001"));
  // The file the guard looks for is the one Playden writes.
  CHECK(std::string(GUARD_AFTER_GAME_DIR) == std::string(GUARD_STATE_DIR) + "/after-game");
  CHECK(SetOpenAfterGame(state.root, kLuke, false) && !std::filesystem::exists(state.root / "after-game" / Ps5UserText(kLuke)));
  CHECK(SetOpenAfterGame(state.root, kLuke, true) && std::filesystem::exists(state.root / "after-game" / Ps5UserText(kLuke)));
  CHECK(!std::filesystem::exists(state.root / "after-game" / Ps5UserText(kWife)));
  CHECK(SetOpenAfterGame(state.root, kLuke, false) && !std::filesystem::exists(state.root / "after-game" / Ps5UserText(kLuke)));
  CHECK(!SetOpenAfterGame(state.root, kNoPs5User, true));
  // Opened by the guard after a game: once, for that user, and only just now.
  CHECK(std::string(GUARD_AFTER_GAME_START_PATH) == std::string(GUARD_STATE_DIR) + "/after-game-start");
  CHECK(!TakeAfterGameStart(state.root, kLuke, 1000));
  state.Write("after-game-start", "10a3b2c1 1000\n");
  CHECK(TakeAfterGameStart(state.root, kLuke, 1010) && !TakeAfterGameStart(state.root, kLuke, 1010));
  state.Write("after-game-start", "10a3b2c1 1000\n");
  CHECK(!TakeAfterGameStart(state.root, kWife, 1010) && !fs::exists(state.root / "after-game-start"));
  state.Write("after-game-start", "10a3b2c1 1000\n");
  CHECK(!TakeAfterGameStart(state.root, kLuke, 1100));
  state.Write("after-game-start", "garbage\n");
  CHECK(!TakeAfterGameStart(state.root, kLuke, 1000));
  // What Playden does then (homebrew/after_game_upload.hpp).
  {
    using playden::homebrew::AfterGameFacts;
    using playden::homebrew::AfterGameUpload;
    AfterGameFacts facts;
    facts.signed_in = true;
    CHECK(!AfterGameUpload(facts).done);  // the sync has not run
    facts.busy = false;
    facts.quiet_seconds = 1;
    CHECK(!AfterGameUpload(facts).done);  // something may still follow
    facts.quiet_seconds = 3;
    facts.uploaded = 1;
    CHECK(AfterGameUpload(facts).done && AfterGameUpload(facts).text == "Saves uploaded to Steam Cloud.");
    facts.questions = 1;
    CHECK(AfterGameUpload(facts).text == "Saves not uploaded: open Playden to choose which saves to keep.");
    facts = {};
    facts.signed_in = true;
    facts.busy = false;
    facts.quiet_seconds = 5;
    CHECK(AfterGameUpload(facts).done && AfterGameUpload(facts).text.empty());  // nothing changed: nothing to say
    facts.failed = 1;
    CHECK(AfterGameUpload(facts).text.find("could not be reached") != std::string::npos);
    facts = {};
    facts.elapsed_seconds = 44;
    CHECK(!AfterGameUpload(facts).done);
    facts.elapsed_seconds = 45;
    CHECK(AfterGameUpload(facts).done && AfterGameUpload(facts).text.find("not signed in") != std::string::npos);
    facts = {};
    facts.signed_in = true;
    facts.elapsed_seconds = 180;  // still busy: Playden does not stay in the way
    CHECK(AfterGameUpload(facts).done && AfterGameUpload(facts).text.find("not uploaded yet") != std::string::npos);
    facts.auto_sync = false;
    CHECK(AfterGameUpload(facts).done && AfterGameUpload(facts).text.empty());
  }
  // The guard reads what Playden writes, where it writes it.
  CHECK(std::string(GUARD_USERS_DIR) == std::string(GUARD_STATE_DIR) + "/title-users");
  CHECK(WriteTitleUser(state.root, "FAKE78002", {kWife, key}));
  std::ifstream file(state.root / "title-users/FAKE78002");
  std::string text((std::istreambuf_iterator<char>(file)), {});
  CHECK(guard_title_user(text.c_str()) == kWife);
  CHECK(guard_title_user("1f00000 ") == GUARD_NO_USER);
  CHECK(guard_title_user("1f0000021") == GUARD_NO_USER);
}

void HomeStarts() {
  Folder state;
  CHECK(std::string(GUARD_REQUEST_PATH) == std::string(GUARD_STATE_DIR) + "/home-start");
  CHECK(!TakeHomeStart(state.root, kLuke, 1000));
  state.Write("home-start", "FAKE78001 10a3b2c1 1000\n");
  CHECK(TakeHomeStart(state.root, kLuke, 1010) == "FAKE78001");
  CHECK(!TakeHomeStart(state.root, kLuke, 1010));  // once
  state.Write("home-start", "FAKE78001 10a3b2c1 1000\n");
  CHECK(!TakeHomeStart(state.root, kWife, 1010));  // the PS5 user changed on the way
  CHECK(!fs::exists(state.root / "home-start"));
  state.Write("home-start", "FAKE78001 10a3b2c1 1000\n");
  CHECK(!TakeHomeStart(state.root, kLuke, 2000));  // old
  state.Write("home-start", "FAKE77031 10a3b2c1 1000\n");
  CHECK(!TakeHomeStart(state.root, kLuke, 1010));  // not a game
}

// What Playden does with that request: ask, wait for a sign-in, start it once, or say why not.
void HomeStartSteps() {
  using playden::homebrew::HomeStart;
  using Step = HomeStart::Step;
  const HomeStart::Clock::time_point t0{std::chrono::hours(1)};
  HomeStart none;
  CHECK(!none.pending() && none.Next(true, true, false, false, t0) == Step::kNone);

  HomeStart start;
  start.Set("FAKE78001", "Synthetic game");
  CHECK(start.Next(true, true, true, false, t0) == Step::kPlay);  // signed in: no question
  CHECK(start.Next(true, true, true, false, t0 + std::chrono::seconds(5)) == Step::kPlay);  // the library didn't list it yet
  start.Started();
  CHECK(start.Next(true, true, true, false, t0 + std::chrono::seconds(6)) == Step::kNone);  // once

  start.Set("FAKE78001", "Synthetic game");
  CHECK(start.Next(true, true, false, false, t0) == Step::kAsk);
  CHECK(start.Next(true, true, false, true, t0 + std::chrono::minutes(10)) == Step::kNone && start.pending());  // a slow sign-in
  CHECK(start.Next(true, true, true, true, t0 + std::chrono::minutes(11)) == Step::kPlay);
  CHECK(start.Next(true, true, true, true, t0 + std::chrono::minutes(13)) == Step::kMissing && !start.pending());

  start.Set("FAKE78001", "Synthetic game");
  CHECK(start.Next(true, true, false, false, t0) == Step::kAsk);
  CHECK(start.Next(true, true, false, false, t0) == Step::kNone && !start.pending());  // Not now: never starts
  start.Set("FAKE78001", "Synthetic game");
  CHECK(start.Next(true, true, false, false, t0) == Step::kAsk);
  CHECK(start.Next(true, true, false, true, t0 + HomeStart::kSignIn) == Step::kNone && !start.pending());

  start.Set("FAKE78001", "Synthetic game");
  CHECK(start.Next(true, false, false, false, t0) == Step::kPlay);  // an imported game needs no Steam
  start.Set("FAKE78001", "Synthetic game");
  CHECK(start.Next(false, false, false, false, t0) == Step::kNone);
  CHECK(start.Next(false, false, false, false, t0 + HomeStart::kListed) == Step::kMissing);
}

void GuardDecisions() {
  guard_state state{};
  CHECK(!guard_new_app(&state, 7));  // already running when the guard started
  CHECK(!guard_new_app(&state, 7));
  CHECK(!guard_new_app(&state, 0));
  CHECK(guard_new_app(&state, 8));
  CHECK(!guard_new_app(&state, 8));
  CHECK(!guard_redirect("FAKE78001", kLuke, kLuke));
  CHECK(!guard_redirect("FAKE78001", GUARD_NO_USER, kLuke));  // no file: starts as it is
  CHECK(!guard_redirect("FAKE78001", kLuke, GUARD_NO_USER));  // nobody known in front
  CHECK(!guard_redirect("PPSA01234", kLuke, kWife));
  CHECK(!guard_redirect("FAKE77031", kLuke, kWife));
  CHECK(guard_redirect("FAKE78001", kLuke, kWife));
  CHECK(guard_redirect("FAKE78001", kLuke, kWife));  // also when they try again at once
  CHECK(guard_redirect("FAKE78002", GUARD_NOBODY, kLuke));
  // What a title leaves for a guard it sends itself.
  char title[10];
  CHECK(guard_request("FAKE78001 1f000002 1000\n", 1003, title) == kWife && std::string(title) == "FAKE78001");
  CHECK(guard_request("FAKE78001 1f000002 1000\n", 1031, title) == GUARD_NO_USER);  // old
  CHECK(guard_request("FAKE77031 1f000002 1000\n", 1003, title) == GUARD_NO_USER);
  CHECK(guard_request("FAKE78001 ffffffff 1000\n", 1003, title) == GUARD_NO_USER);
  CHECK(guard_request("FAKE78001 1f000002 ", 1003, title) == GUARD_NO_USER);
  CHECK(guard_request("", 1003, title) == GUARD_NO_USER);
  // A game that closed and left no app: Playden opens, once, after a moment. Another app in its place is left alone.
  guard_state played{};
  CHECK(!guard_game_closed(&played, 0, 1000));  // no game ran
  played.game_id = 9;
  CHECK(!guard_game_closed(&played, 9, 1000));
  CHECK(!guard_game_closed(&played, 0, 2000));
  CHECK(!guard_game_closed(&played, 9, 2500));  // back in front: it never closed
  CHECK(!guard_game_closed(&played, 0, 3000) && !guard_game_closed(&played, 0, 3000 + GUARD_GONE_MS - 1));
  CHECK(guard_game_closed(&played, 0, 3000 + GUARD_GONE_MS));
  CHECK(!guard_game_closed(&played, 0, 9000));  // once
  played.game_id = 9;
  CHECK(!guard_game_closed(&played, 0, 10000) && !guard_game_closed(&played, 12, 10100));
  CHECK(!guard_game_closed(&played, 0, 20000) && !guard_game_closed(&played, 0, 30000));
}

void GuardKeptRunning() {
  using playden::ps5::EnsureHomeGuard;
  std::vector<std::string> asked;
  std::string running;
  int launches = 0;
  bool loader = true;
  playden::ps5::HomeGuardConfig config;
  config.ask = [&](const std::string& request) -> std::optional<std::string> {
    if (running.empty()) return std::nullopt;
    asked.push_back(request);
    const auto answer = running;
    if (request == "quit") running.clear();
    return answer;
  };
  const std::string current = "home-guard=" + std::to_string(GUARD_VERSION) + "\n";
  config.launch = [&](std::string* error) {
    if (!loader) { *error = "no loader"; return false; }
    ++launches;
    running = current;
    return true;
  };
  CHECK(EnsureHomeGuard(config) && launches == 1);
  CHECK(EnsureHomeGuard(config) && launches == 1);
  running = "home-guard=0\n";
  asked.clear();
  CHECK(EnsureHomeGuard(config) && launches == 2);
  CHECK((asked == std::vector<std::string>{"status", "quit"}));
  running.clear();
  loader = false;
  CHECK(!EnsureHomeGuard(config));
}

void ConsoleModelFromTheGuard() {
  using playden::ps5::ConsoleModel;
  std::optional<std::string> answer = "model=CFI-7021 B01Y\n";
  playden::ps5::HomeGuardConfig config;
  config.ask = [&](const std::string& request) { return request == "model" ? answer : std::nullopt; };
  CHECK(ConsoleModel(config) == "CFI-7021 B01Y");
  // No name, an older guard's answer, a cut line and one no model has: not known.
  for (const char* other : {"model=\n", "home-guard=2\n", "model=CFI-7021", "model=CFI\t7\n", "", "\n"}) {
    answer = other;
    CHECK(!ConsoleModel(config));
  }
  answer = "model=" + std::string(200, 'x') + "\n";
  CHECK(!ConsoleModel(config));
  answer = std::nullopt;
  CHECK(!ConsoleModel(config));

  char pattern[] = "/tmp/playden-model-XXXXXX";
  const std::filesystem::path root = ::mkdtemp(pattern);
  CHECK(!playden::runtime::KeptConsoleModel(root));
  CHECK(playden::runtime::KeepConsoleModel(root, "CFI-7021 B01Y") && playden::runtime::KeptConsoleModel(root) == "CFI-7021 B01Y");
  CHECK(playden::runtime::KeepConsoleModel(root, "CFI-2016 A01Y") && playden::runtime::KeptConsoleModel(root) == "CFI-2016 A01Y");
  std::filesystem::remove_all(root);
}

}  // namespace

int main() {
  FreshInstallBelongsToWhoOpensItFirst();
  ExistingSetupIsAskedAbout();
  NobodyGetsAnothersOnFailure();
  SaveSlots();
  TitleUsers();
  HomeStarts();
  HomeStartSteps();
  GuardDecisions();
  GuardKeptRunning();
  ConsoleModelFromTheGuard();
  std::puts("ps5_users: ok");
  return 0;
}
