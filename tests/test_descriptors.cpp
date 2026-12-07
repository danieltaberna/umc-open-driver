#include "test.h"
#include "usb/UacDescriptors.h"

#include <fstream>
#include <iterator>
#include <optional>
#include <string>
#include <vector>

using namespace umc22::usb;

static std::vector<uint8_t> loadFixture(const char* name) {
    std::ifstream f(std::string(UMC22_FIXTURES) + "/" + name, std::ios::binary);
    return {std::istreambuf_iterator<char>(f), std::istreambuf_iterator<char>()};
}

TEST_CASE(rejects_garbage) {
    const uint8_t junk[] = {0x09, 0x04, 0x00};
    CHECK(!parseConfiguration(junk).has_value());
}

TEST_CASE(rejects_truncated_total_length) {
    const uint8_t cfg[] = {0x09, 0x02, 0xFF, 0x00, 0x01, 0x01, 0x00, 0x80, 0x32};
    CHECK(!parseConfiguration(cfg).has_value());
}

// Fixture captured from a real UMC22 with `umc22_probe descriptors --save`.
static std::optional<DeviceModel> loadUmc22() { return parseConfiguration(loadFixture("umc22_config.bin")); }

TEST_CASE(umc22_basic_configuration) {
    auto m = loadUmc22();
    REQUIRE(m.has_value());
    CHECK(m->uacVersion == 0x0100);
    CHECK(m->maxPowerMa == 100);
    CHECK(m->warnings.empty());
}

TEST_CASE(umc22_playback_alt) {
    auto m = loadUmc22();
    REQUIRE(m.has_value());
    const auto* alt = m->findStreaming(true, 2, 48000);
    REQUIRE(alt != nullptr);
    CHECK(alt->interfaceNumber == 1);
    CHECK(alt->alternate == 1);
    CHECK(alt->bitResolution == 16);
    const auto* ep = alt->dataEndpoint();
    REQUIRE(ep != nullptr);
    CHECK(ep->address == 0x02);
    CHECK(ep->syncType() == 2); // adaptive: rate follows the data we send
    CHECK(ep->maxPacket == 192);
    CHECK(!ep->hasSampleRateControl());
    CHECK((m->rates(true) == std::vector<uint32_t>{32000, 44100, 48000}));
}

TEST_CASE(umc22_capture_alt_per_rate) {
    auto m = loadUmc22();
    REQUIRE(m.has_value());
    struct { uint32_t rate; uint8_t alt; uint16_t maxPacket; } expected[] = {
        {48000, 1, 196}, {44100, 3, 180}, {32000, 5, 132}, {22050, 7, 92},
        {16000, 9, 68},  {11025, 15, 48}, // 8000 Hz only exists as 8-bit
    };
    for (const auto& e : expected) {
        const auto* alt = m->findStreaming(false, 2, e.rate);
        REQUIRE(alt != nullptr);
        CHECK(alt->interfaceNumber == 2);
        CHECK(alt->alternate == e.alt);
        CHECK(alt->bitResolution == 16);
        CHECK(alt->dataEndpoint()->address == 0x84);
        CHECK(alt->dataEndpoint()->maxPacket == e.maxPacket);
    }
    CHECK((m->rates(false) == std::vector<uint32_t>{11025, 16000, 22050, 32000, 44100, 48000}));
}

TEST_CASE(umc22_feature_unit) {
    auto m = loadUmc22();
    REQUIRE(m.has_value());
    const auto* fu = m->featureUnitFeeding(0x0300);
    REQUIRE(fu != nullptr);
    CHECK(fu->id == 3);
    REQUIRE(fu->controls.size() == 3);
    CHECK(fu->controls[0] == kFuMute);
    CHECK(fu->controls[1] == kFuVolume);
    CHECK(fu->controls[2] == kFuVolume);
}

TEST_CASE(umc22_hid_interface) {
    auto m = loadUmc22();
    REQUIRE(m.has_value());
    bool found = false;
    for (const auto& a : m->alts)
        if (a.isHid() && a.interfaceNumber == 3 && a.endpoints.size() == 1 && a.endpoints[0].address == 0x85)
            found = true;
    CHECK(found);
}
