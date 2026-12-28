// SPDX-License-Identifier: MIT
// The one way into picojson for data from outside (requests, files, pages). picojson calls itself
// for every nested array and object without a limit, so very deep input would overflow the stack.
#pragma once

#include <string>

#include "picojson/picojson.h"

namespace mbs::util
{
    constexpr int kMaxJsonDepth = 64;

    /// True when more than kMaxJsonDepth arrays and objects are open at once (brackets in strings do not count).
    inline bool jsonTooDeep(std::string const& text)
    {
        int depth = 0;
        bool inString = false;
        for (std::size_t i = 0; i < text.size(); ++i)
        {
            char const c = text[i];
            if (inString)
            {
                if (c == '\\')
                {
                    ++i;
                }
                else if (c == '"')
                {
                    inString = false;
                }
            }
            else if (c == '"')
            {
                inString = true;
            }
            else if (c == '[' || c == '{')
            {
                if (++depth > kMaxJsonDepth)
                {
                    return true;
                }
            }
            else if (c == ']' || c == '}')
            {
                --depth;
            }
        }
        return false;
    }

    /// picojson::parse with the depth limit; returns the error text (empty when it parsed).
    inline std::string parseJson(picojson::value& out, std::string const& text)
    {
        return jsonTooDeep(text) ? "nested deeper than " + std::to_string(kMaxJsonDepth) + " levels" : picojson::parse(out, text);
    }
}
