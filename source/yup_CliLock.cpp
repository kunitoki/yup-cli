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

#include "yup_CliLock.h"

#include <algorithm>
#include <initializer_list>
#include <utility>

using namespace yup;

namespace
{

StringArray toStrings (const var& value)
{
    StringArray strings;

    if (const auto* items = value.getArray())
        for (const auto& item : *items)
            strings.add (item.toString());

    return strings;
}

/** Sets the properties that have a value, in the order given. */
void setTexts (DynamicObject& object, std::initializer_list<std::pair<const char*, const String*>> properties)
{
    for (const auto& [name, text] : properties)
        if (text->isNotEmpty())
            object.setProperty (name, *text);
}

/** Tells the properties of an object that lack a text. */
void requireTexts (const var& object, const String& where, std::initializer_list<const char*> names, StringArray& problems)
{
    for (const auto* name : names)
        if (! object[name].isString() || object[name].toString().isEmpty())
            problems.add (where + "." + name + " is missing");
}

} // namespace

//==============================================================================

ResultValue<CliLock> CliLock::parse (const String& jsonText)
{
    var root;

    if (const auto result = JSON::parse (jsonText, root); result.failed())
        return makeResultValueFail (result.getErrorMessage());

    if (root.getDynamicObject() == nullptr)
        return makeResultValueFail ("the lock must be an object");

    if (const auto& version = root["lockVersion"]; ! ((version.isInt() || version.isInt64()) && static_cast<int> (version) == 1))
        return makeResultValueFail ("lockVersion must be 1: the lock was written by a newer yup, or is not a lock");

    CliLock lock;
    StringArray problems;

    requireTexts (root, "lock", { "generator", "manifestHash" }, problems);

    lock.generator = root["generator"].toString();
    lock.manifestHash = root["manifestHash"].toString();
    lock.project = root["project"];
    lock.app = root["app"];
    lock.plugin = root["plugin"];
    lock.custom = root["custom"];

    const auto& framework = root["yup"];
    lock.framework.source = framework["source"].toString();
    lock.framework.version = framework["version"].toString();
    lock.framework.git = framework["git"].toString();
    lock.framework.reference = framework["ref"].toString();
    lock.framework.commit = framework["commit"].toString();
    lock.framework.path = framework["path"].toString();

    if (lock.framework.source == "git")
        requireTexts (framework, "yup", { "version", "git", "commit" }, problems);
    else if (lock.framework.source == "path")
        requireTexts (framework, "yup", { "version", "path" }, problems);
    else
        problems.add ("yup.source must be git or path");

    lock.dependencies = toStrings (root["dependencies"]);

    if (auto* groups = root["groups"].getDynamicObject())
        for (const auto& group : groups->getProperties())
            lock.groups.push_back ({ group.name.toString(), toStrings (group.value) });

    if (const auto* packages = root["packages"].getArray())
    {
        for (const auto& item : *packages)
        {
            CliLockPackage package;
            package.name = item["name"].toString();
            package.vendor = item["vendor"].toString();
            package.version = item["version"].toString();
            package.source = item["source"].toString();
            package.registry = item["registry"].toString();
            package.git = item["git"].toString();
            package.reference = item["ref"].toString();
            package.commit = item["commit"].toString();
            package.subdir = item["subdir"].toString();
            package.treeHash = item["treeHash"].toString();
            package.cmake = item["cmake"].toString();
            package.path = item["path"].toString();
            package.dependencies = toStrings (item["dependencies"]);

            const auto where = "packages." + (package.name.isNotEmpty() ? package.name : String ("?"));
            requireTexts (item, where, { "name", "vendor", "version" }, problems);

            if (package.source == "registry")
                requireTexts (item, where, { "registry", "git", "commit", "subdir", "treeHash" }, problems);
            else if (package.source == "git")
                requireTexts (item, where, { "git", "commit", "subdir", "treeHash" }, problems);
            else if (package.source == "path")
                requireTexts (item, where, { "path" }, problems);
            else
                problems.add (where + ".source must be registry, git or path");

            lock.packages.push_back (std::move (package));
        }
    }
    else
    {
        problems.add ("lock.packages is missing");
    }

    if (! problems.isEmpty())
        return makeResultValueFail (problems.joinIntoString ("\n"));

    return makeResultValueOk (std::move (lock));
}

//==============================================================================

String CliLock::toString() const
{
    DynamicObject::Ptr root = new DynamicObject();
    root->setProperty ("lockVersion", 1);
    root->setProperty ("generator", generator);
    root->setProperty ("manifestHash", manifestHash);

    for (const auto& [name, section] : { std::pair { "project", &project }, std::pair { "app", &app }, std::pair { "plugin", &plugin }, std::pair { "custom", &custom } })
        if (section->isObject())
            root->setProperty (name, *section);

    DynamicObject::Ptr frameworkObject = new DynamicObject();
    setTexts (*frameworkObject, { { "source", &framework.source }, { "version", &framework.version }, { "git", &framework.git }, { "ref", &framework.reference }, { "commit", &framework.commit }, { "path", &framework.path } });
    root->setProperty ("yup", var (frameworkObject.get()));

    root->setProperty ("dependencies", var (dependencies));

    DynamicObject::Ptr groupsObject = new DynamicObject();
    for (const auto& group : groups)
        groupsObject->setProperty (group.name, var (group.dependencies));

    root->setProperty ("groups", var (groupsObject.get()));

    auto sortedPackages = packages;
    std::sort (sortedPackages.begin(), sortedPackages.end(), [] (const CliLockPackage& first, const CliLockPackage& second)
    {
        return first.name.compare (second.name) < 0;
    });

    Array<var> packageObjects;

    for (const auto& package : sortedPackages)
    {
        auto sortedDependencies = package.dependencies;
        sortedDependencies.sort (false);

        DynamicObject::Ptr object = new DynamicObject();
        setTexts (*object, { { "name", &package.name }, { "vendor", &package.vendor }, { "version", &package.version }, { "source", &package.source }, { "registry", &package.registry }, { "git", &package.git }, { "ref", &package.reference }, { "commit", &package.commit }, { "subdir", &package.subdir }, { "treeHash", &package.treeHash }, { "cmake", &package.cmake }, { "path", &package.path } });
        object->setProperty ("dependencies", var (sortedDependencies));

        packageObjects.add (var (object.get()));
    }

    root->setProperty ("packages", packageObjects);

    // The JSON writer ends its lines as Windows does: a lock has the same bytes everywhere
    return JSON::toString (var (root.get()), JSON::FormatOptions().withSpacing (JSON::Spacing::multiLine)).replace ("\r\n", "\n") + "\n";
}
