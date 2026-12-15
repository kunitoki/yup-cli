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

#include "yup_CliGit.h"

#include <gtest/gtest.h>

using namespace yup;

class CliGitTests : public ::testing::Test
{
protected:
    void SetUp() override
    {
        folder = CliScopedFolder::makeTemporary ("yup_cli_git");
        ASSERT_TRUE (folder.createDirectory().wasOk());
    }

    void TearDown() override
    {
        deleteCliFolder (folder);
    }

    File folder;
};

TEST_F (CliGitTests, DeletesAFolderWithTheReadOnlyFilesGitWrites)
{
    const auto repository = folder.getChildFile ("checkout");
    const auto object = repository.getChildFile (".git/objects/01/23456789abcdef");

    ASSERT_TRUE (object.getParentDirectory().createDirectory().wasOk());
    ASSERT_TRUE (object.replaceWithText ("data"));
    ASSERT_TRUE (object.setReadOnly (true));

    EXPECT_TRUE (deleteCliFolder (repository));
    EXPECT_FALSE (repository.exists());

    EXPECT_TRUE (deleteCliFolder (repository)) << "a folder that is not there is gone";
}

TEST_F (CliGitTests, AScopedFolderIsDeletedUnlessItIsKept)
{
    const auto deleted = folder.getChildFile ("deleted");
    const auto kept = folder.getChildFile ("kept");
    ASSERT_TRUE (deleted.createDirectory().wasOk() && kept.createDirectory().wasOk());

    {
        const CliScopedFolder first { deleted };
        CliScopedFolder second { kept };
        second.folder = File();
    }

    EXPECT_FALSE (deleted.exists());
    EXPECT_TRUE (kept.isDirectory());
}

TEST_F (CliGitTests, TellsHowFarAProgramIsFromTheProgressItPrints)
{
    EXPECT_EQ (getCliProgressDetail ("remote: Enumerating objects: 2741, done.\rremote: Counting objects:  45% (9/20)\r"), "Counting objects: 45%");
    EXPECT_EQ (getCliProgressDetail ("Receiving objects:  45% (1234/2741), 12.30 MiB | 4.10 MiB/s\r"), "Receiving objects: 45%");
    EXPECT_EQ (getCliProgressDetail ("Receiving objects: 100% (2741/2741), 12.30 MiB | 4.10 MiB/s, done.\nResolving deltas:  10% (1/10)\r"), "Resolving deltas: 10%");
    EXPECT_EQ (getCliProgressDetail ("Updating files: 100% (5/5), done.\n"), "Updating files: 100%");
    EXPECT_EQ (getCliProgressDetail ("Receiving objects:   5% (137/2741)\r"), "Receiving objects: 5%");

    // A line that is cut is not told: the one before it is whole
    EXPECT_EQ (getCliProgressDetail ("Receiving objects:  45% (1234/2741)\rReceiving objects:  4"), "Receiving objects: 45%");
    EXPECT_EQ (getCliProgressDetail ("Receiving objects:  46% (12"), "Receiving objects: 46%");

    // What is not progress tells nothing
    EXPECT_EQ (getCliProgressDetail ("From https://git.example/acme\n * branch 0123456 -> FETCH_HEAD\n"), "");
    EXPECT_EQ (getCliProgressDetail (""), "");
}
