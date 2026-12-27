// download_route.cpp - Which network game downloads leave on: the console's own, or a USB Ethernet adapter.
// Copyright (c) 2026 Playden contributors
// SPDX-License-Identifier: GPL-3.0-or-later
#include "steam/backend/download_route.h"

namespace playden::steam {

void DownloadRoute::SetProxyPort(std::uint16_t port) {
  const std::lock_guard<std::mutex> lock(mutex_);
  if (port == port_) return;
  port_ = port;
  strikes_ = 0;
  rest_until_ = {};
}

std::uint16_t DownloadRoute::Port(Clock::time_point now) {
  const std::lock_guard<std::mutex> lock(mutex_);
  return now < rest_until_ ? 0 : port_;
}

void DownloadRoute::Worked() {
  const std::lock_guard<std::mutex> lock(mutex_);
  strikes_ = 0;
}

void DownloadRoute::FellBack(Clock::time_point now) {
  const std::lock_guard<std::mutex> lock(mutex_);
  if (port_ == 0 || ++strikes_ < kStrikes) return;
  strikes_ = 0;
  rest_until_ = now + kRest;
}

bool DownloadRoute::Resting(Clock::time_point now) {
  const std::lock_guard<std::mutex> lock(mutex_);
  return port_ != 0 && now < rest_until_;
}

DownloadRoute& SharedDownloadRoute() {
  static DownloadRoute route;
  return route;
}

}  // namespace playden::steam
