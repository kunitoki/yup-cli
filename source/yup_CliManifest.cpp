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

#include "yup_CliManifest.h"
#include "yup_CliVersion.h"

#include <yup_yaml/yup_yaml.h>

#include <algorithm>

using namespace yup;

namespace
{

constexpr const char* lettersAndDigits = "abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789";

bool isLowercaseLetter (yup_wchar character)
{
    return character >= 'a' && character <= 'z';
}

bool isIdentifier (const String& text)
{
    return text.isNotEmpty() && text.removeCharacters ("_").containsOnly (lettersAndDigits) && ! CharacterFunctions::isDigit (text[0]);
}

bool isCamelCase (const String& text)
{
    return text.containsOnly (lettersAndDigits) && isLowercaseLetter (text[0]);
}

bool isLowercaseName (const String& text)
{
    return isIdentifier (text) && text == text.toLowerCase() && isLowercaseLetter (text[0]);
}

bool isNumber (const var& value)
{
    return value.isInt() || value.isInt64() || value.isDouble();
}

bool isScalar (const var& value)
{
    return value.isString() || value.isBool() || isNumber (value);
}

//==============================================================================

/** The properties of a mapping, or nullptr after telling that the value is not one. */
const NamedValueSet* getMapping (const var& value, const String& where, StringArray& problems)
{
    if (auto* object = value.getDynamicObject())
        return &object->getProperties();

    problems.add (where + " must be a mapping");
    return nullptr;
}

void checkKeys (const NamedValueSet& mapping, const StringArray& knownKeys, const String& where, StringArray& problems)
{
    for (const auto& property : mapping)
        if (! knownKeys.contains (property.name.toString()))
            problems.add ((where.isEmpty() ? String() : where + ".") + property.name.toString() + " is not a known key");
}

String readString (const NamedValueSet& mapping, const char* key, const String& where, StringArray& problems, bool isRequired = false)
{
    const auto* value = mapping.getVarPointer (key);

    if (value == nullptr || value->isVoid())
    {
        if (isRequired)
            problems.add (where + "." + key + " is missing");

        return {};
    }

    if (! value->isString())
    {
        problems.add (where + "." + key + (isScalar (*value) ? " must be a string: write it between quotes" : " must be a string"));
        return {};
    }

    return value->toString();
}

StringArray readList (const NamedValueSet& mapping, const char* key, const String& where, StringArray& problems)
{
    StringArray items;
    const auto* value = mapping.getVarPointer (key);

    if (value == nullptr || value->isVoid())
        return items;

    const auto* array = value->getArray();
    const auto isListOfStrings = array != nullptr && std::all_of (array->begin(), array->end(), [] (const var& item)
    {
        return item.isString();
    });

    if (! isListOfStrings)
    {
        problems.add (where + "." + key + " must be a list of strings");
        return items;
    }

    for (const auto& item : *array)
        items.add (item.toString());

    return items;
}

String readRange (const var& value, const String& where, StringArray& problems)
{
    if (isNumber (value))
    {
        problems.add (where + " is a number: write the range as a string, such as \"0.4\" or ^0.4");
        return {};
    }

    if (! value.isString())
    {
        problems.add (where + " must be a version range");
        return {};
    }

    const auto range = value.toString();

    if (! CliVersionRange::parse (range).has_value())
    {
        problems.add (where + ": '" + range + "' is not a version range");
        return {};
    }

    return range;
}

void readGitReference (const NamedValueSet& fields, const String& where, StringArray& problems, String& rev, String& tag, String& branch)
{
    rev = readString (fields, "rev", where, problems);
    tag = readString (fields, "tag", where, problems);
    branch = readString (fields, "branch", where, problems);

    if ((int) rev.isNotEmpty() + (int) tag.isNotEmpty() + (int) branch.isNotEmpty() > 1)
        problems.add (where + " takes only one of rev, tag and branch");
}

/** Checks that every item is one of the choices, and that none is there twice. */
void checkChoices (const StringArray& items, const StringArray& choices, const String& where, StringArray& problems)
{
    StringArray seen;

    for (const auto& item : items)
    {
        if (! choices.contains (item))
            problems.add (where + ": '" + item + "' is not one of " + choices.joinIntoString (", "));

        if (! seen.addIfNotAlreadyThere (item))
            problems.add (where + " has '" + item + "' twice");
    }
}

//==============================================================================

void checkProject (const var& value, StringArray& problems)
{
    const auto* fields = getMapping (value, "project", problems);
    if (fields == nullptr)
        return;

    checkKeys (*fields, { "name", "version", "description", "company", "bundleId", "url", "email" }, "project", problems);

    const auto name = readString (*fields, "name", "project", problems, true);
    if (name.isNotEmpty() && ! (isIdentifier (name) && name[0] != '_'))
        problems.add ("project.name must start with a letter and have only letters, digits and underscores");

    const auto version = readString (*fields, "version", "project", problems, true);
    if (version.isNotEmpty() && ! CliVersion::parse (version).has_value())
        problems.add ("project.version: '" + version + "' is not a MAJOR.MINOR.PATCH version");

    for (const auto* key : { "description", "company", "bundleId", "url", "email" })
        readString (*fields, key, "project", problems);
}

void checkSection (const var& value, const String& name, StringArray& problems)
{
    if (value.isVoid())
        return;

    const auto* fields = getMapping (value, name, problems);
    if (fields == nullptr)
        return;

    for (const auto& property : *fields)
    {
        const auto where = name + "." + property.name.toString();

        if (! isCamelCase (property.name.toString()))
            problems.add (where + " must be a camelCase key");

        const auto* items = property.value.getArray();
        const auto isValid = items != nullptr ? std::all_of (items->begin(), items->end(), isScalar) : isScalar (property.value);

        if (! isValid)
            problems.add (where + " must be a string, a number, a boolean or a list of those");
    }
}

void checkModule (const var& value, StringArray& problems)
{
    const auto* fields = getMapping (value, "module", problems);
    if (fields == nullptr)
        return;

    checkKeys (*fields, { "summary", "categories", "keywords", "platforms", "homepage", "repository", "documentation", "readme", "images", "cmake", "example" }, "module", problems);

    const auto summary = readString (*fields, "summary", "module", problems, true);
    if (summary.length() > 120)
        problems.add ("module.summary is longer than 120 characters");

    const auto categories = readList (*fields, "categories", "module", problems);
    checkChoices (categories, { "audio", "dsp", "midi", "plugins", "graphics", "gui", "widgets", "3d", "data", "network", "scripting", "ai", "platform", "utilities" }, "module.categories", problems);
    if (categories.isEmpty() || categories.size() > 3)
        problems.add ("module.categories needs one to three categories");

    if (readList (*fields, "keywords", "module", problems).size() > 10)
        problems.add ("module.keywords takes ten keywords at most");

    const auto platforms = readList (*fields, "platforms", "module", problems);
    checkChoices (platforms, { "mac", "ios", "windows", "linux", "android", "wasm" }, "module.platforms", problems);
    if (platforms.isEmpty())
        problems.add ("module.platforms needs at least one platform");

    for (const auto* key : { "homepage", "repository", "documentation", "readme" })
        readString (*fields, key, "module", problems);

    const auto cmake = readString (*fields, "cmake", "module", problems);
    const auto example = readString (*fields, "example", "module", problems);

    if (cmake.isNotEmpty() && (! cmake.endsWith (".cmake") || cmake.startsWith ("/") || cmake.startsWith (".") || cmake.containsChar ('\\')))
        problems.add ("module.cmake must be a .cmake file of the module folder, written with forward slashes");

    if (cmake.isNotEmpty() && example.isEmpty())
        problems.add ("module.example is missing: a module with cmake has a folder that uses it");

    if (const auto& images = (*fields)["images"]; ! images.isVoid())
    {
        if (const auto* imageFields = getMapping (images, "module.images", problems))
        {
            checkKeys (*imageFields, { "icon", "cover", "screenshots" }, "module.images", problems);
            readString (*imageFields, "icon", "module.images", problems);
            readString (*imageFields, "cover", "module.images", problems);

            if (readList (*imageFields, "screenshots", "module.images", problems).size() > 4)
                problems.add ("module.images.screenshots takes four images at most");
        }
    }
}

//==============================================================================

CliFramework readFramework (const var& value, bool isModule, StringArray& problems)
{
    CliFramework framework;

    if (value.isVoid())
    {
        problems.add ("yup is missing: it tells the framework to build with");
        return framework;
    }

    const auto* fields = getMapping (value, "yup", problems);
    if (fields == nullptr)
        return framework;

    const auto hasVersion = fields->contains ("version");
    const auto hasGit = fields->contains ("git");
    const auto hasPath = fields->contains ("path");

    if ((int) hasVersion + (int) hasGit + (int) hasPath != 1)
    {
        problems.add ("yup needs exactly one of version, git and path");
        return framework;
    }

    if (hasVersion)
    {
        checkKeys (*fields, { "version" }, "yup", problems);
        framework.kind = CliFramework::Kind::version;
        framework.range = readRange ((*fields)["version"], "yup.version", problems);
    }
    else if (hasGit)
    {
        checkKeys (*fields, { "git", "rev", "tag", "branch" }, "yup", problems);
        framework.kind = CliFramework::Kind::git;
        framework.git = readString (*fields, "git", "yup", problems, true);
        readGitReference (*fields, "yup", problems, framework.rev, framework.tag, framework.branch);
    }
    else
    {
        checkKeys (*fields, { "path" }, "yup", problems);
        framework.kind = CliFramework::Kind::path;
        framework.path = readString (*fields, "path", "yup", problems, true);
    }

    if (isModule && ! hasVersion)
        problems.add ("yup must be a version range in the manifest of a module: the releases it supports");

    return framework;
}

std::vector<CliDependency> readDependencies (const var& value, const String& where, StringArray& problems)
{
    std::vector<CliDependency> dependencies;

    if (value.isVoid())
        return dependencies;

    const auto* mapping = getMapping (value, where, problems);
    if (mapping == nullptr)
        return dependencies;

    for (const auto& property : *mapping)
    {
        CliDependency dependency;
        dependency.name = property.name.toString();

        const auto here = where + "." + dependency.name;
        const auto& source = property.value;

        if (! isIdentifier (dependency.name))
            problems.add (here + " is not the name of a module");

        if (source.isVoid())
        {
            dependency.kind = CliDependency::Kind::automatic;
        }
        else if (auto* object = source.getDynamicObject())
        {
            const auto& fields = object->getProperties();

            if (fields.contains ("git"))
            {
                checkKeys (fields, { "git", "rev", "tag", "branch", "subdir" }, here, problems);
                dependency.kind = CliDependency::Kind::git;
                dependency.git = readString (fields, "git", here, problems, true);
                dependency.subdir = readString (fields, "subdir", here, problems);
                readGitReference (fields, here, problems, dependency.rev, dependency.tag, dependency.branch);
            }
            else if (fields.contains ("path"))
            {
                checkKeys (fields, { "path" }, here, problems);
                dependency.kind = CliDependency::Kind::path;
                dependency.path = readString (fields, "path", here, problems, true);
            }
            else if (fields.contains ("version"))
            {
                checkKeys (fields, { "version", "registry" }, here, problems);
                dependency.kind = CliDependency::Kind::registry;
                dependency.range = readRange (fields["version"], here + ".version", problems);
                dependency.registry = readString (fields, "registry", here, problems);
            }
            else
            {
                problems.add (here + " needs one of version, git and path");
            }
        }
        else
        {
            dependency.kind = CliDependency::Kind::registry;
            dependency.range = readRange (source, here, problems);
        }

        dependencies.push_back (std::move (dependency));
    }

    return dependencies;
}

} // namespace

