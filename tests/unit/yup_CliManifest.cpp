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

#include "yup_CliManifest.h"

#include <gtest/gtest.h>

using namespace yup;

class CliManifestTests : public ::testing::Test
{
protected:
    static String loadExample (const char* path)
    {
        const auto file = File (YUP_CLI_TEST_ROOT).getChildFile ("examples").getChildFile (path);
        EXPECT_TRUE (file.existsAsFile()) << path;
        return file.loadFileAsString();
    }

    /** The problems of a manifest, one per line, or an empty string when it is valid. */
    static String problemsOf (const String& yaml)
    {
        const auto parsed = CliManifest::parse (yaml);
        return parsed.failed() ? parsed.getErrorMessage() : String();
    }

    static constexpr const char* projectYaml = "manifest: 1\n"
                                               "project:\n"
                                               "  name: Demo\n"
                                               "  version: 1.0.0\n"
                                               "yup:\n"
                                               "  version: ^2.0\n";

    static constexpr const char* moduleYaml = "manifest: 1\n"
                                              "module:\n"
                                              "  summary: A demo\n"
                                              "  categories: [dsp]\n"
                                              "  platforms: [mac, linux]\n"
                                              "yup:\n"
                                              "  version: \">=2.0\"\n";
};

TEST_F (CliManifestTests, ReadsTheExampleOfAProject)
{
    const auto parsed = CliManifest::parse (loadExample ("project/yup.yaml"));
    ASSERT_TRUE (parsed.wasOk()) << parsed.getErrorMessage();

    const auto& manifest = parsed.getReference();
    EXPECT_FALSE (manifest.isModule());
    EXPECT_EQ (manifest.project["name"].toString(), String ("Retrace"));
    EXPECT_EQ (manifest.plugin["code"].toString(), String ("Rtrc"));
    EXPECT_EQ (manifest.plugin["formats"].size(), 5);
    EXPECT_TRUE (manifest.custom.isObject());

    EXPECT_EQ (manifest.framework.kind, CliFramework::Kind::version);
    EXPECT_EQ (manifest.framework.range, String ("^2.0"));

    ASSERT_EQ (manifest.dependencies.size(), (size_t) 5);

    EXPECT_EQ (manifest.dependencies[0].name, String ("yup_gui"));
    EXPECT_EQ (manifest.dependencies[0].kind, CliDependency::Kind::automatic);

    EXPECT_EQ (manifest.dependencies[2].name, String ("acme_knobs"));
    EXPECT_EQ (manifest.dependencies[2].kind, CliDependency::Kind::registry);
    EXPECT_EQ (manifest.dependencies[2].range, String ("^0.4"));

    EXPECT_EQ (manifest.dependencies[3].kind, CliDependency::Kind::git);
    EXPECT_EQ (manifest.dependencies[3].git, String ("https://github.com/acme/meters.git"));
    EXPECT_EQ (manifest.dependencies[3].tag, String ("v1.1.0"));
    EXPECT_EQ (manifest.dependencies[3].subdir, String ("acme_meters"));

    EXPECT_EQ (manifest.dependencies[4].kind, CliDependency::Kind::path);
    EXPECT_EQ (manifest.dependencies[4].path, String ("../my_widgets"));

    ASSERT_EQ (manifest.groups.size(), (size_t) 1);
    EXPECT_EQ (manifest.groups[0].name, String ("test"));
    ASSERT_EQ (manifest.groups[0].dependencies.size(), (size_t) 1);
    EXPECT_EQ (manifest.groups[0].dependencies[0].range, String ("^1.0"));
}

TEST_F (CliManifestTests, ReadsTheExamplesOfModules)
{
    const auto plain = CliManifest::parse (loadExample ("module/yup.yaml"));
    ASSERT_TRUE (plain.wasOk()) << plain.getErrorMessage();
    EXPECT_TRUE (plain.getReference().isModule());
    EXPECT_EQ (plain.getReference().framework.range, String (">=2.0, <4"));
    EXPECT_EQ (plain.getReference().dependencies.size(), (size_t) 2);

    const auto withCmake = CliManifest::parse (loadExample ("module-cmake/yup.yaml"));
    ASSERT_TRUE (withCmake.wasOk()) << withCmake.getErrorMessage();
    EXPECT_EQ (withCmake.getReference().moduleInfo["cmake"].toString(), String ("cmake/acme_faust.cmake"));
}

