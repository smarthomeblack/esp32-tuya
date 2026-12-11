#pragma once

#include <cstdint>

namespace tuya_cloud {

/// Parses an RFC 7231 IMF-fixdate ("Sun, 06 Nov 1994 08:49:37 GMT") into
/// Unix seconds. Rejects other formats, impossible dates and years < 2024.
bool ParseHttpDate(const char* s, int64_t* epoch_s);

}  // namespace tuya_cloud
