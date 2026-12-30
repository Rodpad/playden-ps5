// usb_ethernet.cpp - Playden's side of the USB Ethernet daemon (tools/usb-ethernet).
// Copyright (c) 2026 Playden contributors
// SPDX-License-Identifier: GPL-3.0-or-later
#include "platform/ps5/usb_ethernet.h"

#include "usb-ethernet/protocol.h"

#include <arpa/inet.h>
#include <cerrno>
#include <cstdlib>
#include <netinet/in.h>
#include <sys/socket.h>
#include <sys/time.h>
#include <unistd.h>
#include <utility>

namespace playden::ps5 {
namespace {
constexpr std::chrono::seconds kInterval{2};
// Longer than this between two looks: the console slept, or Playden was suspended.
constexpr std::chrono::seconds kGap{15};
constexpr std::size_t kMaxAnswer = 4096;
}  // namespace

std::optional<UsbEthernetStatus> ParseUsbEthernetStatus(std::string_view text) {
  UsbEthernetStatus status;
  status.state.clear();
  bool version = false, whole = false;
  while (!text.empty()) {
    const auto end = text.find('\n');
    if (end == std::string_view::npos) break;
    const auto line = text.substr(0, end);
    text.remove_prefix(end + 1);
    const auto equals = line.find('=');
    if (equals == std::string_view::npos) return std::nullopt;
    const auto key = line.substr(0, equals);
    const std::string value(line.substr(equals + 1));
    if (key == "protocol") version = value == std::to_string(USBNET_PROTOCOL);
    else if (key == "state") status.state = value;
    else if (key == "detail") status.detail = value;
    else if (key == "chip") status.chip = value;
    else if (key == "usb_id") status.usb_id = value == "0000:0000" ? std::string() : value;
    else if (key == "link_mbps") status.link_mbps = static_cast<unsigned>(std::strtoul(value.c_str(), nullptr, 10));
    else if (key == "ip") status.ip = value;
    else if (key == "shared") status.shared = value == "1";
    else if (key == "end") whole = true;
  }
  if (!version || !whole || status.state.empty()) return std::nullopt;
  return status;
}

UsbEthernet::UsbEthernet(UsbEthernetConfig config) : config_(std::move(config)) {}
UsbEthernet::~UsbEthernet() { Shutdown(); }

void UsbEthernet::Start() {
  if (worker_.joinable()) return;
  worker_ = std::thread([this] {
    std::unique_lock<std::mutex> lock(mutex_);
    while (!stop_) {
      lock.unlock();
      Step(Clock::now());
      lock.lock();
      wake_.wait_for(lock, kInterval, [this] { return stop_ || enabled_ != was_enabled_; });
    }
  });
}

void UsbEthernet::Shutdown() {
  {
    const std::lock_guard<std::mutex> lock(mutex_);
    if (stop_) return;
    stop_ = true;
  }
  wake_.notify_all();
  if (worker_.joinable()) worker_.join();
  if (was_enabled_) Quit();
}

void UsbEthernet::SetEnabled(bool enabled) {
  {
    const std::lock_guard<std::mutex> lock(mutex_);
    if (enabled_ == enabled) return;
    enabled_ = enabled;
  }
  wake_.notify_all();
}

UsbEthernetStatus UsbEthernet::Snapshot() const {
  const std::lock_guard<std::mutex> lock(mutex_);
  return status_;
}

void UsbEthernet::Publish(UsbEthernetStatus status) {
  config_.set_route(status.state == USBNET_ST_READY ? USBNET_PROXY_PORT : 0);
  bool changed = false;
  {
    const std::lock_guard<std::mutex> lock(mutex_);
    changed = status_.state != status.state || status_.detail != status.detail || status_.link_mbps != status.link_mbps;
    status_ = status;
  }
  // Without the address: the log is shared.
  if (changed && config_.log)
    config_.log("usb ethernet state=" + status.state + (status.chip.empty() ? "" : " chip=" + status.chip) +
                (status.usb_id.empty() ? "" : " id=" + status.usb_id) +
                (status.link_mbps ? " mbps=" + std::to_string(status.link_mbps) : "") +
                (status.detail.empty() ? "" : " detail=" + status.detail));
}

void UsbEthernet::Quit() {
  config_.set_route(0);
  (void)config_.ask("quit");
}

void UsbEthernet::Step(Clock::time_point now) {
  bool enabled = false;
  {
    const std::lock_guard<std::mutex> lock(mutex_);
    enabled = enabled_;
    if (enabled != was_enabled_) {
      launches_ = 0;
      launched_.reset();
      answered_ = false;
      starting_since_.reset();
      settle_until_.reset();
      last_step_.reset();
    }
  }
  const bool turned_off = was_enabled_ && !enabled;
  {
    const std::lock_guard<std::mutex> lock(mutex_);
    was_enabled_ = enabled;
  }
  if (!enabled) {
    if (turned_off) {
      Quit();
      Publish({});
    }
    return;
  }
  if (last_step_ && now - *last_step_ > kGap) settle_until_ = now + kSettle;
  last_step_ = now;

  const auto answer = config_.ask("status");
  if (answer) {
    auto status = ParseUsbEthernetStatus(*answer);
    if (!status) {
      // Another Playden version's daemon: it makes way for this one's.
      Quit();
      return;
    }
    launched_.reset();
    answered_ = true;
    const auto& state = status->state;
    if (state == USBNET_ST_STARTING) {
      if (!starting_since_) starting_since_ = now;
      if (now - *starting_since_ > kStartingLimit) {
        launches_ = kMaxLaunches;
        Quit();
        status->state = USBNET_ST_FAILED;
        status->detail = "It did not start. Unplug it and plug it back in.";
      }
    } else {
      starting_since_.reset();
    }
    if (state == USBNET_ST_READY || state == USBNET_ST_NONE || state == USBNET_ST_BUSY) launches_ = 0;
    Publish(std::move(*status));
    return;
  }

  // Nothing listens: not started yet, just sent, or its run ended.
  config_.set_route(0);
  starting_since_.reset();
  if (settle_until_ && now < *settle_until_) return;
  const auto since = launched_ ? now - *launched_ : kAnswerWait;
  if (launched_ && since < kAnswerWait) return;
  auto status = Snapshot();
  if (launches_ >= kMaxLaunches) {
    // What the last run said stays on screen.
    if (status.state != USBNET_ST_FAILED && status.state != USBNET_ST_UNSUPPORTED)
      Publish({USBNET_ST_FAILED, "It stopped more than once. Unplug it, plug it back in, and turn this off and on.", status.chip,
               status.usb_id, 0, {}});
    return;
  }
  if ((launches_ > 0 || answered_) && !settle_until_) {
    // The last run ended: a moment before the next.
    settle_until_ = now + kRelaunchWait;
    if (status.state == USBNET_ST_READY) Publish({"launching", {}, status.chip, status.usb_id, 0, {}});
    return;
  }
  settle_until_.reset();
  answered_ = false;
  ++launches_;
  launched_ = now;
  std::string error;
  if (config_.launch(&error)) {
    // After a run that failed, its reason stays until the new one answers.
    if (status.state != USBNET_ST_FAILED && status.state != USBNET_ST_UNSUPPORTED) Publish({"launching", {}, {}, {}, 0, {}});
  } else {
    Publish({USBNET_ST_FAILED, "The payload loader didn't take it: " + error + ".", {}, {}, 0, {}});
  }
}

std::optional<std::string> AskUsbEthernetDaemon(const std::string& request) {
  return AskLocalPayload(USBNET_CONTROL_PORT, request);
}

std::optional<std::string> AskLocalPayload(std::uint16_t port, const std::string& request) {
  const int fd = ::socket(AF_INET, SOCK_STREAM, 0);
  if (fd < 0) return std::nullopt;
  const struct timeval limit{2, 0};
  ::setsockopt(fd, SOL_SOCKET, SO_SNDTIMEO, &limit, sizeof limit);
  ::setsockopt(fd, SOL_SOCKET, SO_RCVTIMEO, &limit, sizeof limit);
  struct sockaddr_in address {};
  address.sin_family = AF_INET;
  address.sin_port = htons(port);
  address.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
  const std::string line = request + "\n";
  if (::connect(fd, reinterpret_cast<const struct sockaddr*>(&address), sizeof address) != 0 ||
      ::send(fd, line.data(), line.size(), 0) != static_cast<ssize_t>(line.size())) {
    ::close(fd);
    return std::nullopt;
  }
  std::string answer;
  char buffer[512];
  while (answer.size() < kMaxAnswer) {
    const auto count = ::recv(fd, buffer, sizeof buffer, 0);
    if (count < 0 && errno == EINTR) continue;
    if (count <= 0) break;
    answer.append(buffer, static_cast<std::size_t>(count));
  }
  ::close(fd);
  return answer;
}

}  // namespace playden::ps5
