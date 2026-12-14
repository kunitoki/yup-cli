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

#include "yup_CliManifestEditor.h"
#include "yup_CliManifest.h"

#include <gtest/gtest.h>

using namespace yup;

class CliManifestEditorTests : public ::testing::Test
{
protected:
    /** The manifest after setting an entry, which has to stay a valid one. */
    static String afterSet (const char* yaml, const StringArray& path, const String& value)
    {
        CliManifestEditor editor (yaml);

        const auto result = editor.set (path, value);
        EXPECT_TRUE (result.wasOk()) << result.getErrorMessage();

        const auto parsed = CliManifest::parse (editor.toString());
        EXPECT_TRUE (parsed.wasOk()) << (parsed.failed() ? parsed.getErrorMessage() : String()) << "\n"
                                     << editor.toString();

        return editor.toString();
    }

    static String afterRemove (const char* yaml, const StringArray& path)
    {
        CliManifestEditor editor (yaml);

        const auto result = editor.remove (path);
        EXPECT_TRUE (result.wasOk()) << result.getErrorMessage();

        return editor.toString();
    }

    static constexpr const char* manifestYaml = "# The manifest of the demo\n"
                                                "manifest: 1\n"
                                                "\n"
                                                "project:\n"
                                                "  name: Demo\n"
                                                "  version: 1.0.0   # bumped by the release\n"
                                                "\n"
                                                "yup:\n"
                                                "  version: ^2.0\n"
                                                "\n"
                                                "dependencies:\n"
                                                "  # The interface\n"
                                                "  yup_gui:\n"
                                                "  acme_knobs: ^0.4   # the knobs\n"
                                                "  acme_meters:\n"
                                                "    git: https://example.com/meters.git\n"
                                                "    tag: v1.1.0\n"
                                                "\n"
                                                "# Only for the tests\n"
                                                "groups:\n"
                                                "  test:\n"
                                                "    acme_testing: ^1.0\n";
};

TEST_F (CliManifestEditorTests, LeavesAManifestItDoesNotChangeAsItIs)
{
    EXPECT_EQ (CliManifestEditor (manifestYaml).toString(), String (manifestYaml));
    EXPECT_EQ (CliManifestEditor ("manifest: 1").toString(), String ("manifest: 1\n"));
    EXPECT_EQ (CliManifestEditor ("manifest: 1\r\nyup:\r\n  path: ../yup\r\n").toString(), String ("manifest: 1\nyup:\n  path: ../yup\n"));
}

TEST_F (CliManifestEditorTests, AddsAnEntryAfterTheLastOneOfItsSection)
{
    EXPECT_EQ (afterSet (manifestYaml, { "dependencies", "acme_gain" }, "\"^1.0\""),
               String (manifestYaml).replace ("    tag: v1.1.0\n", "    tag: v1.1.0\n  acme_gain: \"^1.0\"\n"));

    EXPECT_EQ (afterSet (manifestYaml, { "dependencies", "yup_core" }, {}),
               String (manifestYaml).replace ("    tag: v1.1.0\n", "    tag: v1.1.0\n  yup_core:\n"));

    EXPECT_EQ (afterSet (manifestYaml, { "groups", "test", "acme_fixtures" }, "{ path: ../fixtures/acme_fixtures }"),
               String (manifestYaml) + "    acme_fixtures: { path: ../fixtures/acme_fixtures }\n");
}

TEST_F (CliManifestEditorTests, ChangesAnEntryWhereItIsAndKeepsItsComment)
{
    EXPECT_EQ (afterSet (manifestYaml, { "project", "version" }, "1.1.0"),
               String (manifestYaml).replace ("version: 1.0.0   # bumped", "version: 1.1.0  # bumped"));

    EXPECT_EQ (afterSet (manifestYaml, { "dependencies", "acme_knobs" }, "\"^0.5\""),
               String (manifestYaml).replace ("acme_knobs: ^0.4   # the knobs", "acme_knobs: \"^0.5\"  # the knobs"));

    EXPECT_EQ (afterSet (manifestYaml, { "dependencies", "yup_gui" }, {}), String (manifestYaml));
}

TEST_F (CliManifestEditorTests, ReplacesAnEntryWrittenOverSeveralLines)
{
    EXPECT_EQ (afterSet (manifestYaml, { "dependencies", "acme_meters" }, "\"^1.1\""),
               String (manifestYaml).replace ("  acme_meters:\n    git: https://example.com/meters.git\n    tag: v1.1.0\n", "  acme_meters: \"^1.1\"\n"));
}

TEST_F (CliManifestEditorTests, AddsTheSectionsThatAreNotThere)
{
    EXPECT_EQ (afterSet (manifestYaml, { "plugin", "code" }, "Demo"), String (manifestYaml) + "\nplugin:\n  code: Demo\n");
    EXPECT_EQ (afterSet (manifestYaml, { "groups", "bench", "acme_timer" }, "\"^2.0\""), String (manifestYaml) + "  bench:\n    acme_timer: \"^2.0\"\n");

    EXPECT_EQ (afterSet ("manifest: 1\nproject:\n  name: Demo\n  version: 1.0.0\nyup:\n  path: ../yup\n\n\n", { "dependencies", "yup_core" }, {}),
               String ("manifest: 1\nproject:\n  name: Demo\n  version: 1.0.0\nyup:\n  path: ../yup\n\ndependencies:\n  yup_core:\n"));

    EXPECT_EQ (afterSet ("manifest: 1\nproject:\n  name: Demo\n  version: 1.0.0\nyup:\n  path: ../yup\ndependencies:\n", { "dependencies", "yup_core" }, {}),
               String ("manifest: 1\nproject:\n  name: Demo\n  version: 1.0.0\nyup:\n  path: ../yup\ndependencies:\n  yup_core:\n"));
}

