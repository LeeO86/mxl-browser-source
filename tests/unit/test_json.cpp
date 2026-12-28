// SPDX-License-Identifier: MIT
#include <doctest/doctest.h>

#include <string>

#include "util/json.hpp"

using mbs::util::parseJson;

namespace
{
    std::string repeat(std::string const& text, int count)
    {
        std::string out;
        for (int i = 0; i < count; ++i)
        {
            out += text;
        }
        return out;
    }

    bool parses(std::string const& text)
    {
        picojson::value v;
        return parseJson(v, text).empty();
    }
}

TEST_CASE("very deep JSON is refused instead of overflowing the stack")
{
    CHECK_FALSE(parses(repeat("[", 100'000)));
    CHECK_FALSE(parses(repeat(R"({"a":)", 60'000)));
    CHECK_FALSE(parses(repeat("[", 100'000) + repeat("]", 100'000)));
    CHECK(parses(repeat("[", 64) + repeat("]", 64)));
    CHECK_FALSE(parses(repeat("[", 65) + repeat("]", 65)));
    // Brackets in strings and closed ones do not count.
    CHECK(parses("[\"" + repeat("[{", 1000) + "\", \"\\\"" + repeat("[", 1000) + "\"]"));
    CHECK(parses("[" + repeat("[],", 1000) + "{}]"));
}
