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

#include <gtest/gtest.h>

#include <iterator>

using namespace yup;

class CliVersionTests : public ::testing::Test
{
protected:
    static bool matches (const char* range, const char* version)
    {
        const auto parsedRange = CliVersionRange::parse (range);
        const auto parsedVersion = CliVersion::parse (version);

        EXPECT_TRUE (parsedRange.has_value()) << range;
        EXPECT_TRUE (parsedVersion.has_value()) << version;

        return parsedRange.has_value() && parsedVersion.has_value() && parsedRange->matches (*parsedVersion);
    }
};

TEST_F (CliVersionTests, ParsesFullVersions)
{
    const auto version = CliVersion::parse ("1.20.3");
    ASSERT_TRUE (version.has_value());
    EXPECT_EQ (version->majorNumber, 1);
    EXPECT_EQ (version->minorNumber, 20);
    EXPECT_EQ (version->patchNumber, 3);
    EXPECT_TRUE (version->prerelease.isEmpty());
    EXPECT_EQ (version->toString(), String ("1.20.3"));

    const auto prerelease = CliVersion::parse ("0.4.0-beta.1");
    ASSERT_TRUE (prerelease.has_value());
    EXPECT_EQ (prerelease->prerelease, String ("beta.1"));
    EXPECT_EQ (prerelease->toString(), String ("0.4.0-beta.1"));
}

TEST_F (CliVersionTests, RefusesWhatIsNotAFullVersion)
{
    for (const auto* text : { "", "1", "1.2", "1.2.3.4", "01.2.3", "1.2.x", "1.2.*", "v1.2.3", "1.2.3-", "1.2.3-a..b", "1.2.3+build", "1.-2.3" })
        EXPECT_FALSE (CliVersion::parse (text).has_value()) << text;
}

TEST_F (CliVersionTests, OrdersBySemanticVersioningPrecedence)
{
    const char* ordered[] = { "1.0.0-alpha", "1.0.0-alpha.1", "1.0.0-alpha.beta", "1.0.0-beta", "1.0.0-beta.2", "1.0.0-beta.11", "1.0.0-rc.1", "1.0.0", "1.0.1", "1.1.0", "2.0.0", "10.0.0" };

    for (size_t i = 1; i < std::size (ordered); ++i)
    {
        const auto lower = CliVersion::parse (ordered[i - 1]);
        const auto higher = CliVersion::parse (ordered[i]);
        ASSERT_TRUE (lower.has_value() && higher.has_value()) << ordered[i];

        EXPECT_LT (lower->compare (*higher), 0) << ordered[i - 1] << " < " << ordered[i];
        EXPECT_GT (higher->compare (*lower), 0) << ordered[i] << " > " << ordered[i - 1];
        EXPECT_TRUE (*lower < *higher);
        EXPECT_TRUE (*higher == *higher);
    }
}

TEST_F (CliVersionTests, CaretRangesStopAtTheFirstNumberThatIsNotZero)
{
    EXPECT_TRUE (matches ("^1.2.3", "1.2.3"));
    EXPECT_TRUE (matches ("^1.2.3", "1.9.0"));
    EXPECT_FALSE (matches ("^1.2.3", "1.2.2"));
    EXPECT_FALSE (matches ("^1.2.3", "2.0.0"));

    EXPECT_TRUE (matches ("^0.4", "0.4.0"));
    EXPECT_TRUE (matches ("^0.4", "0.4.9"));
    EXPECT_FALSE (matches ("^0.4", "0.3.9"));
    EXPECT_FALSE (matches ("^0.4", "0.5.0"));

    EXPECT_TRUE (matches ("^0.0.3", "0.0.3"));
    EXPECT_FALSE (matches ("^0.0.3", "0.0.4"));

    EXPECT_TRUE (matches ("^0", "0.9.9"));
    EXPECT_FALSE (matches ("^0", "1.0.0"));

    EXPECT_TRUE (matches ("^0.0", "0.0.9"));
    EXPECT_FALSE (matches ("^0.0", "0.1.0"));
}

TEST_F (CliVersionTests, AVersionWithoutAnOperatorIsACaretRange)
{
    EXPECT_TRUE (matches ("1.2.3", "1.5.0"));
    EXPECT_FALSE (matches ("1.2.3", "2.0.0"));
    EXPECT_TRUE (matches ("0.4", "0.4.2"));
    EXPECT_FALSE (matches ("0.4", "0.5.0"));
}

