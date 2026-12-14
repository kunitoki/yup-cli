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

#include "yup_CliRegistry.h"
#include "yup_CliFields.h"
#include "yup_CliGit.h"
#include "yup_CliModuleCheck.h"
#include "yup_CliVersion.h"

#include <yup_yaml/yup_yaml.h>

#include <algorithm>

using namespace yup;

namespace
{

constexpr const char* lowercaseLettersAndDigits = "abcdefghijklmnopqrstuvwxyz0123456789";

/** A GitHub login: up to 39 letters, digits and hyphens, with no hyphen at its ends. */
bool isLogin (const String& text)
{
    return text.isNotEmpty() && text.length() <= 39 && text.containsOnly (String (lowercaseLettersAndDigits) + "ABCDEFGHIJKLMNOPQRSTUVWXYZ-")
        && ! text.startsWithChar ('-') && ! text.endsWithChar ('-');
}

/** A module name is a vendor id, then words of lowercase letters and digits after underscores: 64 characters at most. */
bool isModuleName (const String& text)
{
    auto words = StringArray::fromTokens (text, "_", {});
    const auto vendor = words[0];
    words.remove (0);

    return text.length() <= 64 && isCliVendorId (vendor) && ! words.isEmpty() && std::all_of (words.begin(), words.end(), [] (const String& word)
    {
        return word.isNotEmpty() && word.containsOnly (lowercaseLettersAndDigits);
    });
}

Array<File> findSorted (const File& folder, int whatToLookFor, const String& pattern = "*")
{
    auto files = folder.findChildFiles (whatToLookFor, false, pattern);

    std::sort (files.begin(), files.end(), [] (const File& first, const File& second)
    {
        return first.getFileName().compare (second.getFileName()) < 0;
    });

    return files;
}

/** Reads a YAML file that is a mapping, or tells why it can't. */
var readMapping (const File& file, StringArray& problems)
{
    var root;

    if (const auto parsed = YAML::parse (file.loadFileAsString(), root); parsed.failed())
        problems.add ("is not valid YAML: " + parsed.getErrorMessage());
    else if (root.getDynamicObject() == nullptr)
        problems.add ("must be a mapping");

    return root;
}

void checkLogins (const StringArray& logins, const String& where, StringArray& problems)
{
    StringArray seen;

    for (const auto& login : logins)
    {
        if (! isLogin (login))
            problems.add (where + ": '" + login + "' is not a GitHub login");

        if (! seen.addIfNotAlreadyThere (login))
            problems.add (where + " has '" + login + "' twice");
    }
}

/** The width and the height of a PNG, or zeros. */
std::pair<int, int> readPngSize (const File& file)
{
    MemoryBlock bytes;
    FileInputStream stream (file);

    if (! stream.openedOk() || stream.readIntoMemoryBlock (bytes, 24) != 24 || std::memcmp (bytes.getData(), "\x89PNG\r\n\x1a\n", 8) != 0)
        return {};

    const auto* data = static_cast<const uint8*> (bytes.getData());
    return { static_cast<int> (ByteOrder::bigEndianInt (data + 16)), static_cast<int> (ByteOrder::bigEndianInt (data + 20)) };
}

void checkImage (const File& folder, const String& path, bool isIcon, const String& where, StringArray& problems)
{
    const auto file = folder.getChildFile (path);
    const auto name = path.fromFirstOccurrenceOf ("images/", false, false);
    const auto isPng = path.endsWith (".png");
    const auto maxSize = isIcon ? 256 : 512;

    if (! path.startsWith ("images/") || name.isEmpty() || name.containsChar ('/') || ! (isPng || (! isIcon && path.endsWith (".jpg"))))
        problems.add (where + " must be " + (isIcon ? "a .png" : "a .png or a .jpg") + " file of images/");
    else if (! file.existsAsFile())
        problems.add (where + ": " + path + " does not exist");
    else if (file.getSize() > maxSize * 1024)
        problems.add (where + ": " + path + " is over " + String (maxSize) + " KB");
    else if (const auto [width, height] = readPngSize (file); isIcon && (width != height || width < 256))
        problems.add (where + ": " + path + " must be a square PNG of 256 pixels or more");
}

//==============================================================================

CliRegistryVendor readVendor (const File& file, StringArray& problems)
{
    CliRegistryVendor vendor;
    vendor.id = file.getFileNameWithoutExtension();

    if (! isCliVendorId (vendor.id))
        problems.add ("the name of the file must be a vendor id: two to 32 lowercase letters and digits, starting with a letter");

    if (vendor.id == "yup")
        problems.add ("the vendor yup is reserved");

    const auto root = readMapping (file, problems);
    const auto* fields = root.getDynamicObject() != nullptr ? &root.getDynamicObject()->getProperties() : nullptr;

    if (fields == nullptr)
        return vendor;

    checkKeys (*fields, { "name", "url", "owners" }, {}, problems);
    vendor.name = readString (*fields, "name", {}, problems, true);
    vendor.url = readString (*fields, "url", {}, problems);
    vendor.owners = readList (*fields, "owners", {}, problems);
    checkLogins (vendor.owners, "owners", problems);

    if (vendor.owners.isEmpty())
        problems.add ("owners needs at least one GitHub login");

    return vendor;
}

CliRegistryModule readModule (const File& folder, StringArray& problems)
{
    CliRegistryModule entry;
    entry.name = folder.getFileName();
    entry.vendor = entry.name.upToFirstOccurrenceOf ("_", false, false);
    entry.hasReadme = folder.getChildFile ("README.md").existsAsFile();

    if (! isModuleName (entry.name))
        problems.add ("the name of the folder must be a module name: the vendor id, then words of lowercase letters and digits after underscores");

    const auto file = folder.getChildFile ("module.yaml");

    if (! file.existsAsFile())
    {
        problems.add ("there is no module.yaml");
        return entry;
    }

    const auto root = readMapping (file, problems);
    const auto* fields = root.getDynamicObject() != nullptr ? &root.getDynamicObject()->getProperties() : nullptr;

    if (fields == nullptr)
        return entry;

    checkKeys (*fields, { "name", "summary", "categories", "keywords", "homepage", "repository", "documentation", "maintainers", "images", "deprecated" }, {}, problems);

    if (readString (*fields, "name", {}, problems, true) != entry.name)
        problems.add ("name must be the name of the folder");

    entry.summary = readString (*fields, "summary", {}, problems, true);
    if (entry.summary.length() > 120)
        problems.add ("summary is longer than 120 characters");

    entry.categories = readList (*fields, "categories", {}, problems);
    checkChoices (entry.categories, { "audio", "dsp", "midi", "plugins", "graphics", "gui", "widgets", "3d", "data", "network", "scripting", "ai", "platform", "utilities" }, "categories", problems);
    if (entry.categories.isEmpty() || entry.categories.size() > 3)
        problems.add ("categories needs one to three categories");

    entry.keywords = readList (*fields, "keywords", {}, problems);
    if (entry.keywords.size() > 10)
        problems.add ("keywords takes ten keywords at most");

    entry.homepage = readString (*fields, "homepage", {}, problems);
    entry.repository = readString (*fields, "repository", {}, problems);
    entry.documentation = readString (*fields, "documentation", {}, problems);
    entry.deprecated = readString (*fields, "deprecated", {}, problems);
    entry.maintainers = readList (*fields, "maintainers", {}, problems);
    checkLogins (entry.maintainers, "maintainers", problems);

    if (const auto* value = fields->getVarPointer ("images"); value != nullptr && ! value->isVoid())
    {
        if (const auto* images = getMapping (*value, "images", problems))
        {
            checkKeys (*images, { "icon", "cover", "screenshots" }, "images", problems);
            entry.icon = readString (*images, "icon", "images", problems);
            entry.cover = readString (*images, "cover", "images", problems);
            entry.screenshots = readList (*images, "screenshots", "images", problems);

            if (entry.icon.isNotEmpty())
                checkImage (folder, entry.icon, true, "images.icon", problems);

            if (entry.cover.isNotEmpty())
                checkImage (folder, entry.cover, false, "images.cover", problems);

            for (const auto& screenshot : entry.screenshots)
                checkImage (folder, screenshot, false, "images.screenshots", problems);

            if (entry.screenshots.size() > 4)
                problems.add ("images.screenshots takes four screenshots at most");
        }
    }

    return entry;
}

} // namespace