TEST_F (CliManifestTests, AcceptsTheSmallestManifests)
{
    EXPECT_EQ (problemsOf (projectYaml), String());
    EXPECT_EQ (problemsOf (moduleYaml), String());
    EXPECT_EQ (problemsOf (String (projectYaml) + "dependencies:\n"), String()) << "an empty mapping";
}

TEST_F (CliManifestTests, ACommentCanHoldAColonAndASpace)
{
    const auto manifest = CliManifest::parse ("manifest: 1\nproject:\n  name: Demo # the name: no spaces\n  version: 1.0.0\nyup:\n  version: \"^2.0\" # which: any 2.x\n");

    ASSERT_TRUE (manifest.wasOk()) << manifest.getErrorMessage();
    EXPECT_EQ (manifest.getReference().project["name"].toString(), String ("Demo"));
    EXPECT_EQ (manifest.getReference().framework.range, String ("^2.0"));
}

TEST_F (CliManifestTests, NeedsEitherAProjectOrAModule)
{
    EXPECT_TRUE (problemsOf ("manifest: 1\nyup:\n  version: ^2.0\n").contains ("either project or module"));
    EXPECT_TRUE (problemsOf (String (projectYaml) + "module:\n  summary: x\n  categories: [dsp]\n  platforms: [mac]\n").contains ("either project or module"));
    EXPECT_TRUE (problemsOf ("- a\n- b\n").contains ("must be a mapping"));
    EXPECT_TRUE (problemsOf (String (projectYaml).replace ("manifest: 1", "manifest: 2")).contains ("manifest must be 1"));
}

TEST_F (CliManifestTests, RefusesKeysItDoesNotKnow)
{
    EXPECT_TRUE (problemsOf (String (projectYaml) + "dependancies:\n  yup_gui:\n").contains ("dependancies is not a known key"));
    EXPECT_TRUE (problemsOf (String (projectYaml).replace ("  name: Demo\n", "  name: Demo\n  licence: MIT\n")).contains ("project.licence is not a known key"));
}

TEST_F (CliManifestTests, ChecksTheProject)
{
    EXPECT_TRUE (problemsOf (String (projectYaml).replace ("  name: Demo\n", "")).contains ("project.name is missing"));
    EXPECT_TRUE (problemsOf (String (projectYaml).replace ("name: Demo", "name: My Demo")).contains ("project.name"));
    EXPECT_TRUE (problemsOf (String (projectYaml).replace ("version: 1.0.0", "version: 1.0")).contains ("project.version"));
    EXPECT_TRUE (problemsOf (String (projectYaml).replace ("version: 1.0.0", "version: \"1.0\"")).contains ("is not a MAJOR.MINOR.PATCH version"));
}

TEST_F (CliManifestTests, ChecksTheSectionsOfAProject)
{
    EXPECT_EQ (problemsOf (String (projectYaml) + "plugin:\n  code: Rtrc\n  isSynth: true\n  voices: 8\n  formats: [clap, vst3]\n"), String());
    EXPECT_TRUE (problemsOf (String (projectYaml) + "plugin:\n  nested:\n    code: Rtrc\n").contains ("plugin.nested must be"));
    EXPECT_TRUE (problemsOf (String (projectYaml) + "custom:\n  Product_Name: x\n").contains ("must be a camelCase key"));
    EXPECT_TRUE (problemsOf (String (moduleYaml) + "plugin:\n  code: Rtrc\n").contains ("plugin belongs to a project"));
}

