#include <curl/curl.h>
#include <gtest/gtest.h>

#include <set>
#include <string>

// The bundled libcurl is configured by contrib/curl-cmake/config/curl_config.h, not by curl's own
// build. A curl update can rename or drop a macro of that file, and the library still builds, so
// these tests check what the library reports at run time.

namespace {

const curl_version_info_data & curlInfo() {
    return *curl_version_info(CURLVERSION_NOW);
}

std::set<std::string> toSet(const char * const * names) {
    std::set<std::string> result;
    for (auto name = names; name && *name; ++name)
        result.insert(*name);
    return result;
}

} // namespace

TEST(BundledCurl, SupportsOnlyHttpAndHttps) {
    EXPECT_EQ(toSet(curlInfo().protocols), (std::set<std::string>{"http", "https"}));
}

TEST(BundledCurl, ResolvesHostNamesAsynchronously) {
    // The driver uses the multi interface with CURLOPT_NOSIGNAL. With the synchronous resolver, a host
    // name lookup blocks the transfer, and CURLOPT_CONNECTTIMEOUT does not limit it.
    EXPECT_TRUE(curlInfo().features & CURL_VERSION_ASYNCHDNS);
}

TEST(BundledCurl, HasOnlyTheConfiguredFeatures) {
    // A feature that curl adds, or that a changed macro enables or disables, must be reviewed against
    // config/curl_config.h.
    std::set<std::string> expected{"AsynchDNS", "HTTPS-proxy", "IPv6", "Largefile", "SSL", "threadsafe"};
#if defined(_WIN32)
    expected.insert({"SSPI", "Unicode"});
#endif
    EXPECT_EQ(toSet(curlInfo().feature_names), expected);
}
