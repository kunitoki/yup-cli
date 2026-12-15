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

#include "yup_CliCommand.h"
#include "yup_CliGit.h"
#include "yup_CliVersion.h"

using namespace yup;

namespace
{

/** Something a machine needs to build YUP projects, or that some of them use. */
struct Check
{
    String name;
    bool isRequired = false;
    bool isThere = false;

    /** What was found, such as a version, or what the thing is for when it is missing. */
    String detail;

    /** How to get it. */
    String hint;
};

/** The first line a program prints when it is run, or nothing when it can't be. */
String runForFirstLine (std::initializer_list<String> command)
{
    StringArray arguments;
    for (const auto& argument : command)
        arguments.add (argument);

    const auto output = runCliProcess (arguments);
    return output.wasOk() ? output.getReference().trim().upToFirstOccurrenceOf ("\n", false, false).trim() : String();
}

/** The first thing in a text that looks like a version: digits and dots. */
String findVersion (const String& text)
{
    for (const auto& word : StringArray::fromTokens (text, " \t(),", {}))
        if (word.containsChar ('.') && word.containsOnly ("0123456789.") && CharacterFunctions::isDigit (word[0]))
            return word;

    return {};
}

Check checkCmake()
{
    const auto cmake = SystemStats::getEnvironmentVariable ("YUP_CMAKE", "cmake");
    const auto version = findVersion (runForFirstLine ({ cmake, "--version" }));
    const auto parts = StringArray::fromTokens (version, ".", {});
    const auto isRecent = parts[0].getIntValue() > 3 || (parts[0].getIntValue() == 3 && parts[1].getIntValue() >= 31);

    Check check { "cmake", true, version.isNotEmpty() && isRecent, version, "install CMake 3.31 or later from https://cmake.org/download, or set YUP_CMAKE to its executable" };

    if (version.isNotEmpty() && ! isRecent)
        check.detail = version + " is older than 3.31, which YUP needs";

    return check;
}

Check checkGit()
{
    return { "git", true, isCliGitAvailable(), findVersion (runForFirstLine ({ SystemStats::getEnvironmentVariable ("YUP_GIT", "git"), "--version" })), "install git from https://git-scm.com, or set YUP_GIT to its executable" };
}

Check checkCompiler()
{
    Check check { "c++ compiler", true, false, {}, {} };

#if YUP_WINDOWS
    check.hint = "install Visual Studio with the workload 'Desktop development with C++'";

    // Visual Studio is found by CMake wherever it is installed, and tells itself through vswhere
    const auto vswhere = File (SystemStats::getEnvironmentVariable ("ProgramFiles(x86)", "C:\\Program Files (x86)")).getChildFile ("Microsoft Visual Studio/Installer/vswhere.exe");

    if (vswhere.existsAsFile())
        check.detail = runForFirstLine ({ vswhere.getFullPathName(), "-latest", "-products", "*", "-requires", "Microsoft.VisualStudio.Component.VC.Tools.x86.x64", "-property", "displayName" });
#elif YUP_MAC
    check.hint = "install the command line tools of Xcode: xcode-select --install";
#else
    check.hint = "install a C++20 compiler, such as g++ or clang++, with the packages of the system";
#endif

    for (const auto* compiler : { "c++", "clang++", "g++" })
        if (check.detail.isEmpty())
            check.detail = runForFirstLine ({ compiler, "--version" });

    check.isThere = check.detail.isNotEmpty();
    return check;
}

/** A tool some projects use: it is told when it is missing, and nothing fails without it. */
Check checkOptional (const String& name, std::initializer_list<String> command, const String& purpose, const String& hint)
{
    const auto line = runForFirstLine (command);
    const auto version = findVersion (line);

    return { name, false, line.isNotEmpty(), line.isEmpty() ? purpose : version.isNotEmpty() ? version : line, hint };
}

CliResult runDoctor (const CliContext& context)
{
    if (context.arguments.size() > 0)
        return CliResult::fail (CliErrorCode::usage, "unexpected argument '" + context.arguments[0].text + "'", "run 'yup help doctor'");

    std::vector<Check> checks { checkCmake(), checkGit(), checkCompiler() };

    checks.push_back (checkOptional ("ninja", { "ninja", "--version" }, "a faster build tool: yup configure --generator Ninja", "https://ninja-build.org"));

#if YUP_MAC
    checks.push_back (checkOptional ("xcode", { "xcodebuild", "-version" }, "for iOS, and for the Xcode generator", "install Xcode from the App Store"));
#endif

    checks.push_back (checkOptional ("emscripten", { "emcc", "--version" }, "for building to WebAssembly", "https://emscripten.org/docs/getting_started/downloads.html"));

    const auto ndk = SystemStats::getEnvironmentVariable ("ANDROID_NDK_HOME", SystemStats::getEnvironmentVariable ("ANDROID_NDK_ROOT", {}));
    checks.push_back ({ "android ndk", false, ndk.isNotEmpty() && File::isAbsolutePath (ndk) && File (ndk).isDirectory(), ndk.isNotEmpty() ? ndk : String ("for building to Android"), "install the NDK with Android Studio, and set ANDROID_NDK_HOME to its folder" });

    checks.push_back (checkOptional ("gh", { SystemStats::getEnvironmentVariable ("YUP_GH", "gh"), "--version" }, "for opening pull requests with yup publish", "https://cli.github.com"));

    Array<var> described;
    StringArray lines, missing;
    int width = 0;

    for (const auto& check : checks)
        width = jmax (width, check.name.length());

    for (const auto& check : checks)
    {
        DynamicObject::Ptr object = new DynamicObject();
        object->setProperty ("name", check.name);
        object->setProperty ("ok", check.isThere);
        object->setProperty ("required", check.isRequired);
        object->setProperty ("detail", check.detail);

        if (! check.isThere)
            object->setProperty ("hint", check.hint);

        described.add (var (object.get()));

        lines.add (String (check.isThere ? "ok       " : check.isRequired ? "MISSING  " : "missing  ") + check.name.paddedRight (' ', width + 2) + check.detail
                   + (check.isThere ? String() : "\n" + String::repeatedString (" ", width + 11) + check.hint));

        if (check.isRequired && ! check.isThere)
            missing.add (check.name);
    }

    if (! missing.isEmpty())
    {
        auto result = CliResult::fail (CliErrorCode::toolchainMissing, "this machine can't build YUP projects: it lacks " + missing.joinIntoString (", "));
        result.error->problems = StringArray::fromLines (lines.joinIntoString ("\n"));
        return result;
    }

    return CliResult::ok (makeCliObject ({ { "checks", described } }), lines.joinIntoString ("\n") + "\n\nThis machine can build YUP projects");
}

} // namespace

//==============================================================================

CliCommand makeCliDoctorCommand()
{
    return { "doctor", "", "Checks that the machine has what building YUP projects needs, and tells how to get what is missing", {}, runDoctor };
}
