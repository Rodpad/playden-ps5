// after_game_upload.hpp - What Playden does when it was opened only to upload a game's saves.
// Copyright (c) 2026 Playden contributors
// SPDX-License-Identifier: GPL-3.0-or-later
//
// Playden does not run while a game does. With Settings > Games > "Upload saves when a game closes" on, the Home guard
// (tools/home-guard) opens Playden once a game has closed. Playden then syncs as at any start, with every check that
// has, tells the player in a PS5 notification how it went, and closes itself. A sync that needs a choice uploads
// nothing: the question waits for the next time the player opens Playden.
#pragma once

#include <cstddef>
#include <string>

namespace playden::homebrew {

struct AfterGameFacts {
  bool auto_sync = true;    // Settings: Cloud saves sync by themselves
  bool signed_in = false;   // to Steam, now
  bool busy = true;         // the start's sync has not run yet, or something still checks or moves
  int elapsed_seconds = 0;  // since Playden began to wait
  int quiet_seconds = 0;    // for how long nothing has been busy
  // Games checked since Playden started, by how their sync ended.
  std::size_t uploaded = 0, questions = 0, failed = 0;
};

struct AfterGameStep {
  bool done = false;  // close Playden now
  std::string text;   // the notification, when done; empty for none
};

// Waits while the sync runs, at most kAfterGameMaxSeconds, and for a sign-in at most kAfterGameSignInSeconds.
inline constexpr int kAfterGameMaxSeconds = 180;
inline constexpr int kAfterGameSignInSeconds = 45;
inline constexpr int kAfterGameQuietSeconds = 3;

inline AfterGameStep AfterGameUpload(const AfterGameFacts& facts) {
  if (!facts.auto_sync) return {true, {}};
  if (!facts.signed_in && facts.elapsed_seconds >= kAfterGameSignInSeconds)
    return {true, "Saves not uploaded: Playden is not signed in to Steam. They upload when you next open Playden."};
  const bool settled = facts.signed_in && !facts.busy && facts.quiet_seconds >= kAfterGameQuietSeconds;
  if (!settled && facts.elapsed_seconds < kAfterGameMaxSeconds) return {};
  if (facts.questions > 0) return {true, "Saves not uploaded: open Playden to choose which saves to keep."};
  if (!settled) return {true, "Saves not uploaded yet. They upload when you next open Playden."};
  if (facts.failed > 0) return {true, "Saves not uploaded: Steam Cloud could not be reached. Playden tries again when it next opens."};
  if (facts.uploaded > 0) return {true, "Saves uploaded to Steam Cloud."};
  return {true, {}};  // nothing changed: nothing to say
}

}  // namespace playden::homebrew
