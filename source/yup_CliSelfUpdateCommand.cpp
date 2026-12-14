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
#include "yup_CliIndex.h"
#include "yup_CliVersion.h"

using namespace yup;

namespace
{

/** The platform of this binary, as the archives of a release are named. */
String getPlatform()
{
#if defined(__aarch64__) || defined(_M_ARM64)
    const String architecture = "arm64";
#else
    const String architecture = "x64";
#endif

#if YUP_MAC
    return "macos-universal";
#elif YUP_WINDOWS
    return "windows-" + architecture;
#else
    return "linux-" + architecture;
#endif
}

/** Puts a new binary where the one that runs is, and tells whether it could. */
bool replaceExecutable (const File& executable, const File& replacement)
{
    const auto staged = executable.getSiblingFile (executable.getFileName() + ".new");

    if (! replacement.copyFileTo (staged) || ! staged.setExecutePermission (true))
    {
        staged.deleteFile();
        return false;
    }

#if YUP_WINDOWS
    // A binary that runs can't be written, but it can be renamed: what is left is deleted by the next update
    const auto previous = executable.getSiblingFile (executable.getFileName() + ".old");
    previous.deleteFile();

    if (executable.moveFileTo (previous) && staged.moveFileTo (executable))
        return true;

    previous.moveFileTo (executable);
#else
    if (staged.replaceFileIn (executable))
        return true;
#endif

    staged.deleteFile();
    return false;
}

CliResult runSelfUpdate (const CliContext& context)
{
    auto arguments = context.arguments;
    const auto isDryRun = arguments.removeOptionIfFound ("--dry-run");
    const auto wantsVersion = arguments.containsOption ("--to");
    const auto wanted = wantsVersion ? arguments.removeValueForOption ("--to").value_or (String()).trimCharactersAtStart ("v") : String();

    if (wantsVersion && ! CliVersion::parse (wanted).has_value())
        return CliResult::fail (CliErrorCode::usage, "--to takes a version, such as 0.2.0");

    if (arguments.size() != 0)
        return CliResult::fail (CliErrorCode::usage, "unexpected argument '" + arguments[0].text + "'", "run 'yup help self update'");

    if (context.options.offline)
        return CliResult::fail (CliErrorCode::network, "yup can't be updated offline");

    const auto releases = SystemStats::getEnvironmentVariable ("YUP_RELEASES", "https://github.com/kunitoki/yup-cli/releases").trimCharactersAtEnd ("/");
    const auto executable = File::getSpecialLocation (File::currentExecutableFile);
    const CliScopedFolder scratch { CliScopedFolder::makeTemporary ("yup_update") };

    if (! scratch.folder.createDirectory().wasOk())
        return CliResult::fail (CliErrorCode::internal, "can't write in " + scratch.folder.getFullPathName());

    // ==== What the release has
    const auto descriptionFile = scratch.folder.getChildFile ("release.json");

    if (const auto downloaded = downloadCliFile (releases + (wantsVersion ? "/download/v" + wanted : String ("/latest/download")) + "/release.json", descriptionFile); downloaded.failed())
        return CliResult::fail (wantsVersion ? CliErrorCode::notFound : CliErrorCode::network, downloaded.getErrorMessage(), wantsVersion ? "is " + wanted + " a release of yup?" : String());

    const auto description = JSON::parse (descriptionFile);
    const auto version = description["version"].toString();
    const auto asset = description["assets"][Identifier (getPlatform())];
    const auto name = asset["name"].toString();

    if (! CliVersion::parse (version).has_value())
        return CliResult::fail (CliErrorCode::integrity, "the release.json of " + releases + " is not the one of a release");

    const auto data = makeCliObject ({ { "from", YUP_CLI_VERSION }, { "to", version }, { "platform", getPlatform() }, { "executable", executable.getFullPathName() } });

    if (version == YUP_CLI_VERSION)
        return CliResult::ok (data, "yup " YUP_CLI_VERSION " is " + String (wantsVersion ? "the version that runs" : "the latest release"));

    if (name.isEmpty() || name.containsAnyOf ("/\\"))
        return CliResult::fail (CliErrorCode::notFound, "yup " + version + " has no binary for " + getPlatform(), "build it from https://github.com/kunitoki/yup-cli");

    if (isDryRun)
        return CliResult::ok (data, "Would update yup " YUP_CLI_VERSION " to " + version);

    // ==== The archive, which has to be the one the release was published with
    const auto archive = scratch.folder.getChildFile (name);

    if (const auto downloaded = downloadCliFile (releases + "/download/v" + version + "/" + name, archive); downloaded.failed())
        return CliResult::fail (CliErrorCode::network, downloaded.getErrorMessage());

    if (const auto checksum = SHA256 (archive).toHexString(); checksum != asset["sha256"].toString())
        return CliResult::fail (CliErrorCode::integrity, name + " is not what was published: its checksum is " + checksum + " and not " + asset["sha256"].toString());

    // tar reads the .tar.gz of macOS and Linux, and the .zip of Windows where it is bsdtar
    const auto unpacked = scratch.folder.getChildFile ("unpacked");
    const auto replacement = unpacked.getChildFile (executable.getFileName().endsWithIgnoreCase (".exe") ? "yup.exe" : "yup");

    ChildProcess tar;
    const auto wasUnpacked = unpacked.createDirectory().wasOk()
                          && tar.start (StringArray { "tar", "-xf", archive.getFullPathName().toRawUTF8(), "-C", unpacked.getFullPathName().toRawUTF8() })
                          && tar.waitForProcessToFinish (60000)
                          && tar.getExitCode() == 0
                          && replacement.existsAsFile();

    if (! wasUnpacked)
        return CliResult::fail (CliErrorCode::integrity, name + " can't be unpacked with tar, or has no yup in it");

    if (! replaceExecutable (executable, replacement))
        return CliResult::fail (CliErrorCode::internal, "can't replace " + executable.getFullPathName(), "run it with the rights to write in that folder, or install yup again with its install script");

    return CliResult::ok (data, "Updated yup " YUP_CLI_VERSION " to " + version);
}

} // namespace

//==============================================================================

CliCommand makeCliSelfUpdateCommand()
{
    return { "self update", "", "Replaces this binary with the latest release of yup, after checking it is the one published",
             { { "--to", "<version>", "The release to take, the latest otherwise" },
               { "--dry-run", "", "Tell the release that would be taken without changing anything" } },
             runSelfUpdate };
}
