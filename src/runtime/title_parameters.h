// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include <cstdint>
#include <optional>
#include <string>

namespace playden::runtime {

// param.json attribute3 bit of a title that supports variable refresh rate (VRR). With it the system drives a
// VRR display at the rate the game shows frames, also at 120 Hz, without "Apply to Unsupported Games".
inline constexpr std::uint64_t kTitleAttribute3VariableRefresh = 0x40000;

// The title's attribute3, or nothing when param.json has no single plain decimal "attribute3".
std::optional<std::uint64_t> TitleAttribute3(const std::string& param_json);

// Sets or clears the VRR bit in param.json's single plain decimal "attribute3"; the rest of the text is kept as it
// is. False, with param_json unchanged, for any other layout.
bool SetTitleVariableRefresh(std::string* param_json, bool supported);

// param.json attribute3 bit of a title that is made for PS5 Pro. PSSR (libScePsml) refuses to start in any other title
// (0x8a8a0012), and asks for the version entry kTitleProModeVersion as well.
inline constexpr std::uint64_t kTitleAttribute3ProMode = 0x400000;
// The version of PSSR the title asks for ("psml": {"mfsrVersion": …}), which the title's shell also reads: with the
// entry it loads PSSR's library before anything else (prospero-win's pw_psml_ps5.c).
inline constexpr const char* kTitleProModeVersion = "11.00";

// Whether the title is made for PS5 Pro as Playden writes it: the attribute3 bit and the "psml" entry.
bool TitleHasProMode(const std::string& param_json);

// Sets the PS5 Pro bit in param.json's single plain decimal "attribute3" and adds the "psml" entry after it; the rest
// of the text is kept as it is. True when it has both afterwards. False, with param_json unchanged, for any other
// layout. There is no way back: a title without PS5 Pro mode is written from the kit's own parameters.
bool AddTitleProMode(std::string* param_json);

// param.json attribute bit of a title that shows HDR. The console picks SDR or HDR for a title's whole run when it starts,
// and refuses HDR10 buffers (0x80290003) in a title without the bit.
inline constexpr std::uint64_t kTitleAttributeHdr = 0x20000000;

// Whether the title says it shows HDR, or nothing when param.json has no single plain decimal "attribute".
std::optional<bool> TitleShowsHdr(const std::string& param_json);

// Sets or clears that bit in param.json's single plain decimal "attribute"; the rest of the text is kept as it is.
// False, with param_json unchanged, for any other layout.
bool SetTitleHdr(std::string* param_json, bool shows);

// Removes param.json's single top-level plain decimal "downloadDataSize" entry, the rest of the text kept as it is.
// The system gives a title with one a download-data area of that many MiB (/download0, which a game title never
// uses): it makes /user/download/<ID>/download0.dat when the title is registered, fully allocated, and keeps the
// size it registered with until the title is registered again (#1001). True when param_json has no such key
// afterwards, also when it had none. False, with param_json unchanged, for any other layout.
bool RemoveTitleDownloadData(std::string* param_json);

// Whether param.json may ask for a download-data area: a "downloadDataSize" key anywhere in the text, a top-level
// one however it is spelled, or text that is not a JSON object.
bool TitleRequestsDownloadData(const std::string& param_json);

}  // namespace playden::runtime
