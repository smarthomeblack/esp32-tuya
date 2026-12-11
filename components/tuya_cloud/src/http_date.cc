#include "http_date.h"

#include <cstdio>
#include <cstring>

namespace tuya_cloud {

namespace {

// Days since 1970-01-01 for a proleptic Gregorian date (H. Hinnant).
int64_t DaysFromCivil(int64_t y, unsigned m, unsigned d) {
    y -= m <= 2;
    const int64_t era = (y >= 0 ? y : y - 399) / 400;
    const unsigned yoe = static_cast<unsigned>(y - era * 400);
    const unsigned doy = (153 * (m + (m > 2 ? -3 : 9)) + 2) / 5 + d - 1;
    const unsigned doe = yoe * 365 + yoe / 4 - yoe / 100 + doy;
    return era * 146097 + static_cast<int64_t>(doe) - 719468;
}

int DaysInMonth(int year, unsigned month) {
    static constexpr int kDays[] = {31, 28, 31, 30, 31, 30, 31, 31, 30, 31, 30, 31};
    const bool leap = (year % 4 == 0 && year % 100 != 0) || year % 400 == 0;
    return month == 2 && leap ? 29 : kDays[month - 1];
}

}  // namespace

bool ParseHttpDate(const char* s, int64_t* epoch_s) {
    static const char* const kMonths[] = {"Jan", "Feb", "Mar", "Apr", "May", "Jun",
                                          "Jul", "Aug", "Sep", "Oct", "Nov", "Dec"};
    if (s == nullptr || epoch_s == nullptr) {
        return false;
    }
    char wday[4] = {}, mon[4] = {}, zone[4] = {};
    int day = 0, year = 0, hh = 0, mm = 0, ss = 0;
    // The weekday is followed by a comma: "%3s" alone stops at "Thu," and never matches.
    if (std::sscanf(s, "%3s, %d %3s %d %d:%d:%d %3s", wday, &day, mon, &year, &hh, &mm, &ss,
                    zone) != 8 ||
        std::strcmp(zone, "GMT") != 0) {
        return false;
    }
    unsigned month = 0;
    for (unsigned i = 0; i < 12; ++i) {
        if (std::strcmp(mon, kMonths[i]) == 0) {
            month = i + 1;
            break;
        }
    }
    if (month == 0 || year < 2024 || day < 1 || day > DaysInMonth(year, month) || hh < 0 ||
        hh > 23 || mm < 0 || mm > 59 || ss < 0 || ss > 60) {
        return false;
    }
    *epoch_s =
        DaysFromCivil(year, month, static_cast<unsigned>(day)) * 86400 + hh * 3600 + mm * 60 + ss;
    return true;
}

}  // namespace tuya_cloud
