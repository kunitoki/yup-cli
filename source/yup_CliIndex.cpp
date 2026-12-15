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

#include "yup_CliIndex.h"
#include "yup_CliProgress.h"
#include "yup_CliVersion.h"

using namespace yup;

namespace
{

CliError makeError (CliErrorCode code, String message, String hint = {})
{
    return { code, std::move (message), std::move (hint), {} };
}

bool isHttp (const String& location)
{
    return location.startsWith ("https://") || location.startsWith ("http://");
}

} // namespace

//==============================================================================

File getCliHomeFolder()
{
    const auto home = SystemStats::getEnvironmentVariable ("YUP_HOME", {});
    return home.isNotEmpty() ? File::getCurrentWorkingDirectory().getChildFile (home) : File::getSpecialLocation (File::userHomeDirectory).getChildFile (".yup");
}

String getCliDefaultRegistry()
{
    return SystemStats::getEnvironmentVariable ("YUP_REGISTRY", "https://kunitoki.github.io/yup-marketplace/index/v1/");
}

Result downloadCliFile (const String& address, const File& destination)
{
    CliStep step ("Downloading " + address);
    int status = 0;

    const auto stream = URL (address).createInputStream (URL::InputStreamOptions (URL::ParameterHandling::inAddress)
                                                             .withConnectionTimeoutMs (15000)
                                                             .withNumRedirectsToFollow (5)
                                                             .withStatusCode (&status));

    if (stream == nullptr || status != 200)
        return Result::fail ("can't download " + address + (status != 0 ? ": the server answered " + String (status) : String()));

    destination.deleteFile();
    FileOutputStream output (destination);

    if (! output.openedOk())
        return Result::fail ("can't write " + destination.getFullPathName());

    const auto total = stream->getTotalLength();
    int64 numWritten = 0;
    char buffer[16384];

    for (;;)
    {
        const auto numRead = stream->read (buffer, (int) sizeof (buffer));

        if (numRead <= 0)
            break;

        if (! output.write (buffer, (size_t) numRead))
            return Result::fail ("can't write " + destination.getFullPathName());

        numWritten += numRead;
        step.setDetail (total > 0 ? String (numWritten * 100 / total) + "%" : File::descriptionOfSizeInBytes (numWritten));
    }

    return Result::ok();
}

//==============================================================================

CliIndex::CliIndex (String indexLocation, bool isOffline)
    : location (std::move (indexLocation))
    , offline (isOffline)
{
}

CliOutcome<var> CliIndex::read (const String& path)
{
    // An index made for a newer tool is refused before anything else is read from it
    if (! wasChecked && path != "config.json")
    {
        const auto config = read ("config.json");
        if (config.failed())
            return *config.error;

        const auto minimum = CliVersion::parse ((*config.value)["minimumCli"].toString());

        if (config.value->isVoid() || static_cast<int> ((*config.value)["index"]) != 1)
            return makeError (CliErrorCode::notFound, location + " is not an index this version of yup reads", "an index has a config.json with index: 1");

        if (minimum.has_value() && *CliVersion::parse (YUP_CLI_VERSION) < *minimum)
            return makeError (CliErrorCode::resolutionFailed, location + " needs yup " + minimum->toString() + " or newer, and this is yup " YUP_CLI_VERSION, "update yup");

        wasChecked = true;
    }

    if (const auto known = documents.find (path); known != documents.end())
        return known->second;

    const auto text = readText (path);
    if (text.failed())
        return *text.error;

    var document;

    if (text.value->isNotEmpty())
        if (const auto parsed = JSON::parse (*text.value, document); parsed.failed())
            return makeError (CliErrorCode::resolutionFailed, path + " of " + location + " is not valid JSON: " + parsed.getErrorMessage());

    documents[path] = document;
    return document;
}

CliOutcome<String> CliIndex::readText (const String& path) const
{
    if (location.startsWith ("git+"))
        return makeError (CliErrorCode::resolutionFailed, "this version of yup can't read a registry that is a git repository: " + location);

    if (isHttp (location))
        return download (path);

    const auto folder = File::getCurrentWorkingDirectory().getChildFile (location.startsWith ("file://") ? location.substring (7) : location);

    if (! folder.isDirectory())
        return makeError (CliErrorCode::notFound, "there is no index in " + folder.getFullPathName());

    return folder.getChildFile (path).loadFileAsString();
}

CliOutcome<String> CliIndex::download (const String& path) const
{
    const auto base = location.endsWithChar ('/') ? location : location + "/";
    const auto address = base + path;

    const auto utf8 = base.toStdString();
    const auto cached = getCliHomeFolder().getChildFile ("cache/index").getChildFile (SHA256 (utf8.data(), utf8.size()).toHexString().substring (0, 16)).getChildFile (path);
    const auto tagFile = cached.getSiblingFile (cached.getFileName() + ".etag");
    const auto isCached = cached.existsAsFile();

    if (offline)
    {
        if (! isCached)
            return makeError (CliErrorCode::network, address + " is not in the cache and can't be read offline");

        return cached.loadFileAsString();
    }

    const CliStep step ("Reading " + address);
    int status = 0;
    StringPairArray responseHeaders;

    // What is cached is only downloaded again when the registry has another one
    const auto headers = isCached && tagFile.existsAsFile() ? "If-None-Match: " + tagFile.loadFileAsString().trim() : String();

    const auto stream = URL (address).createInputStream (URL::InputStreamOptions (URL::ParameterHandling::inAddress)
                                                             .withConnectionTimeoutMs (15000)
                                                             .withNumRedirectsToFollow (5)
                                                             .withStatusCode (&status)
                                                             .withResponseHeaders (&responseHeaders)
                                                             .withExtraHeaders (headers));

    if (stream != nullptr && status == 304)
        return cached.loadFileAsString();

    if (stream != nullptr && status == 404)
        return String();

    if (stream == nullptr || status != 200)
    {
        // What was read before is better than nothing when the registry can't be reached
        if (isCached)
            return cached.loadFileAsString();

        return makeError (CliErrorCode::network, "can't read " + address + (status != 0 ? ": the server answered " + String (status) : String()));
    }

    const auto text = stream->readEntireStreamAsString();

    if (cached.getParentDirectory().createDirectory().wasOk() && cached.replaceWithText (text, false, false, "\n"))
    {
        if (const auto tag = responseHeaders["ETag"]; tag.isNotEmpty())
            tagFile.replaceWithText (tag, false, false, "\n");
        else
            tagFile.deleteFile();
    }

    return text;
}
