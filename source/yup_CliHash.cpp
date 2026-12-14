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

#include <algorithm>

using namespace yup;

namespace
{

String toHashText (const SHA256& hash)
{
    return "sha256-" + hash.toHexString();
}

} // namespace

//==============================================================================

ResultValue<std::vector<CliTreeFile>> listCliTreeFiles (const File& folder)
{
    if (! folder.isDirectory())
        return makeResultValueFail (folder.getFullPathName() + " is not a folder");

    std::vector<CliTreeFile> files;

    for (const auto& entry : RangedDirectoryIterator (folder, true, "*", File::findFilesAndDirectories, File::FollowSymlinks::no))
    {
        const auto file = entry.getFile();
        const auto path = file.getRelativePathFrom (folder).replaceCharacter ('\\', '/');
        const auto name = file.getFileName();

        if (("/" + path + "/").contains ("/.git/") || name == ".DS_Store" || name == "Thumbs.db" || name == "desktop.ini")
            continue;

        if (file.isSymbolicLink())
            return makeResultValueFail (path + " is a symbolic link");

        // CMake keeps file names in lists, which these characters split or join
        if (name.containsAnyOf (";[]\\"))
            return makeResultValueFail (path + " has a name with one of ; [ ] \\ in it, which CMake can't list");

        if (! entry.isDirectory())
            files.push_back ({ path.toStdString(), file });
    }

    // std::string compares its chars as unsigned, which is the order of the bytes
    std::sort (files.begin(), files.end(), [] (const CliTreeFile& first, const CliTreeFile& second)
    {
        return first.path < second.path;
    });

    return makeResultValueOk (std::move (files));
}

ResultValue<String> getCliTreeHash (const File& folder)
{
    const auto files = listCliTreeFiles (folder);
    if (files.failed())
        return makeResultValueFail (files.getErrorMessage());

    std::string lines;

    for (const auto& [path, file] : files.getValue())
    {
        FileInputStream input (file);
        if (input.failedToOpen())
            return makeResultValueFail ("can't read " + String::fromUTF8 (path.c_str()));

        lines += SHA256 (input).toHexString().toStdString() + "  " + path + "\n";
    }

    return makeResultValueOk (toHashText (SHA256 (lines.data(), lines.size())));
}

String getCliManifestHash (const MemoryBlock& manifestBytes)
{
    std::string text (static_cast<const char*> (manifestBytes.getData()), manifestBytes.getSize());

    for (auto position = text.find ("\r\n"); position != std::string::npos; position = text.find ("\r\n", position))
        text.erase (position, 1);

    return toHashText (SHA256 (text.data(), text.size()));
}
