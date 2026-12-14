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

#pragma once

#include <yup_core/yup_core.h>

#include <optional>
#include <vector>

//==============================================================================
/** The version a new project or a new module starts with. It is not the version of the tool, which is YUP_CLI_VERSION. */
inline constexpr const char* cliInitialVersion = "0.1.0";

/** The oldest version of the tool that reads the index of a registry as it is written now: it only moves with the format. */
inline constexpr const char* cliIndexMinimumVersion = "0.1.0";

//==============================================================================
/** A semantic version: MAJOR.MINOR.PATCH with an optional pre-release. */
struct CliVersion
{
    /** Parses a full version such as "1.2.3" or "1.2.3-beta.1", or returns nullopt. */
    static std::optional<CliVersion> parse (const yup::String& text);

    /** Converts the version to a string such as "1.2.3" or "1.2.3-beta.1". */
    yup::String toString() const;

    /** Orders two versions by the precedence of semantic versioning: negative, zero or positive. */
    int compare (const CliVersion& other) const;

    /** Equality comparison operator. */
    bool operator== (const CliVersion& other) const { return compare (other) == 0; }
    /** Less-than comparison operator. */
    bool operator< (const CliVersion& other) const { return compare (other) < 0; }

    /** Major version number. */
    int majorNumber = 0;
    /** Minor version number. */
    int minorNumber = 0;
    /** Patch version number. */
    int patchNumber = 0;
    /** Pre-release identifier, if any. */
    yup::String prerelease;
};

//==============================================================================
/** A set of versions, written as cargo does: "^1.2", "~1.2.3", "=1.2.3", ">=1.2, <1.8", "1.*" or "*".

    docs/design/manifest-and-lock.md tells what each form matches.
*/
class CliVersionRange
{
public:
    /** Parses a range, or returns nullopt. */
    static std::optional<CliVersionRange> parse (const yup::String& text);

    /** Whether a version is in the range.

        A pre-release is only in a range that names a pre-release of the same MAJOR.MINOR.PATCH.
    */
    bool matches (const CliVersion& version) const;

private:
    struct Bound
    {
        CliVersion version;
        bool isUpper = false;
        bool isInclusive = false;
    };

    std::vector<Bound> bounds;
};
