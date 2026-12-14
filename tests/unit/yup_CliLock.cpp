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

#include "yup_CliLock.h"

#include <gtest/gtest.h>

using namespace yup;

class CliLockTests : public ::testing::Test
{
protected:
    static String loadExample()
    {
        const auto file = File (YUP_CLI_TEST_ROOT).getChildFile ("examples/project/yup.lock");
        EXPECT_TRUE (file.existsAsFile());
        return file.loadFileAsString();
    }

    static CliLockPackage makePathPackage (const char* name)
    {
        CliLockPackage package;
        package.name = name;
        package.vendor = "acme";
        package.version = "1.0.0";
        package.source = "path";
        package.path = String ("../") + name;
        return package;
    }

    static CliLock makeLock()
    {
        CliLock lock;
        lock.generator = "yup 0.1.0";
        lock.manifestHash = "sha256-fb6c22cc6e58f10e93af1f5ca29b1b8d17ce051cf6c3e17a068427d805676a7c";
        lock.framework.source = "path";
        lock.framework.version = "3.0.0";
        lock.framework.path = "../yup";
        return lock;
    }
};

TEST_F (CliLockTests, ReadsTheExample)
{
    const auto parsed = CliLock::parse (loadExample());
    ASSERT_TRUE (parsed.wasOk()) << parsed.getErrorMessage();

    const auto& lock = parsed.getReference();
    EXPECT_EQ (lock.generator, String ("yup 0.1.0"));
    EXPECT_TRUE (lock.manifestHash.startsWith ("sha256-"));
    EXPECT_EQ (lock.project["name"].toString(), String ("Retrace"));
    EXPECT_EQ (lock.plugin["formats"].size(), 5);

    EXPECT_EQ (lock.framework.source, String ("git"));
    EXPECT_EQ (lock.framework.version, String ("2.0.1"));
    EXPECT_EQ (lock.framework.commit, String ("fe799f81288d893f6288d58f4014be97f149fcfa"));

    EXPECT_EQ (lock.dependencies, StringArray ({ "yup_gui", "yup_audio_processors", "acme_knobs", "acme_meters", "my_widgets" }));

    ASSERT_EQ (lock.groups.size(), (size_t) 1);
    EXPECT_EQ (lock.groups[0].name, String ("test"));
    EXPECT_EQ (lock.groups[0].dependencies, StringArray ({ "acme_testing" }));

    ASSERT_EQ (lock.packages.size(), (size_t) 5);

    EXPECT_EQ (lock.packages[0].name, String ("acme_core"));
    EXPECT_EQ (lock.packages[0].source, String ("registry"));
    EXPECT_EQ (lock.packages[0].subdir, String ("hosted/acme_core"));
    EXPECT_EQ (lock.packages[0].cmake, String ("cmake/acme_core.cmake"));

    EXPECT_EQ (lock.packages[1].dependencies, StringArray ({ "acme_core", "yup_gui" }));

    EXPECT_EQ (lock.packages[4].name, String ("my_widgets"));
    EXPECT_EQ (lock.packages[4].source, String ("path"));
    EXPECT_EQ (lock.packages[4].path, String ("../my_widgets"));
    EXPECT_TRUE (lock.packages[4].commit.isEmpty());
}

TEST_F (CliLockTests, WritesWhatItReads)
{
    const auto parsed = CliLock::parse (loadExample());
    ASSERT_TRUE (parsed.wasOk()) << parsed.getErrorMessage();

    const auto text = parsed.getReference().toString();
    EXPECT_EQ (text, loadExample()) << "the example is written as the tool writes a lock";
    EXPECT_TRUE (text.endsWith ("}\n"));
    EXPECT_FALSE (text.containsChar ('\r'));
    EXPECT_TRUE (text.startsWith ("{\n  \"lockVersion\": 1,\n  \"generator\": \"yup 0.1.0\",\n")) << text.substring (0, 80);

    const auto written = CliLock::parse (text);
    ASSERT_TRUE (written.wasOk()) << written.getErrorMessage();
    EXPECT_EQ (written.getReference().toString(), text);
    EXPECT_EQ (written.getReference().packages.size(), parsed.getReference().packages.size());
    EXPECT_EQ (written.getReference().plugin["formats"].size(), 5);
}

TEST_F (CliLockTests, SortsPackagesAndTheirDependenciesByName)
{
    auto lock = makeLock();
    lock.dependencies = { "acme_zeta", "acme_alpha" };
    lock.packages.push_back (makePathPackage ("acme_zeta"));
    lock.packages.push_back (makePathPackage ("acme_alpha"));
    lock.packages[0].dependencies = { "yup_gui", "acme_alpha" };

    const auto written = CliLock::parse (lock.toString());
    ASSERT_TRUE (written.wasOk()) << written.getErrorMessage();

    const auto& sorted = written.getReference();
    EXPECT_EQ (sorted.dependencies, StringArray ({ "acme_zeta", "acme_alpha" })) << "the direct dependencies keep the order of the manifest";
    ASSERT_EQ (sorted.packages.size(), (size_t) 2);
    EXPECT_EQ (sorted.packages[0].name, String ("acme_alpha"));
    EXPECT_EQ (sorted.packages[1].name, String ("acme_zeta"));
    EXPECT_EQ (sorted.packages[1].dependencies, StringArray ({ "acme_alpha", "yup_gui" }));
}

TEST_F (CliLockTests, LeavesOutTheSectionsAProjectDoesNotHave)
{
    const auto text = makeLock().toString();

    EXPECT_FALSE (text.contains ("\"project\""));
    EXPECT_FALSE (text.contains ("\"plugin\""));
    EXPECT_TRUE (text.contains ("\"groups\""));
    EXPECT_TRUE (text.contains ("\"packages\""));
    EXPECT_TRUE (CliLock::parse (text).wasOk());
}

TEST_F (CliLockTests, TellsWhatIsWrong)
{
    EXPECT_TRUE (CliLock::parse ("not json").failed());
    EXPECT_TRUE (CliLock::parse ("[]").failed());

    const auto newer = CliLock::parse (makeLock().toString().replace ("\"lockVersion\": 1", "\"lockVersion\": 2"));
    ASSERT_TRUE (newer.failed());
    EXPECT_TRUE (newer.getErrorMessage().contains ("lockVersion must be 1")) << newer.getErrorMessage();

    auto lock = makeLock();
    lock.packages.push_back (makePathPackage ("acme_alpha"));
    lock.packages[0].source = "registry";

    const auto incomplete = CliLock::parse (lock.toString());
    ASSERT_TRUE (incomplete.failed());
    EXPECT_TRUE (incomplete.getErrorMessage().contains ("packages.acme_alpha.treeHash is missing")) << incomplete.getErrorMessage();
    EXPECT_TRUE (incomplete.getErrorMessage().contains ("packages.acme_alpha.commit is missing")) << incomplete.getErrorMessage();
}
