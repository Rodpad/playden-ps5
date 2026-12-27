#include "steam/local_session_repository.h"
#include <algorithm>
#include <cerrno>
#include <atomic>
#include <unistd.h>
#include <sys/stat.h>

namespace playden {
namespace {
// Whether there was a sign-in of the account to take out.
bool Forget(std::vector<StoredSession>* sessions, std::uint64_t steam_id) {
  const auto end = std::remove_if(sessions->begin(),sessions->end(),
                                  [&](const StoredSession& held) { return held.steam_id == steam_id; });
  const bool found = end != sessions->end();
  sessions->erase(end,sessions->end());
  return found;
}
}
LocalSessionRepository::LocalSessionRepository(std::string root, DiagnosticReport report, SessionVault* vault)
    : root_(std::move(root)),storage_(root_),store_(storage_),report_(std::move(report)),vault_(vault) {}
Result<void> LocalSessionRepository::Prepare() const {
  if (prepared_) return Result<void>::Success();
  if (root_.empty() || root_.find('\0') != std::string::npos)
    return Result<void>::Failure(StorageError::kInvalidPath,"Session storage path is invalid");
  // Open, so the console owner can delete it over FTP (#868); the session file itself stays 0600.
  if (mkdir(root_.c_str(),0777) == 0) (void)chmod(root_.c_str(),0777);
  else if (errno != EEXIST) {
    const int error = errno;
    if (report_) report_("session storage mkdir failed errno=" + std::to_string(error));
    return Result<void>::Failure(StorageError::kOpenFailed,"Session storage is unavailable");
  }
  struct stat info{};
  const int stat_result = stat(root_.c_str(),&info);
  const int stat_error = stat_result ? errno : 0;
  if (stat_result != 0 || !S_ISDIR(info.st_mode)) {
    if (report_) report_("session storage stat failed errno=" + std::to_string(stat_error) +
                        " directory=" + std::to_string(S_ISDIR(info.st_mode)));
    return Result<void>::Failure(StorageError::kOpenFailed,"Session storage is unavailable");
  }
  const Bytes marker{'o','k'};
  // Each service owns a repository for this root. A shared probe (and .tmp)
  // lets one worker rename/remove another worker's file during startup.
  static std::atomic<unsigned long long> next_probe{0};
  const std::string path = "session-storage.probe-" + std::to_string(getpid()) +
                           "-" + std::to_string(next_probe.fetch_add(1, std::memory_order_relaxed));
  const auto written = storage_.WriteAtomicPrivate(path,marker);
  if (!written.ok()) {
    if (report_) report_("session storage private probe failed: " + written.message());
    return Result<void>::Failure(written.error(),"Private session storage is unavailable");
  }
  const auto loaded = storage_.Read(path,marker.size());
  const auto removed = storage_.Remove(path);
  if (!loaded.ok() || loaded.value() != marker || !removed.ok()) {
    if (report_) {
      if (!loaded.ok()) report_("session storage probe read failed: " + loaded.message());
      else if (loaded.value() != marker) report_("session storage probe contents changed: " + path);
      if (!removed.ok()) report_("session storage probe remove failed: " + removed.message());
    }
    return Result<void>::Failure(StorageError::kReadFailed,"Session storage validation failed");
  }
  prepared_ = true;
  return Result<void>::Success();
}
Result<std::optional<StoredSession>> LocalSessionRepository::LoadSaved() const {
  const auto ready = Prepare();
  if (!ready.ok()) return Result<std::optional<StoredSession>>::Failure(ready.error(),ready.message());
  auto result = store_.Load();
  if (!result.ok() && report_) report_("session storage load failed: " + result.message());
  return result;
}
Result<void> LocalSessionRepository::SaveToDisk(const StoredSession& session) const {
  const auto ready = Prepare();
  if (!ready.ok()) return ready;
  return store_.Save(session);
}
Result<void> LocalSessionRepository::ClearSaved() const {
  // Clearing must remain possible even if the private-write probe now fails.
  if (root_.empty() || root_.find('\0') != std::string::npos)
    return Result<void>::Failure(StorageError::kInvalidPath,"Session storage path is invalid");
  const auto cleared = store_.Clear();
  if (!cleared.ok() && report_) report_("session storage clear failed: " + cleared.message());
  return cleared;
}
std::unique_lock<std::mutex> LocalSessionRepository::Lock() const {
  return vault_ ? std::unique_lock<std::mutex>(vault_->mutex_) : std::unique_lock<std::mutex>();
}
bool LocalSessionRepository::Persists() const { return !vault_ || vault_->persist_; }
Result<std::optional<StoredSession>> LocalSessionRepository::Current() const {
  // The session in memory wins: it is the newest sign-in, whichever the setting.
  if (vault_ && vault_->session_) return Result<std::optional<StoredSession>>::Success(*vault_->session_);
  if (!Persists()) return Result<std::optional<StoredSession>>::Success(std::nullopt);
  return LoadSaved();
}
Result<void> LocalSessionRepository::SetCurrent(const StoredSession& session) const {
  if (Persists()) {
    auto saved = SaveToDisk(session);
    if (saved.ok() && vault_) vault_->Drop();
    return saved;
  }
  // A session.v1 that can't be deleted fails the sign-in: the player asked for no token on disk.
  vault_->Keep(session);
  auto cleared = ClearSaved();
  if (!cleared.ok()) vault_->Drop();
  return cleared;
}
Result<std::vector<StoredSession>> LocalSessionRepository::Others() const {
  std::vector<StoredSession> others;
  if (vault_) others = vault_->others_;
  if (!Persists()) return Result<std::vector<StoredSession>>::Success(std::move(others));
  const auto ready = Prepare();
  if (!ready.ok()) return Result<std::vector<StoredSession>>::Failure(ready.error(),ready.message());
  const auto saved = store_.LoadOthers();
  if (!saved.ok()) {
    if (report_) report_("saved accounts load failed: " + saved.message());
    // A damaged file holds nothing to use: those accounts sign in again.
    if (saved.error() != StorageError::kInvalidData) return saved;
    return Result<std::vector<StoredSession>>::Success(std::move(others));
  }
  for (const auto& session : saved.value())
    if (std::none_of(others.begin(),others.end(),[&](const StoredSession& held) { return held.steam_id == session.steam_id; }))
      others.push_back(session);
  return Result<std::vector<StoredSession>>::Success(std::move(others));
}
Result<void> LocalSessionRepository::SetOthers(std::vector<StoredSession> others) const {
  if (Persists()) {
    if (!others.empty()) {
      const auto ready = Prepare();
      if (!ready.ok()) return ready;
    }
    auto saved = store_.SaveOthers(others);
    if (!saved.ok() && report_) report_("saved accounts write failed: " + saved.message());
    if (saved.ok() && vault_) vault_->KeepOthers({});
    return saved;
  }
  vault_->KeepOthers(std::move(others));
  return store_.SaveOthers({});
}
Result<void> LocalSessionRepository::KeepForLater(const StoredSession& session) const {
  auto others = Others();
  if (!others.ok()) return Result<void>::Failure(others.error(),others.message());
  auto list = others.value();
  Forget(&list,session.steam_id);
  list.insert(list.begin(),session);
  return SetOthers(std::move(list));
}
void LocalSessionRepository::DropFromOthers(std::uint64_t steam_id) const {
  auto others = Others();
  if (!others.ok()) return;
  auto list = others.value();
  if (Forget(&list,steam_id)) (void)SetOthers(std::move(list));
}
Result<std::optional<StoredSession>> LocalSessionRepository::Load() const {
  const auto lock = Lock();
  return Current();
}
Result<void> LocalSessionRepository::Save(const StoredSession& session) const {
  const auto lock = Lock();
  // Signed in as somebody else over a current account: that one's sign-in is kept.
  if (const auto current = Current(); current.ok() && current.value() && current.value()->steam_id != session.steam_id) {
    const auto kept = KeepForLater(*current.value());
    if (!kept.ok()) return kept;
  }
  auto saved = SetCurrent(session);
  if (saved.ok()) DropFromOthers(session.steam_id);
  return saved;
}
Result<void> LocalSessionRepository::Clear() const {
  const auto lock = Lock();
  // An older sign-in of this account must not come back as one to switch to.
  if (const auto current = Current(); current.ok() && current.value()) DropFromOthers(current.value()->steam_id);
  if (vault_) vault_->Drop();
  return ClearSaved();
}
Result<void> LocalSessionRepository::Switch(std::uint64_t steam_id) const {
  const auto lock = Lock();
  const auto current = Current();
  // A damaged session.v1 holds no account to keep.
  if (!current.ok() && current.error() != StorageError::kInvalidData)
    return Result<void>::Failure(current.error(),current.message());
  const StoredSession* leaving = current.ok() && current.value() ? &*current.value() : nullptr;
  if (leaving && leaving->steam_id == steam_id) return Result<void>::Success();
  std::optional<StoredSession> next;
  if (steam_id) {
    const auto others = Others();
    if (!others.ok()) return Result<void>::Failure(others.error(),others.message());
    for (const auto& session : others.value())
      if (session.steam_id == steam_id) next = session;
    if (!next) return Result<void>::Failure(StorageError::kNotFound,"No saved sign-in for this account");
  }
  if (leaving) {
    const auto kept = KeepForLater(*leaving);
    if (!kept.ok()) return kept;
  }
  if (!next) {
    const auto cleared = ClearSaved();
    if (cleared.ok() && vault_) vault_->Drop();
    return cleared;
  }
  const auto switched = SetCurrent(*next);
  if (switched.ok()) DropFromOthers(steam_id);
  return switched;
}
Result<std::vector<SavedAccount>> LocalSessionRepository::SavedAccounts() const {
  const auto lock = Lock();
  const auto others = Others();
  if (!others.ok()) return Result<std::vector<SavedAccount>>::Failure(others.error(),others.message());
  const auto current = Current();
  std::vector<SavedAccount> accounts;
  for (const auto& session : others.value())
    if (!current.ok() || !current.value() || current.value()->steam_id != session.steam_id)
      accounts.push_back({session.steam_id,session.account_name});
  return Result<std::vector<SavedAccount>>::Success(std::move(accounts));
}
Result<void> LocalSessionRepository::ForgetAll() const {
  const auto lock = Lock();
  if (vault_) { vault_->Drop(); vault_->KeepOthers({}); }
  const auto cleared = ClearSaved();
  const auto others = store_.SaveOthers({});
  return cleared.ok() ? others : cleared;
}
Result<void> LocalSessionRepository::SetPersist(bool persist) const {
  if (!vault_) return Result<void>::Success();
  const auto lock = Lock();
  if (vault_->persist_ == persist) return Result<void>::Success();
  if (persist) {
    vault_->persist_ = true;
    // Not saved: a session stays in memory and keeps working until Playden closes.
    auto others = Result<void>::Success();
    if (!vault_->others_.empty()) {
      const auto all = Others();
      others = all.ok() ? SetOthers(all.value()) : Result<void>::Failure(all.error(),all.message());
    }
    if (!vault_->session_) return others;
    auto saved = SaveToDisk(*vault_->session_);
    if (!saved.ok()) {
      if (report_) report_("session storage save failed: " + saved.message());
      return saved;
    }
    vault_->Drop();
    return others;
  }
  if (const auto all = Others(); all.ok()) vault_->KeepOthers(all.value());
  vault_->persist_ = false;
  if (!vault_->session_) {
    auto loaded = LoadSaved();
    if (loaded.ok() && loaded.value()) {
      vault_->Keep(*loaded.value());
      steam::ZeroizeSecret(loaded.value()->refresh_token);
      steam::ZeroizeSecret(loaded.value()->access_token);
    }
  }
  const auto others = store_.SaveOthers({});
  const auto cleared = ClearSaved();
  return cleared.ok() ? others : cleared;
}
}
