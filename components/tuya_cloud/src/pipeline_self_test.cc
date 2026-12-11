#include "tuya_cloud/pipeline_self_test.h"

#include <esp_log.h>

#include <cstdint>
#include <cstdio>
#include <string>

#include "http_date.h"
#include "pipeline_vectors.h"
#include "signing.h"

static const char* TAG = "PipelineSelfTest";

namespace tuya_cloud {

namespace {

struct TestResult {
    int total = 0;
    int passed = 0;
};

// Keep logged strings readable; URL/encdata are long base64 blobs.
std::string TruncateForLog(const std::string& s, size_t max_chars = 100) {
    if (s.size() <= max_chars) {
        return s;
    }
    return s.substr(0, max_chars) + "...(" + std::to_string(s.size()) + "B)";
}

void CheckEqStr(TestResult& r, const char* case_name, const char* field,
                const std::string& expected, const std::string& got) {
    ++r.total;
    if (expected == got) {
        ++r.passed;
        return;
    }
    ESP_LOGE(TAG, "FAIL %s.%s: expected=\"%s\" got=\"%s\"", case_name, field,
             TruncateForLog(expected).c_str(), TruncateForLog(got).c_str());
}

void TestPipelineVectors(TestResult& r) {
    // Checks every BuildSignedRequest output field (X-sid is "" and still checked).
    for (const pipeline_vectors::PipelineVector& v : pipeline_vectors::kPipeline) {
        const BuiltRequest got =
            BuildSignedRequest(v.endpoint, v.path, v.rid, v.access_token, v.refresh_token,
                               v.time_ms, v.nonce, v.params_json, v.body_json);
        const char* name = v.name;
        CheckEqStr(r, name, "url", v.url, got.url);
        CheckEqStr(r, name, "body", v.body, got.body);
        CheckEqStr(r, name, "app_key", v.app_key, got.app_key);
        CheckEqStr(r, name, "request_id", v.request_id, got.request_id);
        CheckEqStr(r, name, "sid", v.sid, got.sid);
        CheckEqStr(r, name, "time", v.time, got.time);
        CheckEqStr(r, name, "token", v.token, got.token);
        CheckEqStr(r, name, "sign", v.sign, got.sign);
    }
}

void TestPercentEncode(TestResult& r) {
    for (const pipeline_vectors::PercentEncodeVector& v : pipeline_vectors::kPercentEncode) {
        CheckEqStr(r, "percent_encode", "encode", v.expected, PercentEncode(v.input));
    }
}

void CheckTrue(TestResult& r, const char* name, bool condition) {
    ++r.total;
    if (condition) {
        ++r.passed;
        return;
    }
    ESP_LOGE(TAG, "FAIL %s", name);
}

// HTTP Date fallback parser (clock source when every NTP server is blocked).
void TestHttpDate(TestResult& r) {
    struct Accept {
        const char* name;
        const char* input;
        int64_t epoch_s;
    };
    static constexpr Accept kAccept[] = {
        {"http_date.real_header", "Thu, 11 Dec 2026 16:00:00 GMT", 1797004800},
        {"http_date.leap_day", "Thu, 29 Feb 2024 12:34:56 GMT", 1709210096},
        {"http_date.year_end", "Thu, 31 Dec 2026 23:59:59 GMT", 1798761599},
        {"http_date.year_rollover", "Fri, 01 Jan 2027 00:00:00 GMT", 1798761600},
    };
    for (const Accept& v : kAccept) {
        int64_t got = 0;
        CheckTrue(r, v.name, ParseHttpDate(v.input, &got) && got == v.epoch_s);
    }
    static constexpr const char* kReject[] = {
        "Thu 11 Dec 2026 16:00:00 GMT",   // no comma
        "Thu, 11 Foo 2026 16:00:00 GMT",  // unknown month
        "Fri, 30 Feb 2024 00:00:00 GMT",  // impossible day
        "Sun, 31 Dec 2023 23:59:59 GMT",  // before the valid-clock floor
        "Thu, 11 Dec 2026 24:00:00 GMT",  // hour out of range
        "Thu, 11 Dec 2026 16:00:00 PST",  // not GMT
        "",
    };
    int index = 0;
    for (const char* input : kReject) {
        int64_t got = 0;
        char name[40];
        snprintf(name, sizeof(name), "http_date.reject_%d", index++);
        CheckTrue(r, name, !ParseHttpDate(input, &got));
    }
    int64_t untouched = 0;
    CheckTrue(r, "http_date.null_input", !ParseHttpDate(nullptr, &untouched));
}

}  // namespace

bool RunPipelineSelfTest() {
    TestResult r;
    TestPipelineVectors(r);
    TestPercentEncode(r);
    TestHttpDate(r);

    if (r.passed == r.total) {
        ESP_LOGI(TAG, "PIPELINE SELFTEST PASS (%d checks)", r.total);
        return true;
    }
    ESP_LOGE(TAG, "PIPELINE SELFTEST FAIL (%d/%d)", r.passed, r.total);
    return false;
}

}  // namespace tuya_cloud
