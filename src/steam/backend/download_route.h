// download_route.h - Which network game downloads leave on: the console's own, or a USB Ethernet adapter.
// Copyright (c) 2026 Playden contributors
// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include <chrono>
#include <cstdint>
#include <mutex>

namespace playden::steam {

// The adapter's SOCKS5 proxy on 127.0.0.1 (tools/usb-ethernet), shared by every download worker. HttpClient sends a
// request marked HttpRequest::download through it while there is one, and falls back to the console's network when
// that fails. When the console's network then works where the adapter's didn't, several times in a row, the adapter
// rests for a while: a cable to a network without internet must not cost every piece a failed try.
class DownloadRoute {
 public:
  using Clock = std::chrono::steady_clock;
  static constexpr int kStrikes = 4;
  static constexpr std::chrono::seconds kRest{60};

  // 0: no adapter. A new port clears the strikes.
  void SetProxyPort(std::uint16_t port);
  // The port to use now, or 0 for the console's own network.
  std::uint16_t Port(Clock::time_point now = Clock::now());
  void Worked();
  // The adapter failed a request that then worked on the console's network.
  void FellBack(Clock::time_point now = Clock::now());
  // Whether it is resting after such failures.
  bool Resting(Clock::time_point now = Clock::now());

 private:
  std::mutex mutex_;
  std::uint16_t port_ = 0;
  int strikes_ = 0;
  Clock::time_point rest_until_{};
};

DownloadRoute& SharedDownloadRoute();

}  // namespace playden::steam
