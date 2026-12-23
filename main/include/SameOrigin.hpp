#pragma once
#include <algorithm>
#include <string_view>

/**
 * Cross-site request check, free of ESP-IDF so that it can be tested on a host (test_host/origin_test.cpp).
 *
 * Browsers attach the saved login to requests started by foreign pages, but they also tell where a
 * POST/DELETE or WebSocket came from ("Origin"). No Origin = not a browser (curl, scripts): allowed.
 */
inline bool isSameOrigin(std::string_view origin, std::string_view host) {
  if (origin.empty()) return true;
  for (std::string_view scheme : {"http://", "https://"}) {
    if (!origin.starts_with(scheme)) continue;
    origin.remove_prefix(scheme.size());
    const auto lower = [](char c) { return c >= 'A' && c <= 'Z' ? char(c + 32) : c; };
    return !origin.empty() && std::equal(origin.begin(), origin.end(), host.begin(), host.end(),
                                         [&](char a, char b) { return lower(a) == lower(b); });
  }
  return false;   // "null" and anything unknown
}
