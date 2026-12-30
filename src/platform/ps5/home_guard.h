// home_guard.h - Playden's side of the Home guard payload (tools/home-guard).
// Copyright (c) 2026 Playden contributors
// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include <functional>
#include <optional>
#include <string>

namespace playden::ps5 {

struct HomeGuardConfig {
  // One request ("status" or "quit") to the guard's port: its answer, or nullopt when nothing listens.
  std::function<std::optional<std::string>(const std::string& request)> ask;
  // Sends the guard to the payload loader; false with a reason on failure.
  std::function<bool(std::string* error)> launch;
  std::function<void(const std::string& line)> log;
};

// Makes sure this Playden's guard runs, replacing another version's. It stays until the console restarts. Called once
// when Playden starts, on any thread. False when it could not be started: a game's Home tile then starts the game
// with whatever account is in place, as it did before there was a guard.
bool EnsureHomeGuard(const HomeGuardConfig& config);

// The console's model as the system names it ("CFI-7021 B01Y"), which only a payload can read. nullopt when the guard
// doesn't answer or the system gave none.
std::optional<std::string> ConsoleModel(const HomeGuardConfig& config);

// The real `ask`: 127.0.0.1, with a short limit on each step.
std::optional<std::string> AskHomeGuard(const std::string& request);

}  // namespace playden::ps5
