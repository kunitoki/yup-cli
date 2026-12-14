/*
  ==============================================================================

   This file is part of the YUP library.
   Copyright (c) 2026 - kunitoki@gmail.com

   YUP is an open source library subject to open-source licensing.

   The code included in this file is provided under the terms of the ISC license
   http://www.isc.org/downloads/software-support-policy/isc-license. Permission
   to use, copy, modify, and/or distribute this software for any purpose with or
   without fee is hereby granted provided that the above copyright notice and
   this permission notice appear in all copies.

   YUP IS PROVIDED "AS IS" WITHOUT ANY WARRANTY, AND ALL WARRANTIES, WHETHER
   EXPRESSED OR IMPLIED, INCLUDING MERCHANTABILITY AND FITNESS FOR PURPOSE, ARE
   DISCLAIMED.

  ==============================================================================
*/

#include "yup_CliVersion.h"

using namespace yup;

namespace
{

constexpr const char* digits = "0123456789";

/** A version that may lack its last numbers, or end with a wildcard: "1", "1.2", "1.2.3-beta", "1.*". */
struct PartialVersion
{
    /** The version with the numbers it lacks set to zero. */
    CliVersion getLowest() const
    {
        return { numbers[0], numbers[1], numbers[2], prerelease };
    }

    /** The first version after all the ones starting with its first numbers, up to the one at the index given. */
    CliVersion getNextAfter (int index) const
    {
        CliVersion next;
        next.majorNumber = numbers[0];
        next.minorNumber = index >= 1 ? numbers[1] : 0;
        next.patchNumber = index >= 2 ? numbers[2] : 0;

        if (index == 0)
            ++next.majorNumber;
        else if (index == 1)
            ++next.minorNumber;
        else
            ++next.patchNumber;

        return next;
    }

    int numbers[3] = { 0, 0, 0 };
    int numNumbers = 0;
    bool hasWildcard = false;
    String prerelease;
};

bool isPrerelease (const String& text)
{
    if (text.isEmpty() || text.startsWith (".") || text.endsWith (".") || text.contains (".."))
        return false;

    return text.containsOnly ("0123456789abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ.-");
}

std::optional<PartialVersion> parsePartialVersion (const String& text)
{
    PartialVersion partial;

    auto numbersText = text;

    if (text.containsChar ('-'))
    {
        numbersText = text.upToFirstOccurrenceOf ("-", false, false);
        partial.prerelease = text.fromFirstOccurrenceOf ("-", false, false);

        if (! isPrerelease (partial.prerelease))
            return std::nullopt;
    }

    const auto tokens = StringArray::fromTokens (numbersText, ".", {});
    if (tokens.isEmpty() || tokens.size() > 3)
        return std::nullopt;

    for (const auto& token : tokens)
    {
        if (partial.hasWildcard)
            return std::nullopt;

        if (token == "*")
        {
            partial.hasWildcard = true;
            continue;
        }

        const auto isNumber = token.isNotEmpty() && token.length() <= 9 && token.containsOnly (digits) && (token.length() == 1 || ! token.startsWith ("0"));
        if (! isNumber)
            return std::nullopt;

        partial.numbers[partial.numNumbers++] = token.getIntValue();
    }

    // A pre-release belongs to a full version, and a wildcard stands for the numbers that are not written
    if (partial.prerelease.isNotEmpty() && (partial.numNumbers != 3 || partial.hasWildcard))
        return std::nullopt;

    return partial;
}

int comparePrereleases (const String& first, const String& second)
{
    if (first == second)
        return 0;

    // A version without a pre-release comes after the ones that have one
    if (first.isEmpty() || second.isEmpty())
        return first.isEmpty() ? 1 : -1;

    const auto firstParts = StringArray::fromTokens (first, ".", {});
    const auto secondParts = StringArray::fromTokens (second, ".", {});

    for (int i = 0; i < jmin (firstParts.size(), secondParts.size()); ++i)
    {
        const auto& a = firstParts[i];
        const auto& b = secondParts[i];

        const auto aIsNumber = a.containsOnly (digits);
        const auto bIsNumber = b.containsOnly (digits);

        int order = 0;

        if (aIsNumber && bIsNumber)
            order = a.length() != b.length() ? a.length() - b.length() : a.compare (b);
        else if (aIsNumber != bIsNumber)
            order = aIsNumber ? -1 : 1;
        else
            order = a.compare (b);

        if (order != 0)
            return order;
    }

    return firstParts.size() - secondParts.size();
}

} // namespace

