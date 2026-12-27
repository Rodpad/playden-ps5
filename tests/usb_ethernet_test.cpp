// SPDX-License-Identifier: GPL-3.0-or-later
// Playden's side of the USB Ethernet daemon: when it is started, stopped and trusted with downloads.
#include "platform/ps5/usb_ethernet.h"

#include <cstdio>
#include <cstdlib>
#include <string>
#include <vector>

#define CHECK(x) do { if (!(x)) { std::fprintf(stderr, "%s:%d: CHECK failed: %s\n", __FILE__, __LINE__, #x); std::exit(1); } } while (0)

using namespace playden::ps5;
using std::chrono::seconds;

namespace {

std::string Answer(const std::string& state, const std::string& more = {}) {
  return "protocol=1\nstate=" + state + "\n" + more + "end=1\n";
}

// A console with a payload loader and, while `running`, a daemon that answers `answer`.
struct Console {
  bool running = false;
  bool loader = true;
  std::string answer = Answer("starting");
  int launches = 0, quits = 0;
  std::uint16_t route = 0;
  std::vector<std::string> log;
  UsbEthernet::Clock::time_point now{seconds(1000)};

  UsbEthernetConfig Config() {
    UsbEthernetConfig config;
    config.ask = [this](const std::string& request) -> std::optional<std::string> {
      if (!running) return std::nullopt;
      if (request == "quit") {
        ++quits;
        running = false;
        return "ok\n";
      }
      return answer;
    };
    config.launch = [this](std::string* error) {
      ++launches;
      if (!loader) {
        *error = "connect 61";
        return false;
      }
      running = true;
      return true;
    };
    config.set_route = [this](std::uint16_t port) { route = port; };
    config.log = [this](const std::string& line) { log.push_back(line); };
    return config;
  }
  void Step(UsbEthernet& usb, int count = 1, seconds apart = seconds(2)) {
    for (int i = 0; i < count; ++i) {
      now += apart;
      usb.Step(now);
    }
  }
};

void Parsing() {
  const auto status = ParseUsbEthernetStatus(
      "protocol=1\nstate=ready\ndetail=\nchip=RTL8157\nusb_id=0bda:8157\nlink_mbps=5000\nip=192.168.1.40\nend=1\n");
  CHECK(status && status->state == "ready" && status->chip == "RTL8157" && status->usb_id == "0bda:8157" &&
        status->link_mbps == 5000 && status->ip == "192.168.1.40" && !status->shared);
  const auto shared = ParseUsbEthernetStatus("protocol=1\nstate=ready\nip=192.168.1.40\nshared=1\nend=1\n");
  CHECK(shared && shared->shared);
  // No adapter: no id on screen.
  CHECK(ParseUsbEthernetStatus(Answer("none", "usb_id=0000:0000\n"))->usb_id.empty());
  // Cut short, another version's, or not an answer at all.
  CHECK(!ParseUsbEthernetStatus("protocol=1\nstate=ready\n"));
  CHECK(!ParseUsbEthernetStatus("protocol=1\nstate=ready\nend=1"));
  CHECK(!ParseUsbEthernetStatus("protocol=2\nstate=ready\nend=1\n"));
  CHECK(!ParseUsbEthernetStatus("state=ready\nend=1\n"));
  CHECK(!ParseUsbEthernetStatus("protocol=1\nend=1\n"));
  CHECK(!ParseUsbEthernetStatus("HTTP/1.1 400 Bad Request\n"));
  CHECK(!ParseUsbEthernetStatus(""));
}

// Off, nothing is sent to the loader and no daemon is asked to do anything.
void OffTouchesNothing() {
  Console console;
  UsbEthernet usb(console.Config());
  console.Step(usb, 50);
  CHECK(console.launches == 0 && console.quits == 0 && console.route == 0 && usb.Snapshot().state == "off");
}

void OnOffAndReady() {
  Console console;
  UsbEthernet usb(console.Config());
  usb.SetEnabled(true);
  console.Step(usb);
  CHECK(console.launches == 1 && usb.Snapshot().state == "launching" && console.route == 0);
  console.Step(usb);
  CHECK(usb.Snapshot().state == "starting" && console.route == 0);
  // Downloads only get the proxy once the adapter has an address.
  for (const char* state : {"no_link", "no_address", "busy", "none", "unsupported", "stopping", "failed"}) {
    console.answer = Answer(state);
    console.Step(usb);
    CHECK(usb.Snapshot().state == state && console.route == 0);
  }
  console.answer = Answer("ready", "chip=RTL8156B\nlink_mbps=2500\nip=10.0.0.9\n");
  console.Step(usb);
  CHECK(usb.Snapshot().state == "ready" && usb.Snapshot().link_mbps == 2500 && console.route == 9192);
  // The address stays out of the shared log.
  for (const auto& line : console.log) CHECK(line.find("10.0.0.9") == std::string::npos);
  // The cable comes out: downloads leave the proxy at the next look.
  console.answer = Answer("no_link");
  console.Step(usb);
  CHECK(console.route == 0);
  console.answer = Answer("ready");
  console.Step(usb);
  CHECK(console.route == 9192 && console.launches == 1);
  // Turned off: the daemon is told to stop, and downloads leave the proxy.
  usb.SetEnabled(false);
  console.Step(usb);
  CHECK(console.quits == 1 && !console.running && console.route == 0 && usb.Snapshot().state == "off");
  console.Step(usb, 20);
  CHECK(console.launches == 1 && console.quits == 1);
}

// A daemon that keeps ending is started three times, not forever.
void GivesUp() {
  Console console;
  UsbEthernet usb(console.Config());
  usb.SetEnabled(true);
  for (int i = 0; i < 400; ++i) {
    console.Step(usb);
    if (console.running) {
      console.answer = Answer("failed", "detail=The adapter stopped answering.\n");
      console.Step(usb);
      console.running = false;  // its run ended
    }
  }
  CHECK(console.launches == UsbEthernet::kMaxLaunches);
  CHECK(usb.Snapshot().state == "failed" && usb.Snapshot().detail == "The adapter stopped answering." && console.route == 0);
  // Off and on again is the way to try once more.
  usb.SetEnabled(false);
  console.Step(usb);
  usb.SetEnabled(true);
  console.Step(usb);
  CHECK(console.launches == UsbEthernet::kMaxLaunches + 1);
}

// No adapter plugged in is not a failure: the daemon may end and be started again as often as it likes, slowly.
void WaitingForAnAdapterIsNotAFailure() {
  Console console;
  UsbEthernet usb(console.Config());
  usb.SetEnabled(true);
  console.answer = Answer("none");
  for (int i = 0; i < 600; ++i) {
    console.Step(usb);
    if (console.running && i % 20 == 19) console.running = false;
  }
  CHECK(console.launches > UsbEthernet::kMaxLaunches);
  CHECK(usb.Snapshot().state != "failed");
  // At most one start for every relaunch wait.
  CHECK(console.launches <= 1200 / UsbEthernet::kRelaunchWait.count());
}

// A daemon that died while downloads used it: they leave the proxy at once and a new one is started after a moment.
void RestartsAfterReady() {
  Console console;
  UsbEthernet usb(console.Config());
  usb.SetEnabled(true);
  console.answer = Answer("ready");
  console.Step(usb, 2);
  CHECK(console.route == 9192);
  console.running = false;
  console.Step(usb);
  CHECK(console.route == 0 && console.launches == 1);
  console.Step(usb, 3);
  CHECK(console.launches == 1);  // still inside the wait
  console.Step(usb, 4);
  CHECK(console.launches == 2);
}

// A daemon that never leaves bring-up is stopped and not started again.
void StuckStarting() {
  Console console;
  UsbEthernet usb(console.Config());
  usb.SetEnabled(true);
  console.Step(usb, 60);
  CHECK(console.quits == 1 && !console.running && usb.Snapshot().state == "failed" && console.route == 0);
  console.Step(usb, 60);
  CHECK(console.launches == 1);
}

void LoaderMissing() {
  Console console;
  console.loader = false;
  UsbEthernet usb(console.Config());
  usb.SetEnabled(true);
  console.Step(usb, 200);
  CHECK(console.launches == UsbEthernet::kMaxLaunches && usb.Snapshot().state == "failed" && console.route == 0);
  CHECK(usb.Snapshot().detail.find("connect 61") != std::string::npos ||
        usb.Snapshot().detail.find("Unplug") != std::string::npos);
}

// After the console slept nothing is sent for a while: USB comes back slowly.
void WaitsAfterSleep() {
  Console console;
  UsbEthernet usb(console.Config());
  usb.SetEnabled(true);
  console.answer = Answer("ready");
  console.Step(usb, 2);
  console.running = false;                 // the daemon ended when the clock jumped
  console.Step(usb, 1, seconds(3600));     // rest mode
  CHECK(console.launches == 1 && console.route == 0);
  console.Step(usb, 5);
  CHECK(console.launches == 1);
  console.Step(usb, 12);
  CHECK(console.launches == 2);
}

// Another build's daemon makes way.
void OtherVersion() {
  Console console;
  UsbEthernet usb(console.Config());
  usb.SetEnabled(true);
  console.running = true;
  console.answer = "protocol=99\nstate=ready\nend=1\n";
  console.Step(usb);
  CHECK(console.quits == 1 && console.route == 0 && console.launches == 0);
  console.answer = Answer("ready");
  console.Step(usb);
  CHECK(console.launches == 1);
}

// Quitting Playden stops the daemon, so the adapter is not left running into rest mode.
void ShutdownStops() {
  Console console;
  {
    UsbEthernet usb(console.Config());
    usb.SetEnabled(true);
    console.answer = Answer("ready");
    console.Step(usb, 2);
    CHECK(console.running);
    usb.Shutdown();
    CHECK(!console.running && console.quits == 1 && console.route == 0);
  }
  CHECK(console.quits == 1);
  // The worker thread does the same on its own.
  Console live;
  live.answer = Answer("ready");
  UsbEthernet usb(live.Config());
  usb.Start();
  usb.SetEnabled(true);
  for (int i = 0; i < 500 && usb.Snapshot().state != "ready"; ++i) std::this_thread::sleep_for(std::chrono::milliseconds(20));
  CHECK(usb.Snapshot().state == "ready");
  usb.Shutdown();
  CHECK(!live.running && live.route == 0);
}

}  // namespace

int main() {
  Parsing();
  OffTouchesNothing();
  OnOffAndReady();
  GivesUp();
  WaitingForAnAdapterIsNotAFailure();
  RestartsAfterReady();
  StuckStarting();
  LoaderMissing();
  WaitsAfterSleep();
  OtherVersion();
  ShutdownStops();
  std::puts("usb_ethernet_test: ok");
}
