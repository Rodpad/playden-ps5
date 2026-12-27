// SPDX-License-Identifier: GPL-3.0-or-later
// Game downloads through the USB Ethernet daemon's proxy, and back on the console's own network when the adapter
// fails. The proxy is the daemon's own (tools/usb-ethernet/proxy.c); the host's sockets stand in for the adapter.
#include "steam/backend/download_route.h"
#include "steam/backend/http_client.h"

extern "C" {
#include "proxy.h"
extern long long host_adapter_fail_after;
extern long long host_adapter_bytes;
extern int host_adapter_connects;
}

#include <arpa/inet.h>
#include <atomic>
#include <csignal>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <netinet/in.h>
#include <string>
#include <sys/socket.h>
#include <unistd.h>
#include <vector>

#define CHECK(x) do { if (!(x)) { std::fprintf(stderr, "%s:%d: CHECK failed: %s\n", __FILE__, __LINE__, #x); std::exit(1); } } while (0)

using namespace playden::steam;

namespace {

std::uint8_t PatternByte(std::uint64_t index) { return static_cast<std::uint8_t>((index * 31 + 7) & 0xff); }
bool IsPattern(const std::vector<std::uint8_t>& bytes) {
  for (std::size_t i = 0; i < bytes.size(); ++i)
    if (bytes[i] != PatternByte(i)) return false;
  return true;
}
long long AdapterBytes() { return __atomic_load_n(&host_adapter_bytes, __ATOMIC_RELAXED); }
int AdapterConnects() { return __atomic_load_n(&host_adapter_connects, __ATOMIC_RELAXED); }

void Messages() {
  int no_auth = 0;
  const std::uint8_t greeting[] = {5, 2, 2, 0};
  CHECK(socks_greeting(greeting, 1, &no_auth) == 0 && socks_greeting(greeting, 3, &no_auth) == 0);
  CHECK(socks_greeting(greeting, 4, &no_auth) == 4 && no_auth);
  const std::uint8_t password_only[] = {5, 1, 2};
  CHECK(socks_greeting(password_only, 3, &no_auth) == 3 && !no_auth);
  const std::uint8_t http[] = {'G', 'E', 'T'};
  CHECK(socks_greeting(http, 3, &no_auth) == -1);

  std::uint32_t address = 0;
  std::uint16_t port = 0;
  std::uint8_t reply = 0;
  const std::uint8_t connect[] = {5, 1, 0, 1, 192, 168, 1, 20, 0x01, 0xbb, 'x'};
  for (std::size_t n = 0; n < 10; ++n) CHECK(socks_request(connect, n, &address, &port, &reply) == 0);
  CHECK(socks_request(connect, 11, &address, &port, &reply) == 10 && reply == 0 && port == 443);
  CHECK(address == inet_addr("192.168.1.20"));
  const std::uint8_t bind[] = {5, 2, 0, 1, 1, 2, 3, 4, 0, 80};
  CHECK(socks_request(bind, 10, &address, &port, &reply) == 10 && reply == 7);
  const std::uint8_t name[] = {5, 1, 0, 3, 2, 'a', 'b', 0, 80};
  CHECK(socks_request(name, 8, &address, &port, &reply) == 0);
  CHECK(socks_request(name, 9, &address, &port, &reply) == 9 && reply == 8);
  std::uint8_t six[22] = {5, 1, 0, 4};
  CHECK(socks_request(six, 22, &address, &port, &reply) == 22 && reply == 8);
  const std::uint8_t odd[] = {5, 1, 0, 9, 0};
  CHECK(socks_request(odd, 5, &address, &port, &reply) == -1);
  const std::uint8_t four[] = {4, 1, 0, 80, 1};
  CHECK(socks_request(four, 5, &address, &port, &reply) == -1);
}

void Route() {
  DownloadRoute route;
  const auto now = DownloadRoute::Clock::now();
  CHECK(route.Port(now) == 0 && !route.Resting(now));
  route.FellBack(now);  // without an adapter nothing counts
  route.SetProxyPort(9192);
  CHECK(route.Port(now) == 9192);
  // Failures with successes between them are not a network without internet.
  for (int i = 0; i < 20; ++i) {
    for (int strike = 0; strike < DownloadRoute::kStrikes - 1; ++strike) route.FellBack(now);
    route.Worked();
  }
  CHECK(route.Port(now) == 9192 && !route.Resting(now));
  for (int strike = 0; strike < DownloadRoute::kStrikes; ++strike) route.FellBack(now);
  CHECK(route.Port(now) == 0 && route.Resting(now));
  CHECK(route.Port(now + DownloadRoute::kRest - std::chrono::seconds(1)) == 0);
  CHECK(route.Port(now + DownloadRoute::kRest) == 9192 && !route.Resting(now + DownloadRoute::kRest));
  // A new start of the adapter is a new chance; none is no rest either.
  for (int strike = 0; strike < DownloadRoute::kStrikes; ++strike) route.FellBack(now);
  route.SetProxyPort(0);
  CHECK(route.Port(now) == 0 && !route.Resting(now));
  route.SetProxyPort(9192);
  CHECK(route.Port(now) == 9192);
}

// A port nothing listens on.
std::uint16_t DeadPort() {
  const int fd = socket(AF_INET, SOCK_STREAM, 0);
  sockaddr_in address{};
  address.sin_family = AF_INET;
  address.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
  socklen_t length = sizeof address;
  CHECK(fd >= 0 && bind(fd, reinterpret_cast<sockaddr*>(&address), sizeof address) == 0 &&
        getsockname(fd, reinterpret_cast<sockaddr*>(&address), &length) == 0);
  close(fd);
  return ntohs(address.sin_port);
}

}  // namespace