//==============================================================================

CliRegistryVersion CliRegistry::parseVersion (const String& yamlText, StringArray& problems)
{
    CliRegistryVersion version;
    var root;

    if (const auto parsed = YAML::parse (yamlText, root); parsed.failed())
    {
        problems.add ("is not valid YAML: " + parsed.getErrorMessage());
        return version;
    }

    const auto* fields = getMapping (root, "the file", problems);
    if (fields == nullptr)
        return version;

    checkKeys (*fields, { "version", "source", "treeHash", "license", "yup", "dependencies", "platforms", "cmake", "example", "yanked" }, {}, problems);

    version.version = readString (*fields, "version", {}, problems, true);
    if (version.version.isNotEmpty() && ! CliVersion::parse (version.version).has_value())
        problems.add ("version: '" + version.version + "' is not MAJOR.MINOR.PATCH");

    if (const auto* source = getMapping ((*fields)["source"], "source", problems))
    {
        version.isHosted = static_cast<bool> ((*source)["hosted"]);
        checkKeys (*source, version.isHosted ? StringArray { "hosted" } : StringArray { "git", "commit", "subdir" }, "source", problems);

        if (! version.isHosted)
        {
            version.git = readString (*source, "git", "source", problems, true);
            version.commit = readString (*source, "commit", "source", problems, true);
            version.subdir = readString (*source, "subdir", "source", problems, true);

            if (version.git.isNotEmpty() && ! version.git.startsWith ("https://"))
                problems.add ("source.git must be an https:// URL anyone can fetch");

            if (version.commit.isNotEmpty() && ! isCliGitCommit (version.commit))
                problems.add ("source.commit must be a full commit: 40 lowercase hex digits");

            if (version.subdir.startsWith ("/") || version.subdir.containsChar ('\\') || ("/" + version.subdir + "/").contains ("/../"))
                problems.add ("source.subdir must be a folder of the repository, written with forward slashes");
        }
    }

    version.treeHash = readString (*fields, "treeHash", {}, problems, true);
    if (version.treeHash.isNotEmpty() && ! (version.treeHash.startsWith ("sha256-") && version.treeHash.length() == 71 && version.treeHash.substring (7).containsOnly ("0123456789abcdef")))
        problems.add ("treeHash must be sha256- and 64 lowercase hex digits");

    version.license = readString (*fields, "license", {}, problems, true);
    if (version.license.isNotEmpty() && ! isCliSpdxExpression (version.license))
        problems.add ("license: '" + version.license + "' is not an SPDX expression, such as MIT or Apache-2.0 OR MIT");

    if (const auto* range = fields->getVarPointer ("yup"); range == nullptr || range->isVoid())
        problems.add ("yup is missing");
    else
        version.frameworkRange = readRange (*range, "yup", problems);

    version.dependencies = CliManifest::parseDependencies ((*fields)["dependencies"], "dependencies", problems);

    for (const auto& dependency : version.dependencies)
        if (dependency.kind == CliDependency::Kind::git || dependency.kind == CliDependency::Kind::path || dependency.registry.isNotEmpty())
            problems.add ("dependencies." + dependency.name + " must be a module of the framework, or of this registry with a range");

    version.platforms = readList (*fields, "platforms", {}, problems);
    checkChoices (version.platforms, { "mac", "ios", "windows", "linux", "android", "wasm" }, "platforms", problems);
    if (version.platforms.isEmpty())
        problems.add ("platforms needs at least one platform");

    version.cmake = readString (*fields, "cmake", {}, problems);
    version.example = readString (*fields, "example", {}, problems);
    version.yanked = readString (*fields, "yanked", {}, problems);

    if (version.cmake.isNotEmpty() && (! version.cmake.endsWith (".cmake") || version.cmake.startsWith ("/") || version.cmake.startsWith (".") || version.cmake.containsChar ('\\')))
        problems.add ("cmake must be a .cmake file of the module folder, written with forward slashes");

    if (version.cmake.isNotEmpty() && version.example.isEmpty())
        problems.add ("example is missing: a module with a CMake file has an example that uses it");

    return version;
}

