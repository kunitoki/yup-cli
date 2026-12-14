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

#include <yup_core/yup_core.h>

#include <initializer_list>
#include <optional>
#include <span>
#include <utility>

//==============================================================================
/** Why a command failed. The value of each is the exit code of the process. */
enum class CliErrorCode
{
    internal = 1,
    usage,
    manifestInvalid,
    resolutionFailed,
    network,
    integrity,
    lockStale,
    toolchainMissing,
    buildFailed,
    notFound,
    auth,
    validationFailed
};

/** An exit code of the process, as `yup help` tells about it. */
struct CliExitCode
{
    int code;
    const char* name;
    const char* summary;
};

/** Every exit code in order, starting with success: the code of each is its index. */
std::span<const CliExitCode> getCliExitCodes();

//==============================================================================
/** A failure, told as a message and as what to do about it. */
struct CliError
{
    CliErrorCode code = CliErrorCode::internal;
    yup::String message;
    yup::String hint;

    /** Each thing that is wrong, for the failures that find more than one. */
    yup::StringArray problems;
};

//==============================================================================
/** What a command gives back: its result as an object and as text, or the reason it failed. */
struct CliResult
{
    static CliResult ok (yup::var data, yup::String text);
    static CliResult fail (CliErrorCode code, yup::String message, yup::String hint = {});

    bool failed() const { return error.has_value(); }

    yup::var data;
    yup::String text;
    std::optional<CliError> error;
};

/** Prints a result, as one JSON document or as text, and returns the exit code of the process.

    The JSON document is the one docs/design/cli.md describes.
*/
int printCliResult (const CliResult& result, const yup::String& command, bool asJson);

//==============================================================================
/** Makes a JSON object with its properties in the order given. */
yup::var makeCliObject (std::initializer_list<std::pair<const char*, yup::var>> properties);