int main(int argc, char** argv) {
  CHECK(argc == 6);
  std::signal(SIGPIPE, SIG_IGN);
  const std::string base_url = argv[1], ca_bundle = argv[2];
  Messages();
  Route();

  const int port = proxy_start(0);
  CHECK(port > 0);
  auto& route = SharedDownloadRoute();
  std::atomic<bool> cancel{false};
  HttpClient client(ca_bundle);
  const std::size_t kSize = 3 * 1024 * 1024 + 123;

  std::vector<std::uint8_t> received;
  HttpRequest download;
  download.url = base_url + "/stream/" + std::to_string(kSize);
  download.download = true;
  download.max_response_bytes = 8 * 1024 * 1024;
  download.stall_timeout_ms = 10000;
  download.body_sink = [&](const std::uint8_t* data, std::size_t size) {
    received.insert(received.end(), data, data + size);
    return true;
  };
  HttpRequest small;
  small.url = base_url + "/ok";
  small.download = true;

  // No adapter: the console's own network, and the proxy sees nothing.
  auto response = client.Perform(download, cancel);
  CHECK(response.ok() && received.size() == kSize && IsPattern(received) && AdapterConnects() == 0);

  // The adapter is ready: the download goes through it, TLS and all, and arrives whole.
  proxy_set_open(1);
  route.SetProxyPort(static_cast<std::uint16_t>(port));
  received.clear();
  response = client.Perform(download, cancel);
  CHECK(response.ok() && received.size() == kSize && IsPattern(received));
  CHECK(AdapterConnects() == 1 && AdapterBytes() > static_cast<long long>(kSize));
  // Anything that is not a game download stays on the console's network: sign-ins, the library, cloud saves.
  HttpRequest other = small;
  other.download = false;
  auto before = AdapterConnects();
  response = client.Perform(other, cancel);
  CHECK(response.ok() && AdapterConnects() == before);
  // An answer from the server is an answer on either network: not asked for twice.
  HttpRequest missing = small;
  missing.url = base_url + "/nothing-here";
  before = AdapterConnects();
  response = client.Perform(missing, cancel);
  CHECK(response.status_code == 404 && AdapterConnects() == before + 1 && !route.Resting());
  // A cancelled download is not tried again either.
  {
    std::atomic<bool> cancelled{true};
    before = AdapterConnects();
    response = client.Perform(small, cancelled);
    CHECK(!response.ok() && AdapterConnects() == before);
  }

  // The adapter's network dies in the middle of a piece that is being written out: the piece fails as it is,
  // nothing is written twice, and the caller's own retry gets it whole.
  received.clear();
  __atomic_store_n(&host_adapter_fail_after, AdapterBytes() + 1024 * 1024, __ATOMIC_RELAXED);
  response = client.Perform(download, cancel);
  CHECK(!response.ok() && !received.empty() && received.size() < kSize && IsPattern(received));
  // The adapter is still dead. A piece that got no bytes from it comes over the console's network instead.
  received.clear();
  response = client.Perform(download, cancel);
  CHECK(response.ok() && received.size() == kSize && IsPattern(received));
  // The same for a response kept in memory, whatever it got before the failure.
  __atomic_store_n(&host_adapter_fail_after, -1, __ATOMIC_RELAXED);
  response = client.Perform(small, cancel);
  CHECK(response.ok() && std::string(response.body.begin(), response.body.end()) == "fixture-ok");
  HttpRequest buffered = download;
  buffered.body_sink = nullptr;
  __atomic_store_n(&host_adapter_fail_after, AdapterBytes() + 512 * 1024, __ATOMIC_RELAXED);
  response = client.Perform(buffered, cancel);
  CHECK(response.ok() && response.body.size() == kSize && IsPattern(response.body));
  __atomic_store_n(&host_adapter_fail_after, -1, __ATOMIC_RELAXED);
  route.Worked();

  // The cable comes out: the daemon closes the proxy, and downloads carry on over the console's network.
  proxy_set_open(0);
  for (int i = 0; i < DownloadRoute::kStrikes; ++i) {
    CHECK(!route.Resting());
    received.clear();
    response = client.Perform(download, cancel);
    CHECK(response.ok() && received.size() == kSize && IsPattern(received));
  }
  // After a few of those in a row the adapter is left alone for a while.
  CHECK(route.Resting() && route.Port() == 0);
  before = AdapterConnects();
  response = client.Perform(small, cancel);
  CHECK(response.ok() && AdapterConnects() == before);

  // The daemon is gone and Playden has not noticed yet.
  proxy_stop();
  route.SetProxyPort(0);
  route.SetProxyPort(DeadPort());
  received.clear();
  response = client.Perform(download, cancel);
  CHECK(response.ok() && received.size() == kSize && IsPattern(received));
  // With no network at all, the failure is the console's own.
  HttpRequest nowhere = small;
  nowhere.url = "https://127.0.0.1:" + std::to_string(DeadPort()) + "/ok";
  response = client.Perform(nowhere, cancel);
  CHECK(response.error == HttpError::kConnectionFailed);
  route.SetProxyPort(0);
  std::puts("usb_ethernet_proxy_test: ok");
}
