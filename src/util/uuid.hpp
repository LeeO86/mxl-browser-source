// SPDX-License-Identifier: MIT
#pragma once

#include <array>
#include <cstdint>
#include <optional>
#include <string>
#include <string_view>

namespace mbs::util
{
    /// Canonical lowercase 8-4-4-4-12 UUID handling.
    struct Uuid
    {
        std::array<std::uint8_t, 16> bytes{};

        [[nodiscard]] std::string toString() const;
        [[nodiscard]] bool isNil() const;

        bool operator==(Uuid const&) const = default;
    };

    /// Parses a canonical UUID string; returns nullopt on malformed input.
    std::optional<Uuid> parseUuid(std::string_view s);

    /// The same id: UUIDs are compared as such (capital letters do not matter), other text as it is.
    bool sameId(std::string_view a, std::string_view b);

    /// Deterministic derivation of a replacement flow UUID after a format
    /// change (§3.8): SHA-1-free name-based mix of the configured UUID and a
    /// format signature (RFC 4122 version-4 layout, deterministic content).
    Uuid deriveUuid(Uuid const& base, std::string_view name);

    /// RFC 4122 UUID version 5 (SHA-1). `name` is hashed with the raw bytes of `ns`.
    Uuid uuidV5(Uuid const& ns, std::string_view name);

    /// DNS namespace from RFC 4122 Appendix C (`6ba7b810-9dad-11d1-80b4-00c04fd430c8`).
    Uuid uuidNamespaceDns();

    /// SHA-1 digest (also the WebSocket handshake's).
    std::array<std::uint8_t, 20> sha1(std::string_view data);
}