TEST_F (CliManifestEditorTests, FollowsTheIndentationOfTheManifest)
{
    const auto* wide = "manifest: 1\nproject:\n    name: Demo\n    version: 1.0.0\nyup:\n    path: ../yup\ndependencies:\n    yup_gui:\n";

    EXPECT_EQ (afterSet (wide, { "dependencies", "yup_core" }, {}), String (wide) + "    yup_core:\n");
    EXPECT_EQ (afterSet (wide, { "project", "company" }, "Acme"), String (wide).replace ("    version: 1.0.0\n", "    version: 1.0.0\n    company: Acme\n"));
}

TEST_F (CliManifestEditorTests, RemovesAnEntryWithWhatIsInIt)
{
    EXPECT_EQ (afterRemove (manifestYaml, { "dependencies", "acme_knobs" }), String (manifestYaml).replace ("  acme_knobs: ^0.4   # the knobs\n", ""));

    EXPECT_EQ (afterRemove (manifestYaml, { "dependencies", "acme_meters" }),
               String (manifestYaml).replace ("  acme_meters:\n    git: https://example.com/meters.git\n    tag: v1.1.0\n", ""));

    EXPECT_EQ (afterRemove (manifestYaml, { "groups", "test", "acme_testing" }), String (manifestYaml).replace ("    acme_testing: ^1.0\n", ""));
    EXPECT_EQ (afterRemove (manifestYaml, { "groups" }), String (manifestYaml).replace ("groups:\n  test:\n    acme_testing: ^1.0\n", ""));
}

TEST_F (CliManifestEditorTests, TellsWhatIsThere)
{
    const CliManifestEditor editor (manifestYaml);

    EXPECT_TRUE (editor.contains ({ "dependencies", "yup_gui" }));
    EXPECT_TRUE (editor.contains ({ "dependencies", "acme_meters", "tag" }));
    EXPECT_TRUE (editor.contains ({ "groups", "test", "acme_testing" }));
    EXPECT_FALSE (editor.contains ({ "dependencies", "acme" }));
    EXPECT_FALSE (editor.contains ({ "dependencies", "acme_testing" }));
    EXPECT_FALSE (editor.contains ({ "plugin", "code" }));
}

TEST_F (CliManifestEditorTests, RefusesWhatItCannotChange)
{
    CliManifestEditor editor ("manifest: 1\nplugin: { code: Demo }\ndependencies:\n  yup_gui:\n");

    EXPECT_TRUE (editor.set ({ "plugin", "code" }, "Other").failed());
    EXPECT_TRUE (editor.remove ({ "dependencies", "acme_knobs" }).failed());
    EXPECT_TRUE (editor.remove ({ "custom", "greeting" }).failed());
    EXPECT_EQ (editor.toString(), String ("manifest: 1\nplugin: { code: Demo }\ndependencies:\n  yup_gui:\n"));
}

TEST_F (CliManifestEditorTests, QuotesWhatIsNotAPlainWord)
{
    EXPECT_EQ (CliManifestEditor::quoteYaml ("Demo"), String ("Demo"));
    EXPECT_EQ (CliManifestEditor::quoteYaml ("acme_tools/v1.2-beta"), String ("acme_tools/v1.2-beta"));

    EXPECT_EQ (CliManifestEditor::quoteYaml ("1.0"), String ("\"1.0\""));
    EXPECT_EQ (CliManifestEditor::quoteYaml ("^0.4"), String ("\"^0.4\""));
    EXPECT_EQ (CliManifestEditor::quoteYaml (">=2.0, <4"), String ("\">=2.0, <4\""));
    EXPECT_EQ (CliManifestEditor::quoteYaml ("My Company"), String ("\"My Company\""));
    EXPECT_EQ (CliManifestEditor::quoteYaml ("https://example.com/x.git"), String ("\"https://example.com/x.git\""));
    EXPECT_EQ (CliManifestEditor::quoteYaml ("../acme_gain"), String ("\"../acme_gain\""));
    EXPECT_EQ (CliManifestEditor::quoteYaml ("true"), String ("\"true\""));
    EXPECT_EQ (CliManifestEditor::quoteYaml ("No"), String ("\"No\""));
    EXPECT_EQ (CliManifestEditor::quoteYaml (""), String ("\"\""));
    EXPECT_EQ (CliManifestEditor::quoteYaml ("say \"hi\" \\ bye"), String ("\"say \\\"hi\\\" \\\\ bye\""));
}

TEST_F (CliManifestEditorTests, WritesValuesThatAreReadBackAsTheyWere)
{
    for (const auto* text : { "Demo", "1.0", "My Company", "say \"hi\" \\ bye", "C:\\Users\\me", "a: b # c", "true", "" })
    {
        const auto yaml = afterSet ("manifest: 1\nproject:\n  name: Demo\n  version: 1.0.0\nyup:\n  path: ../yup\n", { "custom", "value" }, CliManifestEditor::quoteYaml (text));
        const auto parsed = CliManifest::parse (yaml);

        ASSERT_TRUE (parsed.wasOk()) << text;
        EXPECT_EQ (parsed.getReference().custom["value"].toString(), String (text)) << yaml;
        EXPECT_TRUE (parsed.getReference().custom["value"].isString()) << text;
    }
}
