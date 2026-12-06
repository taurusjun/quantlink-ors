// Contract test for the execution event id (contract `EventId`, char[36]).
//
// The strategy layer keys fill idempotency on this value (009 §9, 010 §5.4), so
// ORS must generate it exactly once per execution event and every resend must
// carry the same string. These assertions guard the generator and the
// generate-once rule; the wire round trip is covered by ctp_ors_codec and the
// Java contract test.

#include <chrono>
#include <cstring>
#include <iostream>
#include <set>
#include <string>

#include "infra/EventId.h"

namespace
{

bool isLowerHex(char c)
{
    return (c >= '0' && c <= '9') || (c >= 'a' && c <= 'f');
}

bool hasUuidV7Layout(const std::string& id)
{
    if (id.size() != 36) {
        return false;
    }
    for (std::size_t i = 0; i < id.size(); ++i) {
        if (i == 8 || i == 13 || i == 18 || i == 23) {
            if (id[i] != '-') {
                return false;
            }
            continue;
        }
        if (!isLowerHex(id[i])) {
            return false;
        }
    }

    // version nibble and RFC 4122 variant
    if (id[14] != '7') {
        return false;
    }
    const char variant = id[19];
    return variant == '8' || variant == '9' || variant == 'a' || variant == 'b';
}

std::uint64_t uuidV7Millis(const std::string& id)
{
    const std::string prefix = id.substr(0, 8) + id.substr(9, 4);
    return std::stoull(prefix, nullptr, 16);
}

} // namespace

int main()
{
    // 1. A generated id is a well-formed UUIDv7 string.
    const std::string first = ::ors::infra::generateUuidV7();
    if (!hasUuidV7Layout(first)) {
        std::cerr << "generated id is not a UUIDv7 text form: " << first << '\n';
        return 1;
    }

    // 2. The 48-bit prefix is the current epoch millisecond, so ids sort with time.
    const auto now = std::chrono::duration_cast<std::chrono::milliseconds>(
        std::chrono::system_clock::now().time_since_epoch()).count();
    const auto generated = static_cast<long long>(uuidV7Millis(first));
    if (generated > now + 1000 || generated < now - 5000) {
        std::cerr << "uuidv7 timestamp prefix is out of range: " << generated
                  << " vs " << now << '\n';
        return 1;
    }

    // 3. Generation does not repeat within one millisecond window.
    std::set<std::string> seen;
    constexpr int kSamples = 20000;
    for (int i = 0; i < kSamples; ++i) {
        const std::string id = ::ors::infra::generateUuidV7();
        if (!hasUuidV7Layout(id)) {
            std::cerr << "sample " << i << " is malformed: " << id << '\n';
            return 1;
        }
        seen.insert(id);
    }
    if (seen.size() != static_cast<std::size_t>(kSamples)) {
        std::cerr << "uuidv7 collision: " << kSamples - seen.size() << " duplicates\n";
        return 1;
    }

    // 4. An empty field is filled once.
    char field[37]{};
    if (!::ors::infra::ensureEventIdString(field)) {
        std::cerr << "empty event id was not filled\n";
        return 1;
    }
    const std::string assigned(field);
    if (!hasUuidV7Layout(assigned)) {
        std::cerr << "filled event id is malformed: " << assigned << '\n';
        return 1;
    }

    // 5. A second call keeps the value: resending the same event must not mint a
    //    new id.
    if (::ors::infra::ensureEventIdString(field)) {
        std::cerr << "event id was regenerated on the second call\n";
        return 1;
    }
    if (std::strcmp(field, assigned.c_str()) != 0) {
        std::cerr << "event id changed on the second call\n";
        return 1;
    }

    // 6. A resend path that rebuilds the message from the wire copies the field
    //    and calls ensure again; the copied value must survive untouched.
    char resent[37]{};
    std::memcpy(resent, field, sizeof(resent));
    if (::ors::infra::ensureEventIdString(resent)) {
        std::cerr << "event id was regenerated on resend\n";
        return 1;
    }
    if (std::strcmp(resent, field) != 0) {
        std::cerr << "event id diverged after resend\n";
        return 1;
    }

    // 7. A value restored from a snapshot/replay is authoritative and must not be
    //    overwritten.
    char restored[37]{};
    std::strcpy(restored, "018f3f7e-7c00-7a2b-8c31-2f4e5d6a7b8c");
    if (::ors::infra::ensureEventIdString(restored)) {
        std::cerr << "prefilled event id was overwritten\n";
        return 1;
    }
    if (std::strcmp(restored, "018f3f7e-7c00-7a2b-8c31-2f4e5d6a7b8c") != 0) {
        std::cerr << "prefilled event id changed\n";
        return 1;
    }

    return 0;
}
