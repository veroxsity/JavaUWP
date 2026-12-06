// Checks the offline account helpers without needing the uwp or appx build.
#include "../offline_account.h"

#include <cstdio>
#include <string>

namespace {

int g_failures = 0;
int g_checks = 0;

void Check(bool condition, const char* what, const std::string& got) {
    ++g_checks;
    if (condition) return;
    ++g_failures;
    printf("FAIL %s\n  got: %s\n", what, got.c_str());
}

void CheckEq(const std::string& actual, const std::string& expected, const char* what) {
    Check(actual == expected, what, actual + "\n  want: " + expected);
}

void TestUuidVectors() {
    CheckEq(GenerateOfflineUuid("Hayul64"),
        "25079c41-9e41-3c29-90bb-44ecc9207a25", "uuid for Hayul64");
    CheckEq(GenerateOfflineUuid("Notch"),
        "b50ad385-829d-3141-a216-7e7d7539ba7f", "uuid for Notch");
    CheckEq(GenerateOfflineUuid("offline_user"),
        "e5f77cd8-60ad-3e33-9b47-1af9e947585e", "uuid for offline_user");
}

void TestUuidShape() {
    const std::string uuid = GenerateOfflineUuid("ShapeTest");
    Check(uuid.size() == 36, "uuid has the dashed length", uuid);
    if (uuid.size() != 36) return;
    Check(uuid[8] == '-' && uuid[13] == '-' && uuid[18] == '-' && uuid[23] == '-',
        "uuid has dashes in the standard places", uuid);
    Check(uuid[14] == '3', "uuid has the version 3 nibble", uuid);
    const char variant = uuid[19];
    Check(variant == '8' || variant == '9' || variant == 'a' || variant == 'b',
        "uuid has the IETF variant bits", uuid);
}

void TestUsernameValidation() {
    std::string error;
    Check(ValidateOfflineUsername("abc", error), "a 3 character name is allowed", error);
    Check(ValidateOfflineUsername("Hayul_64", error), "underscores are allowed", error);
    Check(ValidateOfflineUsername("0123456789ABCDEF", error), "a 16 character name is allowed", error);

    Check(!ValidateOfflineUsername("ab", error), "a 2 character name is rejected", error);
    Check(!ValidateOfflineUsername("0123456789ABCDEFG", error), "a 17 character name is rejected", error);
    Check(!ValidateOfflineUsername("has space", error), "a space is rejected", error);
    Check(!ValidateOfflineUsername("hyphen-name", error), "a hyphen is rejected", error);
    Check(!ValidateOfflineUsername("dot.name", error), "a dot is rejected", error);
    Check(!ValidateOfflineUsername("caf\xc3\xa9", error), "a non ascii name is rejected", error);
}

void TestUsernameIsCaseSensitive() {
    Check(GenerateOfflineUuid("Player") != GenerateOfflineUuid("player"),
        "different cases give different ids", GenerateOfflineUuid("Player"));
}

} // namespace

int main() {
    TestUuidVectors();
    TestUuidShape();
    TestUsernameValidation();
    TestUsernameIsCaseSensitive();

    printf("%d checks, %d failures\n", g_checks, g_failures);
    return g_failures == 0 ? 0 : 1;
}
