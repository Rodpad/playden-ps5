#pragma once

#include "platform/storage.h"

#include <cstdint>
#include <optional>
#include <string>
#include <vector>

namespace playden {

struct StoredSession {
  std::uint64_t steam_id = 0;
  std::string account_name;
  std::string refresh_token;
  std::string access_token;
  std::optional<std::uint32_t> cell_id;
};

// A Steam account whose sign-in is kept on this console. Never carries a token.
struct SavedAccount {
  std::uint64_t steam_id = 0;
  std::string account_name;
};

class SessionRepository {
 public:
  virtual ~SessionRepository() = default;
  virtual Result<std::optional<StoredSession>> Load() const = 0;
  virtual Result<void> Save(const StoredSession& session) const = 0;
  // Signs the current account out: its sign-in is deleted. Other accounts' kept sign-ins stay.
  virtual Result<void> Clear() const = 0;
  // Keeps the current account's sign-in for later and makes `steam_id`'s kept one current (0: none is current
  // afterwards). kNotFound, with nothing changed, when no sign-in is kept for it. A repository that keeps only one
  // sign-in can't switch: leaving an account deletes its sign-in.
  virtual Result<void> Switch(std::uint64_t steam_id) const {
    return steam_id ? Result<void>::Failure(StorageError::kNotFound, "no saved sign-in for this account") : Clear();
  }
  // The accounts Switch can go to: every kept sign-in but the current one, the last used first.
  virtual Result<std::vector<SavedAccount>> SavedAccounts() const {
    return Result<std::vector<SavedAccount>>::Success({});
  }
};

class SessionStore final : public SessionRepository {
 public:
  explicit SessionStore(Storage& storage) : storage_(storage) {}

  Result<std::optional<StoredSession>> Load() const override;
  Result<void> Save(const StoredSession& session) const override;
  Result<void> Clear() const override;

  // The other accounts' kept sign-ins (saved-sessions.v1), the last used first. A missing file is none; a damaged one
  // is kInvalidData. An empty list removes the file. At most kMaximumOthers are written: the oldest go.
  static constexpr std::size_t kMaximumOthers = 8;
  Result<std::vector<StoredSession>> LoadOthers() const;
  Result<void> SaveOthers(const std::vector<StoredSession>& sessions) const;

 private:
  Storage& storage_;
};

}  // namespace playden
