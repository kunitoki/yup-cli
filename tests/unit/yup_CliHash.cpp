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

#include "yup_CliHash.h"

#include <gtest/gtest.h>

#include <string_view>

using namespace yup;

class CliHashTests : public ::testing::Test
{
protected:
    void SetUp() override
    {
        folder = File::getSpecialLocation (File::tempDirectory).getChildFile ("yup_cli_hash_" + Uuid().toString());
        ASSERT_TRUE (folder.createDirectory().wasOk());
    }

    void TearDown() override
    {
        folder.deleteRecursively();
    }

    void write (const char* path, std::string_view text) const
    {
        const auto file = folder.getChildFile (path);
        ASSERT_TRUE (file.getParentDirectory().createDirectory().wasOk());

        // Replacing a file with no data deletes it
        if (text.empty())
            ASSERT_TRUE (file.create().wasOk());
        else
            ASSERT_TRUE (file.replaceWithData (text.data(), text.size()));
    }

    /** The module of the example of docs/design/manifest-and-lock.md. */
    void writeSpecificationExample() const
    {
        write ("acme_gain.h", "#pragma once\n");
        write ("LICENSE", "ISC\n");
        write ("dsp/acme_Gain.h", "struct Gain {};\n");
    }

    static String manifestHashOf (std::string_view text)
    {
        return getCliManifestHash (MemoryBlock (text.data(), text.size()));
    }

    static constexpr const char* specificationHash = "sha256-16239d28de553b1f03f1cf8aa46ee3b96e253f6bb3e521999f523ef9edd75e8b";

    File folder;
};

TEST_F (CliHashTests, HashesTheManifestOfTheSpecification)
{
    EXPECT_EQ (manifestHashOf ("manifest: 1\n"), String ("sha256-fb6c22cc6e58f10e93af1f5ca29b1b8d17ce051cf6c3e17a068427d805676a7c"));
}

TEST_F (CliHashTests, HashesAManifestTheSameWhateverItsLineEndings)
{
    EXPECT_EQ (manifestHashOf ("manifest: 1\r\nyup:\r\n  version: ^2.0\r\n"), manifestHashOf ("manifest: 1\nyup:\n  version: ^2.0\n"));
    EXPECT_NE (manifestHashOf ("manifest: 1\n"), manifestHashOf ("manifest: 1\n\n"));
    EXPECT_NE (manifestHashOf ("a\rb"), manifestHashOf ("ab"));
}

TEST_F (CliHashTests, HashesTheModuleOfTheSpecification)
{
    writeSpecificationExample();

    const auto hash = getCliTreeHash (folder);
    ASSERT_TRUE (hash.wasOk()) << hash.getErrorMessage();
    EXPECT_EQ (hash.getReference(), String (specificationHash));
}

TEST_F (CliHashTests, ListsFilesByTheBytesOfTheirPaths)
{
    writeSpecificationExample();
    write ("Z.h", "");

    const auto files = listCliTreeFiles (folder);
    ASSERT_TRUE (files.wasOk()) << files.getErrorMessage();

    std::vector<std::string> paths;
    for (const auto& file : files.getReference())
        paths.push_back (file.path);

    EXPECT_EQ (paths, (std::vector<std::string> { "LICENSE", "Z.h", "acme_gain.h", "dsp/acme_Gain.h" }));
}

TEST_F (CliHashTests, SkipsWhatGitAndTheDesktopLeaveBehind)
{
    writeSpecificationExample();
    write (".DS_Store", "finder");
    write ("dsp/Thumbs.db", "explorer");
    write ("desktop.ini", "explorer");
    write (".git/HEAD", "ref: refs/heads/main\n");
    write (".git/objects/pack/pack.idx", "objects");

    const auto hash = getCliTreeHash (folder);
    ASSERT_TRUE (hash.wasOk()) << hash.getErrorMessage();
    EXPECT_EQ (hash.getReference(), String (specificationHash));
}

TEST_F (CliHashTests, ChangesWithTheContentAndTheNameOfAFile)
{
    writeSpecificationExample();
    write ("LICENSE", "MIT\n");

    const auto changed = getCliTreeHash (folder);
    ASSERT_TRUE (changed.wasOk()) << changed.getErrorMessage();
    EXPECT_NE (changed.getReference(), String (specificationHash));

    write ("LICENSE", "ISC\n");
    write (".gitignore", "build/\n");

    const auto added = getCliTreeHash (folder);
    ASSERT_TRUE (added.wasOk()) << added.getErrorMessage();
    EXPECT_NE (added.getReference(), String (specificationHash));
}

TEST_F (CliHashTests, FailsForANameCMakeCannotList)
{
    writeSpecificationExample();
    EXPECT_TRUE (getCliTreeHash (folder).wasOk());

    for (const auto* path : { "notes;draft.txt", "icon[32].png", "dsp/table].bin", "assets[old/logo.png" })
    {
        write (path, "data");

        const auto hash = getCliTreeHash (folder);
        EXPECT_TRUE (hash.failed()) << path;
        EXPECT_TRUE (hash.getErrorMessage().contains ("CMake can't list")) << hash.getErrorMessage();

        folder.getChildFile (path).deleteFile();
        folder.getChildFile ("assets[old").deleteRecursively();
        EXPECT_TRUE (getCliTreeHash (folder).wasOk()) << path;
    }
}

TEST_F (CliHashTests, FailsForWhatIsNotAFolder)
{
    EXPECT_TRUE (getCliTreeHash (folder.getChildFile ("missing")).failed());

    write ("file.txt", "text");
    EXPECT_TRUE (getCliTreeHash (folder.getChildFile ("file.txt")).failed());
}
