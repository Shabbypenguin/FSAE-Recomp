#include "update_check.hpp"

#include <cstdio>
#include <string>
#include <vector>

static int failures = 0;
#define CHECK(cond)                                                       \
    do {                                                                  \
        if (!(cond)) {                                                    \
            std::fprintf(stderr, "%s:%d: CHECK failed: %s\n", __FILE__, __LINE__, #cond); \
            failures++;                                                   \
        }                                                                 \
    } while (0)

static void test_semver_parse() {
    std::vector<int> parts;

    CHECK(kq9e::parse_semver("0.5.2", parts));
    CHECK(parts.size() == 3);
    CHECK(parts[0] == 0 && parts[1] == 5 && parts[2] == 2);

    CHECK(kq9e::parse_semver("v0.6.0", parts));
    CHECK(parts.size() == 3);
    CHECK(parts[0] == 0 && parts[1] == 6 && parts[2] == 0);

    CHECK(kq9e::parse_semver("V1.2.3", parts));
    CHECK(parts.size() == 3);
    CHECK(parts[0] == 1 && parts[1] == 2 && parts[2] == 3);

    // Suffix is ignored.
    CHECK(kq9e::parse_semver("1.2.3-beta", parts));
    CHECK(parts.size() == 3);
    CHECK(parts[0] == 1 && parts[1] == 2 && parts[2] == 3);

    CHECK(kq9e::parse_semver("1.2.3+build.7", parts));
    CHECK(parts.size() == 3);
    CHECK(parts[0] == 1 && parts[1] == 2 && parts[2] == 3);

    CHECK(kq9e::parse_semver("v2.0.0-rc.1", parts));
    CHECK(parts.size() == 3);
    CHECK(parts[0] == 2 && parts[1] == 0 && parts[2] == 0);

    // Empty / garbage.
    CHECK(!kq9e::parse_semver("", parts));
    CHECK(parts.empty());
    CHECK(!kq9e::parse_semver("garbage", parts));
    CHECK(!kq9e::parse_semver("v", parts));
    CHECK(!kq9e::parse_semver("...", parts));
    CHECK(!kq9e::parse_semver("v.beta", parts));
}

static void test_semver_compare() {
    // Spec cases.
    CHECK(kq9e::semver_is_newer("0.6.0", "0.5.2"));          // newer
    CHECK(!kq9e::semver_is_newer("0.5.2", "0.6.0"));         // not
    CHECK(kq9e::semver_is_newer("0.10.0", "0.9.9"));         // numeric, not lexicographic
    CHECK(!kq9e::semver_is_newer("0.5.2", "0.5.2"));         // equal

    // v prefix.
    CHECK(kq9e::semver_is_newer("v0.6.0", "0.5.2"));
    CHECK(kq9e::semver_is_newer("v0.6.0", "v0.5.2"));
    CHECK(!kq9e::semver_is_newer("v0.5.2", "v0.6.0"));

    // Tag with suffix.
    CHECK(kq9e::semver_is_newer("v0.6.0-beta", "0.5.2"));
    CHECK(!kq9e::semver_is_newer("v0.5.2", "0.6.0-rc1"));
    CHECK(kq9e::compare_semver("1.2.3", "1.2.3-beta") == 0);

    // Empty/garbage: unparseable compares as 0.0.0.
    CHECK(kq9e::compare_semver("", "") == 0);
    CHECK(kq9e::compare_semver("garbage", "0.0.0") == 0);
    CHECK(!kq9e::semver_is_newer("garbage", "0.5.2"));
    CHECK(kq9e::semver_is_newer("0.1.0", "garbage"));
    CHECK(!kq9e::semver_is_newer("", ""));

    // Missing components treated as 0.
    CHECK(kq9e::compare_semver("1", "1.0.0") == 0);
    CHECK(kq9e::compare_semver("1.2", "1.2.0") == 0);
    CHECK(kq9e::semver_is_newer("1.0.1", "1.0"));

    // Direct compare_semver sign.
    CHECK(kq9e::compare_semver("0.5.2", "0.6.0") < 0);
    CHECK(kq9e::compare_semver("0.6.0", "0.5.2") > 0);
    CHECK(kq9e::compare_semver("1.0.0", "1.0.0") == 0);
}

static void test_json_extract() {
    std::string s;
    bool b = false;

    CHECK(kq9e::json_extract_string("{\"tag_name\": \"v0.6.0\"}", "tag_name", s));
    CHECK(s == "v0.6.0");

    CHECK(kq9e::json_extract_string("{\"tag_name\" :  \"v1.2.3\"}", "tag_name", s));
    CHECK(s == "v1.2.3");

    CHECK(kq9e::json_extract_bool("{\"prerelease\": true}", "prerelease", b));
    CHECK(b == true);
    CHECK(kq9e::json_extract_bool("{\"draft\": false}", "draft", b));
    CHECK(b == false);

    CHECK(!kq9e::json_extract_string("{\"other\": \"x\"}", "tag_name", s));
    CHECK(!kq9e::json_extract_bool("{\"x\": 1}", "prerelease", b));

    // Escaped quote inside string.
    CHECK(kq9e::json_extract_string("{\"name\": \"say \\\"hi\\\"\"}", "name", s));
    CHECK(s == "say \"hi\"");
}

static void test_parse_github_release_json() {
    // Sample shaped like the GitHub releases/latest response.
    const std::string body =
        "{\n"
        "  \"url\": \"https://api.github.com/repos/Shabbypenguin/FSAE-Recomp/releases/123\",\n"
        "  \"html_url\": \"https://github.com/Shabbypenguin/FSAE-Recomp/releases/tag/v0.6.0\",\n"
        "  \"tag_name\": \"v0.6.0\",\n"
        "  \"name\": \"FourSwordsRecomp v0.6.0\",\n"
        "  \"draft\": false,\n"
        "  \"prerelease\": false,\n"
        "  \"created_at\": \"2026-12-10T00:00:00Z\"\n"
        "}\n";

    kq9e::ReleaseInfo info;
    CHECK(kq9e::parse_github_latest_release_json(body, info));
    CHECK(info.found_tag);
    CHECK(info.found_url);
    CHECK(info.tag_name == "v0.6.0");
    CHECK(info.html_url == "https://github.com/Shabbypenguin/FSAE-Recomp/releases/tag/v0.6.0");
    CHECK(info.draft == false);
    CHECK(info.prerelease == false);

    // Draft / prerelease flags.
    const std::string prerelease_body =
        "{\"tag_name\":\"v0.7.0-beta\",\"html_url\":\"https://example.com/r\",\"draft\":false,\"prerelease\":true}";
    kq9e::ReleaseInfo pre;
    CHECK(kq9e::parse_github_latest_release_json(prerelease_body, pre));
    CHECK(pre.prerelease == true);
    CHECK(pre.draft == false);

    const std::string draft_body =
        "{\"tag_name\":\"v0.7.0\",\"html_url\":\"https://example.com/r\",\"draft\":true,\"prerelease\":false}";
    kq9e::ReleaseInfo draft;
    CHECK(kq9e::parse_github_latest_release_json(draft_body, draft));
    CHECK(draft.draft == true);

    // Missing tag_name => parse fails.
    kq9e::ReleaseInfo bad;
    CHECK(!kq9e::parse_github_latest_release_json("{\"html_url\":\"https://example.com\"}", bad));
    CHECK(!bad.found_tag);
}

static void test_parse_github_releases_atom() {
    const std::string atom =
        "<?xml version=\"1.0\" encoding=\"UTF-8\"?>\n"
        "<feed xmlns=\"http://www.w3.org/2005/Atom\">\n"
        "  <title>Releases</title>\n"
        "  <entry>\n"
        "    <id>tag:github.com,2008:Repository/123/v1.0.2</id>\n"
        "    <updated>2026-12-18T00:00:00Z</updated>\n"
        "    <link rel=\"alternate\" type=\"text/html\" href=\"https://github.com/Shabbypenguin/FSAE-Recomp/releases/tag/v1.0.2\"/>\n"
        "    <title>v1.0.2</title>\n"
        "  </entry>\n"
        "  <entry>\n"
        "    <id>tag:github.com,2008:Repository/123/v1.0.1</id>\n"
        "    <link rel=\"alternate\" type=\"text/html\" href=\"https://github.com/Shabbypenguin/FSAE-Recomp/releases/tag/v1.0.1\"/>\n"
        "    <title>v1.0.1</title>\n"
        "  </entry>\n"
        "</feed>\n";

    kq9e::ReleaseInfo info;
    CHECK(kq9e::parse_github_releases_atom(atom, info));
    CHECK(info.found_tag);
    CHECK(info.found_url);
    CHECK(info.tag_name == "v1.0.2");
    const std::string suffix = "/releases/tag/v1.0.2";
    CHECK(info.html_url.size() >= suffix.size() &&
          info.html_url.compare(info.html_url.size() - suffix.size(), suffix.size(), suffix) == 0);
    CHECK(info.prerelease == false);
    CHECK(info.draft == false);

    // Empty / garbage / missing link.
    kq9e::ReleaseInfo bad;
    CHECK(!kq9e::parse_github_releases_atom("", bad));
    CHECK(!kq9e::parse_github_releases_atom("this is not xml", bad));
    CHECK(!kq9e::parse_github_releases_atom("<entry><title>no link</title></entry>", bad));

    // release_is_update policy for atom-derived tags.
    kq9e::ReleaseInfo a;
    a.found_tag = true;
    a.found_url = true;
    a.tag_name = "v1.0.2";
    a.html_url = "https://github.com/Shabbypenguin/FSAE-Recomp/releases/tag/v1.0.2";
    a.draft = false;
    a.prerelease = false;
    CHECK(kq9e::release_is_update(a, "1.0.1"));

    kq9e::ReleaseInfo b = a;
    b.tag_name = "v1.0.1";
    CHECK(!kq9e::release_is_update(b, "1.0.1"));
}

static void test_release_is_update_policy() {
    kq9e::ReleaseInfo info;
    info.found_tag = true;
    info.found_url = true;
    info.tag_name = "v0.6.0";
    info.html_url = "https://example.com/release";
    info.draft = false;
    info.prerelease = false;

    // Newer than current => update.
    CHECK(kq9e::release_is_update(info, "0.5.2"));
    CHECK(kq9e::release_is_update(info, "v0.5.2"));

    // Equal or older => no update.
    CHECK(!kq9e::release_is_update(info, "0.6.0"));
    CHECK(!kq9e::release_is_update(info, "0.7.0"));

    // Draft is ignored.
    kq9e::ReleaseInfo draft = info;
    draft.draft = true;
    CHECK(!kq9e::release_is_update(draft, "0.1.0"));

    // Prerelease is not offered as an automatic update (policy).
    kq9e::ReleaseInfo pre = info;
    pre.prerelease = true;
    CHECK(!kq9e::release_is_update(pre, "0.1.0"));

    // Missing/empty tag.
    kq9e::ReleaseInfo notag = info;
    notag.tag_name.clear();
    notag.found_tag = false;
    CHECK(!kq9e::release_is_update(notag, "0.1.0"));
}

int main() {
    test_semver_parse();
    test_semver_compare();
    test_json_extract();
    test_parse_github_release_json();
    test_parse_github_releases_atom();
    test_release_is_update_policy();

    if (failures) {
        std::fprintf(stderr, "%d failure(s)\n", failures);
        return 1;
    }
    std::fprintf(stderr, "ok\n");
    return 0;
}
