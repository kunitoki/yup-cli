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

#include "yup_CliResult.h"

#include <iostream>
#include <iterator>

using namespace yup;

namespace
{

constexpr CliExitCode exitCodes[] = {
    { 0, "ok", "Success" },
    { 1, "internal", "A bug in the tool, or a failure with no better code" },
    { 2, "usage", "Unknown command or option, missing or invalid argument" },
    { 3, "manifest_invalid", "yup.yaml or yup.lock is missing, unreadable or invalid" },
    { 4, "resolution_failed", "No set of versions satisfies the manifest" },
    { 5, "network", "A registry or a repository cannot be reached, or --offline lacks what is needed" },
    { 6, "integrity", "A commit or a tree hash is not the locked one" },
    { 7, "lock_stale", "The lock does not match the manifest and --locked forbids changing it" },
    { 8, "toolchain_missing", "git, cmake, a compiler or an SDK is missing" },
    { 9, "build_failed", "CMake, the build or the tests failed" },
    { 10, "not_found", "A module, version, template or project does not exist" },
    { 11, "auth", "Missing or refused credentials" },
    { 12, "validation_failed", "module check or registry validate found errors" }
};

static_assert (std::size (exitCodes) == (size_t) CliErrorCode::validationFailed + 1);

} // namespace

//==============================================================================

std::span<const CliExitCode> getCliExitCodes()
{
    return exitCodes;
}

//==============================================================================

CliResult CliResult::ok (var data, String text)
{
    CliResult result;
    result.data = std::move (data);
    result.text = std::move (text);
    return result;
}

CliResult CliResult::fail (CliErrorCode code, String message, String hint)
{
    CliResult result;
    result.error = CliError { code, std::move (message), std::move (hint), {} };
    return result;
}

CliResult CliResult::fail (CliError error)
{
    CliResult result;
    result.error = std::move (error);
    return result;
}

//==============================================================================

int printCliResult (const CliResult& result, const String& command, bool asJson)
{
    const auto exitCode = result.failed() ? (int) result.error->code : result.exitCode;

    if (asJson)
    {
        var error;

        if (result.failed())
        {
            DynamicObject::Ptr object = new DynamicObject();
            object->setProperty ("code", exitCodes[(size_t) exitCode].name);
            object->setProperty ("exit", exitCode);
            object->setProperty ("message", result.error->message);

            if (result.error->hint.isNotEmpty())
                object->setProperty ("hint", result.error->hint);

            if (! result.error->problems.isEmpty())
                object->setProperty ("details", makeCliObject ({ { "problems", result.error->problems } }));

            error = var (object.get());
        }

        Array<var> warnings;
        for (const auto& warning : result.warnings)
            warnings.add (makeCliObject ({ { "code", warning.code }, { "message", warning.message } }));

        const auto document = makeCliObject ({ { "schema", "yup.cli/1" },
                                               { "command", command },
                                               { "ok", ! result.failed() },
                                               { "data", result.failed() ? var() : result.data },
                                               { "warnings", warnings },
                                               { "error", error } });

        std::cout << JSON::toString (document, JSON::FormatOptions().withSpacing (JSON::Spacing::none)) << std::endl;
        return exitCode;
    }

    for (const auto& warning : result.warnings)
        std::cerr << "warning: " << warning.message << std::endl;

    if (result.failed())
    {
        std::cerr << "error: " << result.error->message << std::endl;

        for (const auto& problem : result.error->problems)
            std::cerr << "  - " << problem << std::endl;

        if (result.error->hint.isNotEmpty())
            std::cerr << "hint: " << result.error->hint << std::endl;
    }
    else if (result.text.isNotEmpty())
    {
        std::cout << result.text << std::endl;
    }

    return exitCode;
}

//==============================================================================

var makeCliObject (std::initializer_list<std::pair<const char*, var>> properties)
{
    DynamicObject::Ptr object = new DynamicObject();

    for (const auto& [name, value] : properties)
        object->setProperty (name, value);

    return var (object.get());
}
