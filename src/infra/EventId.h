#pragma once

#include <string>

namespace ors
{
namespace infra
{

/**
 * Generate a UUIDv7 in canonical text form (36 lowercase hex characters with
 * dashes, no terminator).
 *
 * Layout: 48-bit big-endian Unix milliseconds, version nibble 7, RFC 4122
 * variant (10xx), remainder random.
 */
std::string generateUuidV7();

/**
 * Event ids must be generated exactly once per execution event.
 *
 * Fills the contract `EventId` field (char[36] + '\0') only when it is empty.
 * A resend, a replay or a decode/re-encode round trip must call this again and
 * keep the original value: the same logical event has to carry the same id on
 * every transmission, otherwise strategy-side fill idempotency breaks.
 *
 * @return true when a new id was generated, false when the existing value was kept.
 */
bool ensureEventIdString(char (&field)[37]);

} // namespace infra
} // namespace ors
