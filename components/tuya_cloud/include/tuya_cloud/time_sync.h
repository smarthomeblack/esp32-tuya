#pragma once

#include <cstdint>

namespace tuya_cloud {

/// Wall-clock time source for the request pipeline (milliseconds everywhere; esp_timer for
/// durations). NowMs() reports the boot epoch until a successful SyncBlocking() (which needs the
/// network up).
class TimeSync {
public:
    /// Milliseconds since the Unix epoch from gettimeofday. Not monotonic
    /// (an SNTP step jumps it); use esp_timer for durations.
    static int64_t NowMs();

    /// True once the wall clock holds a real date (set by SNTP or the HTTP
    /// Date fallback). Signed Tuya requests must not go out before this:
    /// a 1970 timestamp is answered with "sign invalid".
    static bool ClockValid();

    /// Blocking time sync: cycles SNTP over CONFIG_TUYA_NTP_SERVER and fallback
    /// servers (one short attempt each) until timeout_ms, then falls back to the
    /// HTTP Date header. Repeatable. Returns false on timeout; requires the network.
    bool SyncBlocking(uint32_t timeout_ms);

private:
    bool SyncFromHttpDate();
};

}  // namespace tuya_cloud