const CliRegistryVersion* CliRegistryModule::findLatest() const
{
    for (const auto& version : versions)
        if (version.yanked.isEmpty() && ! version.version.containsChar ('-'))
            return &version;

    return nullptr;
}

const CliRegistryVersion* CliRegistryModule::findVersion (const String& wanted) const
{
    for (const auto& version : versions)
        if (version.version == wanted)
            return &version;

    return nullptr;
}

const CliRegistryVendor* CliRegistry::findVendor (const String& id) const
{
    for (const auto& vendor : vendors)
        if (vendor.id == id)
            return &vendor;

    return nullptr;
}

const CliRegistryModule* CliRegistry::findModule (const String& name) const
{
    for (const auto& entry : modules)
        if (entry.name == name)
            return &entry;

    return nullptr;
}

//==============================================================================

CliRegistry CliRegistry::read (const File& root)
{
    CliRegistry registry;
    registry.root = root;

    const auto vendorsFolder = root.getChildFile ("registry/vendors");
    const auto modulesFolder = root.getChildFile ("registry/modules");

    if (! vendorsFolder.isDirectory() || ! modulesFolder.isDirectory())
    {
        registry.problems.add (root.getFullPathName() + " is not a registry: it has no registry/vendors and registry/modules");
        return registry;
    }

    // What is wrong in a file is told with the path of the file
    const auto report = [&registry, &root] (const File& file, const StringArray& found)
    {
        for (const auto& problem : found)
            registry.problems.add (file.getRelativePathFrom (root).replaceCharacter ('\\', '/') + ": " + problem.trimCharactersAtStart ("."));
    };

    for (const auto& file : findSorted (vendorsFolder, File::findFiles, "*.yaml"))
    {
        StringArray found;
        registry.vendors.push_back (readVendor (file, found));
        report (file, found);
    }

    for (const auto& folder : findSorted (modulesFolder, File::findDirectories))
    {
        StringArray found;
        auto entry = readModule (folder, found);

        if (registry.findVendor (entry.vendor) == nullptr)
            found.add ("there is no vendor " + entry.vendor + ": registry/vendors/" + entry.vendor + ".yaml claims the names starting with " + entry.vendor + "_");

        report (folder.getChildFile ("module.yaml"), found);

        for (const auto& file : findSorted (folder.getChildFile ("versions"), File::findFiles, "*.yaml"))
        {
            StringArray versionProblems;
            auto version = parseVersion (file.loadFileAsString(), versionProblems);

            if (version.version != file.getFileNameWithoutExtension())
                versionProblems.add ("version must be the name of the file");

            if (version.isHosted && ! root.getChildFile ("hosted").getChildFile (entry.name).isDirectory())
                versionProblems.add ("the sources are hosted, and there is no hosted/" + entry.name);

            report (file, versionProblems);

            if (CliVersion::parse (version.version).has_value())
                entry.versions.push_back (std::move (version));
        }

        std::sort (entry.versions.begin(), entry.versions.end(), [] (const CliRegistryVersion& first, const CliRegistryVersion& second)
        {
            return *CliVersion::parse (second.version) < *CliVersion::parse (first.version);
        });

        if (entry.versions.empty())
            report (folder, { "the module has no version" });

        registry.modules.push_back (std::move (entry));
    }

    for (const auto& folder : findSorted (root.getChildFile ("hosted"), File::findDirectories))
        if (registry.findModule (folder.getFileName()) == nullptr)
            report (folder, { "there is no module " + folder.getFileName() + " in registry/modules" });

    // What a version needs of the registry is there, in its range
    for (const auto& entry : registry.modules)
    {
        for (const auto& version : entry.versions)
        {
            StringArray found;

            for (const auto& dependency : version.dependencies)
            {
                const auto* needed = registry.findModule (dependency.name);
                const auto range = CliVersionRange::parse (dependency.range.isEmpty() ? String ("*") : dependency.range);

                if (dependency.name == entry.name)
                    found.add ("dependencies." + dependency.name + ": a module does not depend on itself");
                else if (needed != nullptr && range.has_value() && std::none_of (needed->versions.begin(), needed->versions.end(), [&range] (const CliRegistryVersion& other)
                {
                    return range->matches (*CliVersion::parse (other.version));
                }))
                    found.add ("dependencies." + dependency.name + ": no version of " + dependency.name + " is in the range " + dependency.range);
            }

            report (modulesFolder.getChildFile (entry.name).getChildFile ("versions").getChildFile (version.version + ".yaml"), found);
        }
    }

    return registry;
}