TEST_F (CliVersionTests, TildeRangesKeepTheMinorNumber)
{
    EXPECT_TRUE (matches ("~1.2.3", "1.2.9"));
    EXPECT_FALSE (matches ("~1.2.3", "1.2.2"));
    EXPECT_FALSE (matches ("~1.2.3", "1.3.0"));
    EXPECT_TRUE (matches ("~1.2", "1.2.0"));
    EXPECT_FALSE (matches ("~1.2", "1.3.0"));
    EXPECT_TRUE (matches ("~1", "1.9.0"));
    EXPECT_FALSE (matches ("~1", "2.0.0"));
}

TEST_F (CliVersionTests, ComparisonsTakeFullAndPartialVersions)
{
    EXPECT_TRUE (matches ("=1.2.3", "1.2.3"));
    EXPECT_FALSE (matches ("=1.2.3", "1.2.4"));
    EXPECT_TRUE (matches ("=1.2", "1.2.7"));
    EXPECT_FALSE (matches ("=1.2", "1.3.0"));

    EXPECT_TRUE (matches (">1.2.3", "1.2.4"));
    EXPECT_FALSE (matches (">1.2.3", "1.2.3"));
    EXPECT_TRUE (matches (">1.2", "1.3.0"));
    EXPECT_FALSE (matches (">1.2", "1.2.9"));

    EXPECT_TRUE (matches (">=1.2", "1.2.0"));
    EXPECT_FALSE (matches (">=1.2", "1.1.9"));

    EXPECT_TRUE (matches ("<1.2", "1.1.9"));
    EXPECT_FALSE (matches ("<1.2", "1.2.0"));

    EXPECT_TRUE (matches ("<=1.2.3", "1.2.3"));
    EXPECT_FALSE (matches ("<=1.2.3", "1.2.4"));
    EXPECT_TRUE (matches ("<=1.2", "1.2.9"));
    EXPECT_FALSE (matches ("<=1.2", "1.3.0"));
}

TEST_F (CliVersionTests, CommasJoinComparisonsThatMustAllHold)
{
    EXPECT_TRUE (matches (">=1.2, <1.8", "1.2.0"));
    EXPECT_TRUE (matches (">=1.2, <1.8", "1.7.9"));
    EXPECT_FALSE (matches (">=1.2, <1.8", "1.1.9"));
    EXPECT_FALSE (matches (">=1.2, <1.8", "1.8.0"));

    EXPECT_TRUE (matches (">=2.0, <4", "2.0.1"));
    EXPECT_TRUE (matches (">=2.0,<4", "3.9.0"));
    EXPECT_FALSE (matches (">=2.0, <4", "4.0.0"));
}

TEST_F (CliVersionTests, WildcardsStandForTheNumbersNotWritten)
{
    EXPECT_TRUE (matches ("*", "0.0.1"));
    EXPECT_TRUE (matches ("*", "9.9.9"));

    EXPECT_TRUE (matches ("1.*", "1.0.0"));
    EXPECT_TRUE (matches ("1.*", "1.9.9"));
    EXPECT_FALSE (matches ("1.*", "2.0.0"));

    EXPECT_TRUE (matches ("1.2.*", "1.2.5"));
    EXPECT_FALSE (matches ("1.2.*", "1.3.0"));
}

TEST_F (CliVersionTests, APrereleaseOnlyMatchesARangeThatNamesOne)
{
    EXPECT_FALSE (matches ("^1.2.3", "1.3.0-beta"));
    EXPECT_FALSE (matches ("^1.2.3", "2.0.0-alpha"));
    EXPECT_FALSE (matches ("*", "1.0.0-rc.1"));

    EXPECT_TRUE (matches (">=1.3.0-beta", "1.3.0-beta.2"));
    EXPECT_TRUE (matches (">=1.3.0-beta", "1.3.0"));
    EXPECT_TRUE (matches (">=1.3.0-beta", "1.4.0"));
    EXPECT_FALSE (matches (">=1.3.0-beta", "1.3.0-alpha"));
    EXPECT_FALSE (matches (">=1.3.0-beta", "1.4.0-alpha"));
}

TEST_F (CliVersionTests, RefusesWhatIsNotARange)
{
    for (const auto* text : { "", " ", "abc", "^", ">=", "1.2.3.4", "1.*.3", ">1.*", "^1.2.3-", "1.2 || 2.0", "latest" })
        EXPECT_FALSE (CliVersionRange::parse (text).has_value()) << text;
}
