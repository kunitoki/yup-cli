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

#include "yup_CliModuleDeclaration.h"

#include <gtest/gtest.h>

using namespace yup;

class CliModuleDeclarationTests : public ::testing::Test
{
protected:
    static String wrap (const String& declaration)
    {
        return "/*\n  BEGIN_YUP_MODULE_DECLARATION\n\n" + declaration + "\n  END_YUP_MODULE_DECLARATION\n*/\n\n#pragma once\n";
    }

    static CliModuleDeclaration read (const String& declaration)
    {
        const auto parsed = CliModuleDeclaration::parse (wrap (declaration));
        EXPECT_TRUE (parsed.wasOk()) << (parsed.failed() ? parsed.getErrorMessage() : String());
        return parsed.wasOk() ? parsed.getReference() : CliModuleDeclaration();
    }
};

TEST_F (CliModuleDeclarationTests, ReadsKeysAndValues)
{
    const auto declaration = read ("    ID:               acme_knobs\n"
                                   "    vendor:           acme\n"
                                   "    version:          0.4.2\n"
                                   "    name:             Acme knobs\n"
                                   "    description:      Knobs: rotary, and faders\n"
                                   "    website:          https://github.com/acme/yup-knobs\n"
                                   "    license:          MIT\n"
                                   "    emptyValue:\n");

    EXPECT_EQ (declaration.get ("ID"), String ("acme_knobs"));
    EXPECT_EQ (declaration.get ("vendor"), String ("acme"));
    EXPECT_EQ (declaration.get ("version"), String ("0.4.2"));
    EXPECT_EQ (declaration.get ("description"), String ("Knobs: rotary, and faders"));
    EXPECT_EQ (declaration.get ("website"), String ("https://github.com/acme/yup-knobs"));
    EXPECT_TRUE (declaration.get ("emptyValue").isEmpty());
    EXPECT_TRUE (declaration.get ("id").isEmpty()) << "keys are case sensitive";
    EXPECT_TRUE (declaration.get ("missing").isEmpty());
}

TEST_F (CliModuleDeclarationTests, ContinuesAValueOnTheLinesWithoutAKey)
{
    const auto declaration = read ("    ID:               acme_scene\n"
                                   "    shaderBundles:    ForwardPass AREA_LIGHTS? SOFT_SHADOWS?\n"
                                   "                      ShadowPass MASKED?\n"
                                   "    license:          ISC\n");

    EXPECT_EQ (declaration.get ("shaderBundles"), String ("ForwardPass AREA_LIGHTS? SOFT_SHADOWS?, ShadowPass MASKED?"));
    EXPECT_EQ (declaration.get ("license"), String ("ISC"));
}

TEST_F (CliModuleDeclarationTests, ReadsListsSeparatedBySpacesOrCommas)
{
    const auto declaration = read ("    dependencies:     yup_core yup_events,yup_gui ,  zlib\n");

    EXPECT_EQ (declaration.getList ("dependencies"), StringArray ({ "yup_core", "yup_events", "yup_gui", "zlib" }));
    EXPECT_TRUE (declaration.getList ("missing").isEmpty());
}

TEST_F (CliModuleDeclarationTests, CollectsTheDependenciesOfEveryPlatform)
{
    const auto declaration = read ("    dependencies:     yup_core yup_events\n"
                                   "    optionalDeps:     yup_graphics\n"
                                   "    testDeps:         yup_audio_devices\n"
                                   "    linuxDeps:        acme_alsa yup_core\n"
                                   "    appleDeps:        acme_coreaudio\n"
                                   "    linuxLibs:        asound\n");

    EXPECT_EQ (declaration.getDependencies(), StringArray ({ "yup_core", "yup_events", "acme_alsa", "acme_coreaudio" }));
}

TEST_F (CliModuleDeclarationTests, TellsWhatIsWrongWithTheBlock)
{
    EXPECT_TRUE (CliModuleDeclaration::parse ("#pragma once\n").failed());
    EXPECT_TRUE (CliModuleDeclaration::parse ("/*\n BEGIN_YUP_MODULE_DECLARATION\n ID: acme_x\n*/\n").failed());
    EXPECT_TRUE (CliModuleDeclaration::parse (wrap ("    not a key\n    ID: acme_x\n")).failed());
    EXPECT_TRUE (CliModuleDeclaration::parse (wrap ("    ID: acme_x\n") + wrap ("    ID: acme_y\n")).failed());
}

TEST_F (CliModuleDeclarationTests, ReadsEveryModuleOfTheFramework)
{
    const File root (YUP_CLI_TEST_YUP_ROOT);
    int numModules = 0;

    for (const auto* group : { "modules", "thirdparty" })
    {
        for (const auto& folder : root.getChildFile (group).findChildFiles (File::findDirectories, false))
        {
            const auto name = folder.getFileName();
            const auto header = folder.getChildFile (name + ".h");

            if (! header.existsAsFile())
                continue;

            const auto parsed = CliModuleDeclaration::parse (header.loadFileAsString());
            ASSERT_TRUE (parsed.wasOk()) << name << ": " << parsed.getErrorMessage();

            // The ID is not always the name of the folder there: asmjit_library declares asmjit
            const auto& declaration = parsed.getReference();
            EXPECT_TRUE (declaration.get ("ID").isNotEmpty()) << name;
            EXPECT_TRUE (declaration.get ("vendor").isNotEmpty()) << name;
            EXPECT_TRUE (declaration.get ("version").isNotEmpty()) << name;

            for (const auto& dependency : declaration.getDependencies())
                EXPECT_TRUE (dependency.containsOnly ("abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789_")) << name << " needs " << dependency;

            ++numModules;
        }
    }

    EXPECT_GT (numModules, 50);
}
