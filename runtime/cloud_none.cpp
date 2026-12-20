// No-op cloud save HTTP backend for builds without libcurl (e.g. minimal Android builds).
#include "cloud_http.h"

CloudResp cloud_http_send(const std::string &, const std::string &, const s3::Headers &,
                          const std::string &, double, bool, const CloudProgress &) {
    CloudResp r;
    r.error = "cloud saves are disabled in this build";
    return r;
}

std::string cloud_keychain_get(const std::string &) { return ""; }
void cloud_keychain_clear(const std::string &) {}
bool cloud_keychain_set(const std::string &, const std::string &) { return false; }
