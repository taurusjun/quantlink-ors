#include "EventId.h"

#include <array>
#include <chrono>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <random>

namespace ors
{
namespace infra
{

namespace
{

std::mt19937_64& uuidRandom()
{
    static std::mt19937_64 generator([] {
        std::random_device device;
        return (static_cast<std::uint64_t>(device()) << 32) ^ device();
    }());
    return generator;
}

} // namespace

std::string generateUuidV7()
{
    std::array<std::uint8_t, 16> bytes{};

    const auto milliseconds = std::chrono::duration_cast<std::chrono::milliseconds>(
        std::chrono::system_clock::now().time_since_epoch()).count();
    for (std::size_t i = 0; i < 6; ++i) {
        bytes[5 - i] = static_cast<std::uint8_t>(milliseconds >> (i * 8));
    }

    std::uint64_t random = uuidRandom()();
    for (std::size_t i = 6; i < 14; ++i) {
        bytes[i] = static_cast<std::uint8_t>(random >> ((i - 6) * 8));
    }
    random = uuidRandom()();
    bytes[14] = static_cast<std::uint8_t>(random);
    bytes[15] = static_cast<std::uint8_t>(random >> 8);

    bytes[6] = static_cast<std::uint8_t>((bytes[6] & 0x0F) | 0x70);
    bytes[8] = static_cast<std::uint8_t>((bytes[8] & 0x3F) | 0x80);

    char out[37]{};
    std::snprintf(out, sizeof(out),
                  "%02x%02x%02x%02x-%02x%02x-%02x%02x-%02x%02x-%02x%02x%02x%02x%02x%02x",
                  bytes[0], bytes[1], bytes[2], bytes[3], bytes[4], bytes[5],
                  bytes[6], bytes[7], bytes[8], bytes[9], bytes[10], bytes[11],
                  bytes[12], bytes[13], bytes[14], bytes[15]);
    return std::string(out);
}

bool ensureEventIdString(char (&field)[37])
{
    if (field[0] != '\0') {
        return false;
    }

    const std::string id = generateUuidV7();
    std::memcpy(field, id.data(), 36);
    field[36] = '\0';
    return true;
}

} // namespace infra
} // namespace ors