TEST_F (CliManifestTests, ChecksTheFramework)
{
    EXPECT_TRUE (problemsOf ("manifest: 1\nproject:\n  name: Demo\n  version: 1.0.0\n").contains ("yup is missing"));
    EXPECT_TRUE (problemsOf (String (projectYaml).replace ("version: ^2.0", "version: 2.0")).contains ("yup.version is a number"));
    EXPECT_TRUE (problemsOf (String (projectYaml).replace ("version: ^2.0", "version: newest")).contains ("is not a version range"));
    EXPECT_TRUE (problemsOf (String (projectYaml) + "  path: ../yup\n").contains ("exactly one of version, git and path"));
    EXPECT_EQ (problemsOf (String (projectYaml).replace ("version: ^2.0", "path: ../yup")), String());
    EXPECT_EQ (problemsOf (String (projectYaml).replace ("version: ^2.0", "git: https://github.com/kunitoki/yup.git\n  branch: main")), String());
    EXPECT_TRUE (problemsOf (String (moduleYaml).replace ("version: \">=2.0\"", "path: ../yup")).contains ("must be a version range in the manifest of a module"));
}

TEST_F (CliManifestTests, ChecksDependencies)
{
    const auto withDependency = [] (const char* dependency)
    {
        return problemsOf (String (projectYaml) + "dependencies:\n  " + dependency + "\n");
    };

    EXPECT_EQ (withDependency ("acme_knobs: \"0.4\""), String());
    EXPECT_EQ (withDependency ("acme_knobs: { version: ^0.4, registry: company }"), String());
    EXPECT_TRUE (withDependency ("acme_knobs: 0.4").contains ("dependencies.acme_knobs is a number"));
    EXPECT_TRUE (withDependency ("acme_knobs: newest").contains ("is not a version range"));
    EXPECT_TRUE (withDependency ("acme-knobs: ^0.4").contains ("is not the name of a module"));
    EXPECT_TRUE (withDependency ("acme_knobs: { git: https://example.com/x.git, rev: abc1234, tag: v1 }").contains ("only one of rev, tag and branch"));
    EXPECT_TRUE (withDependency ("acme_knobs: { git: https://example.com/x.git, commit: abc1234 }").contains ("commit is not a known key"));
    EXPECT_TRUE (withDependency ("acme_knobs: { registry: company }").contains ("needs one of version, git and path"));
}

TEST_F (CliManifestTests, ChecksTheModule)
{
    EXPECT_TRUE (problemsOf (String (moduleYaml).replace ("  summary: A demo\n", "")).contains ("module.summary is missing"));
    EXPECT_TRUE (problemsOf (String (moduleYaml).replace ("[dsp]", "[dsp, cooking]")).contains ("'cooking' is not one of"));
    EXPECT_TRUE (problemsOf (String (moduleYaml).replace ("[dsp]", "[dsp, dsp]")).contains ("has 'dsp' twice"));
    EXPECT_TRUE (problemsOf (String (moduleYaml).replace ("[mac, linux]", "[mac, beos]")).contains ("'beos' is not one of"));
    EXPECT_TRUE (problemsOf (String (moduleYaml).replace ("platforms: [mac, linux]", "platforms: mac")).contains ("module.platforms must be a list of strings"));
}

TEST_F (CliManifestTests, ChecksTheCmakeFileOfAModule)
{
    const auto withModuleKeys = [] (const char* keys)
    {
        return problemsOf (String (moduleYaml).replace ("  platforms: [mac, linux]\n", String ("  platforms: [mac, linux]\n") + keys));
    };

    EXPECT_EQ (withModuleKeys ("  cmake: cmake/acme_demo.cmake\n  example: example\n"), String());
    EXPECT_TRUE (withModuleKeys ("  cmake: cmake/acme_demo.cmake\n").contains ("module.example is missing"));
    EXPECT_TRUE (withModuleKeys ("  cmake: ../acme_demo.cmake\n  example: example\n").contains ("module.cmake must be"));
    EXPECT_TRUE (withModuleKeys ("  cmake: cmake/acme_demo.txt\n  example: example\n").contains ("module.cmake must be"));
}

TEST_F (CliManifestTests, TellsEveryProblemAtOnce)
{
    const auto problems = StringArray::fromLines (problemsOf ("manifest: 1\n"
                                                                  "project:\n"
                                                              "  version: 1\n"
                                                              "yup:\n"
                                                              "  version: newest\n"
                                                              "dependencies:\n"
                                                              "  acme_knobs: 0.4\n"));

    EXPECT_EQ (problems.size(), 4) << problems.joinIntoString (" | ");
}