//==============================================================================

ResultValue<CliManifest> CliManifest::parse (const String& yamlText)
{
    var root;

    if (const auto result = YAML::parse (yamlText, root); result.failed())
        return makeResultValueFail (result.getErrorMessage());

    auto* object = root.getDynamicObject();
    if (object == nullptr)
        return makeResultValueFail ("the manifest must be a mapping");

    const auto& fields = object->getProperties();

    CliManifest manifest;
    StringArray problems;

    checkKeys (fields, { "manifest", "project", "module", "app", "plugin", "custom", "yup", "dependencies", "groups", "registries" }, {}, problems);

    if (const auto& version = fields["manifest"]; ! ((version.isInt() || version.isInt64()) && static_cast<int> (version) == 1))
        problems.add ("manifest must be 1, the version of the format");

    manifest.project = fields["project"];
    manifest.moduleInfo = fields["module"];
    manifest.app = fields["app"];
    manifest.plugin = fields["plugin"];
    manifest.custom = fields["custom"];

    const auto hasModule = ! manifest.moduleInfo.isVoid();

    if (manifest.project.isVoid() != hasModule)
        problems.add ("the manifest needs either project or module");

    if (! manifest.project.isVoid())
        checkProject (manifest.project, problems);

    if (hasModule)
        checkModule (manifest.moduleInfo, problems);

    for (const auto* section : { "app", "plugin", "custom" })
    {
        if (hasModule && ! fields[section].isVoid())
            problems.add (String (section) + " belongs to a project, not to a module");
        else
            checkSection (fields[section], section, problems);
    }

    manifest.framework = readFramework (fields["yup"], hasModule, problems);
    manifest.dependencies = readDependencies (fields["dependencies"], "dependencies", problems);

    if (const auto& groups = fields["groups"]; ! groups.isVoid())
    {
        if (const auto* mapping = getMapping (groups, "groups", problems))
        {
            for (const auto& property : *mapping)
            {
                const auto name = property.name.toString();

                if (! isLowercaseName (name))
                    problems.add ("groups." + name + " must be a lowercase name");

                manifest.groups.push_back ({ name, readDependencies (property.value, "groups." + name, problems) });
            }
        }
    }

    if (const auto& registries = fields["registries"]; ! registries.isVoid())
    {
        if (const auto* mapping = getMapping (registries, "registries", problems))
        {
            for (const auto& property : *mapping)
            {
                const auto url = readString (*mapping, property.name.toString().toRawUTF8(), "registries", problems, true);
                manifest.registries.set (property.name.toString(), url);
            }
        }
    }

    if (! problems.isEmpty())
        return makeResultValueFail (problems.joinIntoString ("\n"));

    return makeResultValueOk (std::move (manifest));
}
