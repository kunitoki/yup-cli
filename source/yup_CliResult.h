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
#include <vector>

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
    /** The numeric exit code of the process. */
    int code;
    /** The name of the exit code. */
    const char* name;
    /** A short summary of the exit code. */
    const char* summary;
};

/** Every exit code in order, starting with success: the code of each is its index. */
std::span<const CliExitCode> getCliExitCodes();

//==============================================================================
/** A failure, told as a message and as what to do about it. */
struct CliError
{
    /** The kind of failure. */
    CliErrorCode code = CliErrorCode::internal;
    /** A human-readable message describing the failure. */
    yup::String message;
    /** A hint about how to fix the failure. */
    yup::String hint;
    /** Each thing that is wrong, for the failures that find more than one. */
    yup::StringArray problems;
};

/** Something a command tells besides its result. */
struct CliWarning
{
    /** A stable name for the kind of warning, such as "cmake_support". */
    yup::String code;
    /** A human-readable message. */
    yup::String message;
};

/** A value, or the failure that kept it from being made. */
template <typename Value>
struct CliOutcome
{
    /** Creates an outcome holding a value. */
    CliOutcome (Value valueToHold)
        : value (std::move (valueToHold))
    {
    }

    /** Creates an outcome holding a failure. */
    CliOutcome (CliError failure)
        : error (std::move (failure))
    {
    }

    /** Whether the outcome is a failure. */
    bool failed() const { return error.has_value(); }

    /** The value held by the outcome, if it succeeded. */
    std::optional<Value> value;
    /** The failure held by the outcome, if it failed. */
    std::optional<CliError> error;
};

//==============================================================================
/** What a command gives back: its result as an object and as text, or the reason it failed. */
struct CliResult
{
    /** Creates a successful result with the given data and text. */
    static CliResult ok (yup::var data, yup::String text);
    /** Creates a failed result with the given error code, message and optional hint. */
    static CliResult fail (CliErrorCode code, yup::String message, yup::String hint = {});
    /** Creates a failed result with the given error object. */
    static CliResult fail (CliError error);

    /** Whether the result is a failure. */
    bool failed() const { return error.has_value(); }

    /** Adds something to tell besides the result, which does not make it a failure. */
    void warn (yup::String code, yup::String message) { warnings.push_back ({ std::move (code), std::move (message) }); }

    /** The result of the command as an object. */
    yup::var data;
    /** The result of the command as text. */
    yup::String text;
    /** The failure held by the result, if it failed. */
    std::optional<CliError> error;
    /** What the command tells besides its result, which did not keep it from succeeding. */
    std::vector<CliWarning> warnings;
    /** The exit code of the process when the command succeeds: zero, or the one of the program `yup run` ran. */
    int exitCode = 0;
};

/** Prints a result, as one JSON document or as text, and returns the exit code of the process.

    The JSON document is the one docs/design/cli.md describes.
*/
int printCliResult (const CliResult& result, const yup::String& command, bool asJson);

//==============================================================================
/** Makes a JSON object with its properties in the order given. */
yup::var makeCliObject (std::initializer_list<std::pair<const char*, yup::var>> properties);
