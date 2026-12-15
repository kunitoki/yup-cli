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

using namespace yup;

namespace
{

/** What the tool fetched for every project: clones, indexes and templates. All of it comes back from the network. */
File getCacheFolder()
{
    return getCliHomeFolder().getChildFile ("cache");
}

int64 getSizeOf (const File& folder)
{
    int64 size = 0;

    for (const auto& entry : RangedDirectoryIterator (folder, true, "*", File::findFiles))
        size += entry.getFileSize();

    return size;
}

CliResult runCacheDir (const CliContext& context)
{
    if (context.arguments.size() > 0)
        return CliResult::fail (CliErrorCode::usage, "unexpected argument '" + context.arguments[0].text + "'", "run 'yup help cache dir'");

    const auto folder = getCacheFolder();

    return CliResult::ok (makeCliObject ({ { "dir", folder.getFullPathName() },
                                           { "exists", folder.isDirectory() },
                                           { "size", getSizeOf (folder) } }),
                          folder.getFullPathName());
}

CliResult runCacheClean (const CliContext& context)
{
    auto arguments = context.arguments;
    const auto isDryRun = arguments.removeOptionIfFound ("--dry-run");

    if (arguments.size() > 0)
        return CliResult::fail (CliErrorCode::usage, "unexpected argument '" + arguments[0].text + "'", "run 'yup help cache clean'");

    const auto folder = getCacheFolder();
    const auto exists = folder.isDirectory();
    const auto size = getSizeOf (folder);

    if (exists && ! isDryRun && ! deleteCliFolder (folder))
        return CliResult::fail (CliErrorCode::internal, "can't remove " + folder.getFullPathName());

    return CliResult::ok (makeCliObject ({ { "dir", folder.getFullPathName() },
                                           { "removed", exists && ! isDryRun },
                                           { "size", size } }),
                          ! exists ? String ("There is nothing to remove")
                                   : (isDryRun ? "Would remove " : "Removed ") + folder.getFullPathName() + " (" + File::descriptionOfSizeInBytes (size) + ")");
}

} // namespace

//==============================================================================

CliCommand makeCliCacheDirCommand()
{
    return { "cache dir", "", "Shows the folder of what the tool fetched for every project, and its size", {}, runCacheDir };
}

CliCommand makeCliCacheCleanCommand()
{
    return { "cache clean", "", "Removes what the tool fetched for every project: it comes back from the network", { { "--dry-run", "", "Tell what would be removed without removing it" } }, runCacheClean };
}
