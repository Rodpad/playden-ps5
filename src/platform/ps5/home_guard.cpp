// home_guard.cpp - Playden's side of the Home guard payload.
// Copyright (c) 2026 Playden contributors
// SPDX-License-Identifier: GPL-3.0-or-later
#include "platform/ps5/home_guard.h"

#include "home-guard/guard.h"
#include "platform/ps5/usb_ethernet.h"

namespace playden::ps5 {

bool EnsureHomeGuard(const HomeGuardConfig& config) {
  const auto log = [&config](const std::string& line) {
    if (config.log) config.log("home guard " + line);
  };
  const std::string current = "home-guard=" + std::to_string(GUARD_VERSION) + "\n";
  if (const auto answer = config.ask("status")) {
    if (*answer == current) return true;
    // Another version's: it leaves its port when told to, and the new one waits for that.
    (void)config.ask("quit");
    log("replaces another version");
  }
  std::string error;
  if (!config.launch(&error)) {
    log("not started: " + error);
    return false;
  }
  log("started");
  return true;
}

std::optional<std::string> AskHomeGuard(const std::string& request) { return AskLocalPayload(GUARD_PORT, request); }

}  // namespace playden::ps5
