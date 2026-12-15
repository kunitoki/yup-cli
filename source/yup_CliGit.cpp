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

#include <cstdio>
#include <initializer_list>

#if YUP_WINDOWS
#include <fcntl.h>
#include <io.h>
#endif

using namespace yup;

namespace
{

String getGitExecutable()
{
    return SystemStats::getEnvironmentVariable ("YUP_GIT", "git");
}

/** Writes to a stream the bytes it is given while it lives: on Windows a stream of text would write "\r\n" as "\r\r\n". */
class ScopedBinaryStream
{
public:
    explicit ScopedBinaryStream (std::FILE* streamToUse)
        : stream (streamToUse)
    {
#if YUP_WINDOWS
        std::fflush (stream);
        previousMode = _setmode (_fileno (stream), _O_BINARY);
#endif
    }

    ~ScopedBinaryStream()
    {
        std::fflush (stream);

#if YUP_WINDOWS
        if (previousMode != -1)
            _setmode (_fileno (stream), previousMode);
#endif
    }

private:
    std::FILE* stream;
#if YUP_WINDOWS
    int previousMode = -1;
#endif

    YUP_DECLARE_NON_COPYABLE (ScopedBinaryStream)
};

StringArray toArguments (std::initializer_list<String> arguments)
{
    StringArray result;

    for (const auto& argument : arguments)
        result.add (argument);

    return result;
}

/** The lines of `git ls-remote`: a commit, a tab and a reference. */
std::vector<CliGitTag> parseReferences (const String& output)
{
    std::vector<CliGitTag> references;

    for (const auto& line : StringArray::fromLines (output))
    {
        const auto commit = line.upToFirstOccurrenceOf ("\t", false, false);

        if (isCliGitCommit (commit))
            references.push_back ({ line.fromFirstOccurrenceOf ("\t", false, false).trim(), commit });
    }

    return references;
}

} // namespace

//==============================================================================

bool deleteCliFolder (const File& folder)
{
    if (folder.isDirectory())
        folder.setReadOnly (false, true);

    return folder.deleteRecursively();
}

bool isCliGitAvailable()
{
    return runCliGit ({ "--version" }).wasOk();
}

ResultValue<String> runCliProcess (const StringArray& command)
{
    ChildProcess process;

    if (! process.start (command))
        return makeResultValueFail ("can't run " + command[0]);

    const auto output = process.readAllProcessOutput();
    process.waitForProcessToFinish (-1);

    if (process.getExitCode() != 0)
        return makeResultValueFail (output.trim().isNotEmpty() ? output.trim() : command.joinIntoString (" ") + " failed");

    return makeResultValueOk (output);
}

int runCliProcessShown (const StringArray& command, bool toStandardOutput, String* output)
{
    ChildProcess process;

    if (! process.start (command))
        return -1;

    auto* destination = toStandardOutput ? stdout : stderr;
    const ScopedBinaryStream binaryDestination (destination);
    MemoryOutputStream kept;
    char buffer[4096];

    for (;;)
    {
        const auto numRead = process.readProcessOutput (buffer, (int) sizeof (buffer));

        if (numRead <= 0)
            break;

        if (output != nullptr)
        {
            kept.write (buffer, (size_t) numRead);
        }
        else
        {
            std::fwrite (buffer, 1, (size_t) numRead, destination);
            std::fflush (destination);
        }
    }

    process.waitForProcessToFinish (-1);

    if (output != nullptr)
        *output = kept.toString().replace ("\r\n", "\n");

    return (int) process.getExitCode();
}

ResultValue<String> runCliGit (const StringArray& arguments)
{
    StringArray command;
    command.add (getGitExecutable());
    command.addArray (arguments);

    return runCliProcess (command);
}

//==============================================================================

ResultValue<std::vector<CliGitTag>> listCliGitTags (const String& repository)
{
    const auto output = runCliGit (toArguments ({ "ls-remote", "--tags", repository }));
    if (output.failed())
        return makeResultValueFail (output.getErrorMessage());

    // An annotated tag is listed twice: as the tag object, then as "<tag>^{}" with the commit it points to
    std::vector<CliGitTag> tags;

    for (const auto& reference : parseReferences (output.getReference()))
    {
        const auto isPeeled = reference.name.endsWith ("^{}");
        const auto name = reference.name.fromFirstOccurrenceOf ("refs/tags/", false, false).upToLastOccurrenceOf ("^{}", false, false);

        if (isPeeled && ! tags.empty() && tags.back().name == name)
            tags.back().commit = reference.commit;
        else
            tags.push_back ({ name, reference.commit });
    }

    return makeResultValueOk (std::move (tags));
}

ResultValue<String> findCliGitCommit (const String& repository, const String& reference)
{
    const auto output = runCliGit (toArguments ({ "ls-remote", repository, reference, reference + "^{}" }));
    if (output.failed())
        return makeResultValueFail (output.getErrorMessage());

    // The commit an annotated tag points to is listed after the tag itself
    const auto references = parseReferences (output.getReference());
    return makeResultValueOk (references.empty() ? String() : references.back().commit);
}

bool isCliGitCommit (const String& text)
{
    return text.length() == 40 && text.containsOnly ("0123456789abcdef");
}

Result checkoutCliGitCommit (const String& repository, const String& commit, const File& folder)
{
    deleteCliFolder (folder);

    if (const auto created = folder.createDirectory(); created.failed())
        return created;

    const auto path = folder.getFullPathName();

    const StringArray steps[] = {
        toArguments ({ "-C", path, "init", "--quiet" }),
        toArguments ({ "-C", path, "config", "core.autocrlf", "false" }),
        toArguments ({ "-C", path, "config", "core.eol", "lf" }),
        toArguments ({ "-C", path, "fetch", "--quiet", "--depth", "1", repository, commit }),
        toArguments ({ "-C", path, "-c", "advice.detachedHead=false", "checkout", "--quiet", "FETCH_HEAD" })
    };

    for (const auto& step : steps)
        if (const auto output = runCliGit (step); output.failed())
            return Result::fail (output.getErrorMessage());

    return Result::ok();
}
