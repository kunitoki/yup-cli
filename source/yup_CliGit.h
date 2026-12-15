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

#pragma once

#include "yup_CliProgress.h"

#include <vector>

//==============================================================================
/** Deletes a folder with everything in it, and tells whether it is gone.

    Unlike File::deleteRecursively, it deletes the read-only files git writes in a repository, which Windows refuses to delete.
*/
bool deleteCliFolder (const yup::File& folder);

/** A folder that is deleted with what is in it when it goes out of scope, unless it is set to no folder before. */
struct CliScopedFolder
{
    ~CliScopedFolder()
    {
        if (folder != yup::File())
            deleteCliFolder (folder);
    }

    /** A folder of the temporary files of the machine that nothing else uses. It is not created. */
    static yup::File makeTemporary (const yup::String& prefix)
    {
        return yup::File::getSpecialLocation (yup::File::tempDirectory).getChildFile (prefix + "_" + yup::Uuid().toString());
    }

    yup::File folder;
};

//==============================================================================
/** Whether git can be run: the executable of the YUP_GIT environment variable, or "git". */
bool isCliGitAvailable();

/** Runs a program with its arguments and returns what it printed, or what it said when it failed.

    With a step, what the program prints about its own progress is told as how far the step is, while it runs.
*/
yup::ResultValue<yup::String> runCliProcess (const yup::StringArray& command, CliStep* step = nullptr);

/** What a program last printed about its progress, as git does with --progress: "Receiving objects: 45%". */
yup::String getCliProgressDetail (const yup::String& output);

/** Runs a program and passes on what it prints while it runs, to the standard output or to the standard error.

    With `output`, what it prints is kept there instead of being passed on. Returns its exit code, or -1 when it can't be run.
*/
int runCliProcessShown (const yup::StringArray& command, bool toStandardOutput, yup::String* output = nullptr);

/** Runs git with the arguments given and returns what it printed, or what it said when it failed. */
yup::ResultValue<yup::String> runCliGit (const yup::StringArray& arguments, CliStep* step = nullptr);

//==============================================================================
/** A tag of a repository, with the commit it points to. */
struct CliGitTag
{
    /** The name of the tag. */
    yup::String name;
    /** The commit the tag points to. */
    yup::String commit;
};

/** Lists the tags of a repository, without cloning it. */
yup::ResultValue<std::vector<CliGitTag>> listCliGitTags (const yup::String& repository);

/** The commit a reference of a repository points to, without cloning it.

    The reference is "HEAD", "refs/heads/<branch>" or "refs/tags/<tag>". The commit is empty
    when the repository has no such reference.
*/
yup::ResultValue<yup::String> findCliGitCommit (const yup::String& repository, const yup::String& reference);

/** Whether a text is a full commit id: 40 lowercase hex digits. */
bool isCliGitCommit (const yup::String& text);

/** Makes a folder the checkout of one commit of a repository, fetching nothing else.

    The folder is emptied first. Files have the line endings they are committed with, on
    every platform, as docs/design/manifest-and-lock.md asks.
*/
yup::Result checkoutCliGitCommit (const yup::String& repository, const yup::String& commit, const yup::File& folder);
