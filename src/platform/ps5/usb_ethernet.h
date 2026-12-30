// usb_ethernet.h - Playden's side of the USB Ethernet daemon (tools/usb-ethernet).
// Copyright (c) 2026 Playden contributors
// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include <chrono>
#include <condition_variable>
#include <cstdint>
#include <functional>
#include <mutex>
#include <optional>
#include <string>
#include <string_view>
#include <thread>

namespace playden::ps5 {

struct UsbEthernetStatus {
  // off, launching, or the daemon's (tools/usb-ethernet/protocol.h): none, busy, starting, no_link, no_address, ready,
  // stopping, failed, unsupported.
  std::string state = "off";
  std::string detail;  // failed, unsupported: why
  std::string chip;    // RTL8157
  std::string usb_id;  // "0bda:8157"; empty when there is none
  unsigned link_mbps = 0;
  std::string ip;
  bool shared = false;  // PS5Upload is served on the same adapter
};

// The daemon's answer to "status"; nullopt when it is not whole or from another protocol version.
std::optional<UsbEthernetStatus> ParseUsbEthernetStatus(std::string_view text);

struct UsbEthernetConfig {
  // One request ("status" or "quit") to the daemon's control port: its answer, or nullopt when nothing listens.
  std::function<std::optional<std::string>(const std::string& request)> ask;
  // Sends the daemon to the payload loader; false with a reason on failure.
  std::function<bool(std::string* error)> launch;
  // The download proxy's port while the adapter has a network, else 0.
  std::function<void(std::uint16_t port)> set_route;
  std::function<void(const std::string& line)> log;
};

// Keeps the daemon running while the setting is on, and tells the downloads when they can use it. Off, it never
// touches the USB bus. The console's own network is not involved either way.
class UsbEthernet {
 public:
  using Clock = std::chrono::steady_clock;
  // A daemon that ends this many times without getting a network is not started again until the setting is turned off
  // and on: bringing an adapter up over and over can take the console down.
  static constexpr int kMaxLaunches = 3;
  static constexpr std::chrono::seconds kRelaunchWait{10};
  static constexpr std::chrono::seconds kAnswerWait{20};   // launched, not answering yet
  static constexpr std::chrono::seconds kStartingLimit{75};  // stuck in bring-up
  static constexpr std::chrono::seconds kSettle{20};       // after the console slept, before touching USB

  explicit UsbEthernet(UsbEthernetConfig config);
  ~UsbEthernet();
  UsbEthernet(const UsbEthernet&) = delete;
  UsbEthernet& operator=(const UsbEthernet&) = delete;

  void Start();     // the worker thread
  void Shutdown();  // stops the daemon too
  void SetEnabled(bool enabled);
  UsbEthernetStatus Snapshot() const;

  // One look, as the worker takes every two seconds. For tests, without Start.
  void Step(Clock::time_point now);

 private:
  void Publish(UsbEthernetStatus status);
  void Quit();

  UsbEthernetConfig config_;
  mutable std::mutex mutex_;
  std::condition_variable wake_;
  bool enabled_ = false;
  bool stop_ = false;
  UsbEthernetStatus status_;
  std::thread worker_;

  // The worker's own.
  bool was_enabled_ = false;
  int launches_ = 0;
  bool answered_ = false;  // a daemon answered since the last launch: when it goes, the next one waits a moment
  std::optional<Clock::time_point> launched_, last_step_, starting_since_, settle_until_;
};

// One request line to a payload of Playden's on 127.0.0.1, with a short limit on each step: its answer, or nullopt when
// nothing listens.
std::optional<std::string> AskLocalPayload(std::uint16_t port, const std::string& request);

// The real `ask`.
std::optional<std::string> AskUsbEthernetDaemon(const std::string& request);

}  // namespace playden::ps5