//==============================================================================

std::optional<CliVersion> CliVersion::parse (const String& text)
{
    const auto partial = parsePartialVersion (text);

    if (! partial.has_value() || partial->numNumbers != 3 || partial->hasWildcard)
        return std::nullopt;

    return partial->getLowest();
}

String CliVersion::toString() const
{
    auto text = String (majorNumber) + "." + String (minorNumber) + "." + String (patchNumber);

    if (prerelease.isNotEmpty())
        text << "-" << prerelease;

    return text;
}

int CliVersion::compare (const CliVersion& other) const
{
    if (majorNumber != other.majorNumber)
        return majorNumber - other.majorNumber;

    if (minorNumber != other.minorNumber)
        return minorNumber - other.minorNumber;

    if (patchNumber != other.patchNumber)
        return patchNumber - other.patchNumber;

    return comparePrereleases (prerelease, other.prerelease);
}

//==============================================================================

std::optional<CliVersionRange> CliVersionRange::parse (const String& text)
{
    CliVersionRange range;

    const auto parts = StringArray::fromTokens (text, ",", {});
    if (parts.isEmpty())
        return std::nullopt;

    for (const auto& untrimmed : parts)
    {
        const auto part = untrimmed.trim();

        if (part == "*")
            continue;

        String comparison;
        for (const auto* candidate : { ">=", "<=", ">", "<", "=", "^", "~" })
        {
            if (part.startsWith (candidate))
            {
                comparison = candidate;
                break;
            }
        }

        const auto partial = parsePartialVersion (part.substring (comparison.length()).trim());
        if (! partial.has_value() || partial->numNumbers == 0)
            return std::nullopt;

        const auto isFull = partial->numNumbers == 3;
        const auto lowest = partial->getLowest();
        const auto afterLast = partial->getNextAfter (partial->numNumbers - 1);

        const auto addLower = [&range] (const CliVersion& version, bool isInclusive)
        {
            range.bounds.push_back ({ version, false, isInclusive });
        };

        const auto addUpper = [&range] (const CliVersion& version, bool isInclusive)
        {
            range.bounds.push_back ({ version, true, isInclusive });
        };

        if (partial->hasWildcard)
        {
            // "1.*" is the versions starting with 1: a comparison makes no sense with it
            if (comparison.isNotEmpty() && comparison != "=")
                return std::nullopt;

            addLower (lowest, true);
            addUpper (afterLast, false);
        }
        else if (comparison.isEmpty() || comparison == "^")
        {
            // Up to the next change of the first number that is not zero
            auto index = 0;

            if (partial->numbers[0] == 0 && partial->numNumbers > 1)
                index = partial->numbers[1] == 0 && partial->numNumbers > 2 ? 2 : 1;

            addLower (lowest, true);
            addUpper (partial->getNextAfter (index), false);
        }
        else if (comparison == "~")
        {
            addLower (lowest, true);
            addUpper (partial->getNextAfter (partial->numNumbers == 1 ? 0 : 1), false);
        }
        else if (comparison == "=")
        {
            addLower (lowest, true);
            addUpper (isFull ? lowest : afterLast, isFull);
        }
        else if (comparison == ">=")
        {
            addLower (lowest, true);
        }
        else if (comparison == ">")
        {
            addLower (isFull ? lowest : afterLast, ! isFull);
        }
        else if (comparison == "<")
        {
            addUpper (lowest, false);
        }
        else
        {
            addUpper (isFull ? lowest : afterLast, isFull);
        }
    }

    return range;
}

bool CliVersionRange::matches (const CliVersion& version) const
{
    auto namesItsPrerelease = version.prerelease.isEmpty();

    for (const auto& bound : bounds)
    {
        const auto order = version.compare (bound.version);

        if (order == 0 ? ! bound.isInclusive : (order > 0) == bound.isUpper)
            return false;

        if (bound.version.prerelease.isNotEmpty()
            && bound.version.majorNumber == version.majorNumber
            && bound.version.minorNumber == version.minorNumber
            && bound.version.patchNumber == version.patchNumber)
        {
            namesItsPrerelease = true;
        }
    }

    return namesItsPrerelease;
}
