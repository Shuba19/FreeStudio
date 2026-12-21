#include "freestudio/packages/PackManifest.hpp"
#include "check.hpp"

using namespace freestudio::packages;

int main()
{
    CHECK(isValidPackId("io.github.someproducer.dark-808"));
    CHECK(!isValidPackId("Dark808"));
    CHECK(!isValidPackId("io..x"));

    CHECK(isValidVersion("1.2.0"));
    CHECK(!isValidVersion("1.2"));
    CHECK(!isValidVersion("01.2.0"));

    CHECK(isSafeEntryPath("content/samples/808.wav"));
    CHECK(!isSafeEntryPath("/etc/passwd"));
    CHECK(!isSafeEntryPath("content/../../.bashrc"));
    CHECK(!isSafeEntryPath("content\\evil.wav"));

    CHECK(isAllowedFileType("content/samples/kick.wav"));
    CHECK(!isAllowedFileType("content/plugin.so"));

    PackManifest m;
    m.id = "io.github.someproducer.dark-808";
    m.name = "Dark 808";
    m.version = "1.0.0";
    m.type = PackType::Instrument;
    m.license = "CC-BY-4.0";
    m.files = {{"content/samples/808.wav", "sha256:00"}};
    CHECK(validate(m).empty());

    m.license.clear();
    m.files.push_back({"../escape.wav", "sha256:00"});
    CHECK(validate(m).size() == 2);
    TEST_MAIN_END();
}
