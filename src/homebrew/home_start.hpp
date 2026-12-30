// home_start.hpp - A game started from its Home screen tile that Playden goes on with (tools/home-guard).
// Copyright (c) 2026 Playden contributors
// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include <chrono>
#include <optional>
#include <string>
#include <utility>

namespace playden::homebrew {

// What to do next about it, asked every tick once the accounts and the runtime are known. The game starts at most once.
class HomeStart {
 public:
  using Clock = std::chrono::steady_clock;
  enum class Step {
    kNone,      // nothing to do now
    kAsk,       // ask for a Steam sign-in
    kPlay,      // start it: Started() when that worked, else it is tried again
    kMissing,   // this PS5 user's Playden doesn't list the game: say so
  };
  // The library of an account that just signed in may take a moment to list the game.
  static constexpr auto kListed = std::chrono::seconds(60);
  // For signing in. A game that starts long after somebody picked it surprises them.
  static constexpr auto kSignIn = std::chrono::minutes(15);

  void Set(std::string title, std::string name) {
    title_ = std::move(title);
    name_ = std::move(name);
    asked_ = false;
    until_.reset();
  }
  const std::string& title() const { return title_; }
  const std::string& name() const { return name_; }
  bool pending() const { return !title_.empty(); }
  void Started() { title_.clear(); }

  // installed: the runtime has the title. needs_account: it is a Steam game. signed_in: to Steam, online or not.
  // wanted: the player is still answering, or signing in.
  Step Next(bool installed, bool needs_account, bool signed_in, bool wanted, Clock::time_point now) {
    if (!pending()) return Step::kNone;
    if (installed && needs_account && !signed_in) {
      // Without an account there are no saves of this PS5 user's to put in place.
      if (!asked_) {
        asked_ = true;
        until_ = now + kSignIn;
        return Step::kAsk;
      }
      if (!wanted || now >= *until_) title_.clear();
      return Step::kNone;
    }
    if (!until_ || asked_) {
      asked_ = false;
      until_ = now + kListed;
    }
    if (now >= *until_) {
      title_.clear();
      return Step::kMissing;
    }
    return installed ? Step::kPlay : Step::kNone;
  }

 private:
  std::string title_, name_;
  bool asked_ = false;
  std::optional<Clock::time_point> until_;
};

}  // namespace playden::homebrew
