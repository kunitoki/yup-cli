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

#include "yup_CliCommand.h"
#include "yup_CliModuleDeclaration.h"
#include "yup_CliProject.h"

#include <yup_yaml/yup_yaml.h>

#include <algorithm>

using namespace yup;

namespace
{

/** Sets the properties that have a text. */
void setTexts (DynamicObject& object, std::initializer_list<std::pair<const char*, String>> properties)
{
    for (const auto& [name, text] : properties)
        if (text.isNotEmpty())
            object.setProperty (name, text);
}

var describeFramework (const CliLockFramework& framework)
{
    DynamicObject::Ptr object = new DynamicObject();
    setTexts (*object, { { "source", framework.source }, { "version", framework.version }, { "git", framework.git }, { "ref", framework.reference }, { "commit", framework.commit }, { "path", framework.path } });
    return var (object.get());
}

var describePackages (const CliLock& lock)
{
    Array<var> packages;

    for (const auto& package : lock.packages)
    {
        DynamicObject::Ptr object = new DynamicObject();
        setTexts (*object, { { "name", package.name }, { "vendor", package.vendor }, { "version", package.version }, { "source", package.source }, { "registry", package.registry }, { "git", package.git }, { "ref", package.reference }, { "commit", package.commit }, { "subdir", package.subdir }, { "path", package.path }, { "treeHash", package.treeHash }, { "cmake", package.cmake } });
        object->setProperty ("dependencies", package.dependencies);
        packages.add (var (object.get()));
    }

    return packages;
}

/** Where a pinned thing comes from, in a few words: "git 0123456" or "path ../module". */
String describeSource (const String& source, const String& commit, const String& path)
{
    return source == "path" ? "path " + path : source + " " + commit.substring (0, 7);
}

const CliLockPackage* findPackage (const CliLock& lock, const String& name)
{
    for (const auto& package : lock.packages)
        if (package.name == name)
            return &package;

    return nullptr;
}

/** A value of a manifest as one line of text: the items of a list are separated by spaces. */
String toText (const var& value)
{
    if (const auto* items = value.getArray())
    {
        StringArray texts;
        for (const auto& item : *items)
            texts.add (toText (item));

        return texts.joinIntoString (" ");
    }

    if (value.isBool())
        return static_cast<bool> (value) ? "true" : "false";

    return value.toString();
}

/** Refuses the arguments a command doesn't take. */
std::optional<CliError> refuseArguments (const CliContext& context, const char* command)
{
    if (context.arguments.size() == 0)
        return std::nullopt;

    return CliError { CliErrorCode::usage, "unexpected argument '" + context.arguments[0].text + "'", "run 'yup help " + String (command) + "'", {} };
}

//==============================================================================

CliResult runSync (const CliContext& context)
{
    auto arguments = context.arguments;

    CliSyncOptions options;
    options.isLocked = arguments.removeOptionIfFound ("--locked");
    options.isDryRun = arguments.removeOptionIfFound ("--dry-run");
    options.isOffline = context.options.offline;

    if (const auto error = refuseArguments ({ context.options, arguments }, "sync"))
        return CliResult::fail (*error);

    const auto root = findCliProjectRoot();
    if (root.failed())
        return CliResult::fail (*root.error);

    const auto report = syncCliProject (*root.value, options);
    if (report.failed())
        return CliResult::fail (*report.error);

    const auto& lock = report.value->lock;

    String text;

    if (report.value->lockChanged)
        text << (options.isDryRun ? "Would lock YUP " : "Locked YUP ") << lock.framework.version
             << " and " << String (lock.packages.size()) << (lock.packages.size() == 1 ? " package" : " packages");
    else
        text << "yup.lock is up to date";

    if (! report.value->fetched.isEmpty())
        text << "\nFetched " << report.value->fetched.joinIntoString (", ");

    return withCliSyncWarnings (CliResult::ok (makeCliObject ({ { "root", root.value->getFullPathName() },
                                                                { "lockChanged", report.value->lockChanged },
                                                                { "fetched", report.value->fetched },
                                                                { "framework", describeFramework (lock.framework) },
                                                                { "dependencies", lock.dependencies },
                                                                { "packages", describePackages (lock) } }),
                                               text),
                                *report.value);
}

//==============================================================================

CliResult runList (const CliContext& context)
{
    if (const auto error = refuseArguments (context, "list"))
        return CliResult::fail (*error);

    const auto root = findCliProjectRoot();
    if (root.failed())
        return CliResult::fail (*root.error);

    const auto lock = readCliProjectLock (*root.value);
    if (lock.failed())
        return CliResult::fail (*lock.error);

    int width = 3;
    for (const auto& package : lock.value->packages)
        width = jmax (width, package.name.length());

    const auto& framework = lock.value->framework;

    String text;
    text << String ("yup").paddedRight (' ', width + 2) << framework.version.paddedRight (' ', 10)
         << describeSource (framework.source, framework.commit, framework.path);

    for (const auto& package : lock.value->packages)
        text << "\n"
             << package.name.paddedRight (' ', width + 2) << package.version.paddedRight (' ', 10)
             << describeSource (package.source, package.commit, package.path)
             << (package.cmake.isNotEmpty() ? "  cmake" : "");

    return CliResult::ok (makeCliObject ({ { "framework", describeFramework (framework) },
                                           { "dependencies", lock.value->dependencies },
                                           { "packages", describePackages (*lock.value) } }),
                          text);
}

//==============================================================================
/** Writes the dependencies of a project or of a package as a tree, in text and as objects. */
var describeTree (const CliLock& lock, const StringArray& names, const String& indent, StringArray ancestors, String& text)
{
    Array<var> nodes;

    for (int i = 0; i < names.size(); ++i)
    {
        const auto& name = names[i];
        const auto isLast = i == names.size() - 1;
        const auto* package = findPackage (lock, name);

        text << "\n"
             << indent << (isLast ? "`-- " : "|-- ") << name << " "
             << (package != nullptr ? package->version : "(YUP " + lock.framework.version + ")");

        DynamicObject::Ptr node = new DynamicObject();
        node->setProperty ("name", name);
        node->setProperty ("version", package != nullptr ? package->version : lock.framework.version);
        node->setProperty ("isFramework", package == nullptr);

        // A package that depends on itself through others is told once
        if (package != nullptr && ! ancestors.contains (name))
        {
            auto path = ancestors;
            path.add (name);
            node->setProperty ("dependencies", describeTree (lock, package->dependencies, indent + (isLast ? "    " : "|   "), path, text));
        }

        nodes.add (var (node.get()));
    }

    return nodes;
}

CliResult runTree (const CliContext& context)
{
    if (const auto error = refuseArguments (context, "tree"))
        return CliResult::fail (*error);

    const auto root = findCliProjectRoot();
    if (root.failed())
        return CliResult::fail (*root.error);

    const auto lock = readCliProjectLock (*root.value);
    if (lock.failed())
        return CliResult::fail (*lock.error);

    auto names = lock.value->dependencies;
    for (const auto& group : lock.value->groups)
        for (const auto& name : group.dependencies)
            names.addIfNotAlreadyThere (name);

    auto text = lock.value->project["name"].toString() + " " + lock.value->project["version"].toString();
    const auto tree = describeTree (*lock.value, names, {}, {}, text);

    return CliResult::ok (makeCliObject ({ { "name", lock.value->project["name"] },
                                           { "version", lock.value->project["version"] },
                                           { "dependencies", tree } }),
                          text);
}

//==============================================================================
/** A name between the quotes of the DOT language. */
String quoteDot (const String& text)
{
    return "\"" + text.replace ("\\", "\\\\").replace ("\"", "\\\"") + "\"";
}

/** The label of a node that has a version: the name, and the version on the line below. */
String labelDot (const String& name, const String& version)
{
    return " [label=" + quoteDot (name).dropLastCharacters (1) + "\\n" + quoteDot (version).substring (1);
}

/** What a module of the framework depends on, when the checkout of the framework is there and has the module. */
StringArray readFrameworkDependencies (const File& framework, const String& name)
{
    for (const auto* group : { "modules", "thirdparty" })
    {
        const auto header = framework.getChildFile (group).getChildFile (name).getChildFile (name + ".h");

        if (const auto declaration = CliModuleDeclaration::parse (header.loadFileAsString()); header.existsAsFile() && declaration.wasOk())
            return declaration.getReference().getDependencies();
    }

    return {};
}

CliResult runGraph (const CliContext& context)
{
    auto arguments = context.arguments;
    const auto writesFile = arguments.containsOption ("--output");
    const auto output = writesFile ? arguments.removeValueForOption ("--output").value_or (String()) : String();

    if (writesFile && output.isEmpty())
        return CliResult::fail (CliErrorCode::usage, "--output takes a file");

    if (const auto error = refuseArguments ({ context.options, arguments }, "graph"))
        return CliResult::fail (*error);

    const auto root = findCliProjectRoot();
    if (root.failed())
        return CliResult::fail (*root.error);

    const auto lock = readCliProjectLock (*root.value);
    if (lock.failed())
        return CliResult::fail (*lock.error);

    const auto& framework = lock.value->framework;
    const auto frameworkFolder = root.value->getChildFile (framework.source == "path" ? framework.path : String (".yup/yup"));
    const auto projectName = lock.value->project["name"].toString();
    const auto projectVersion = lock.value->project["version"].toString();

    Array<var> nodes, edges;
    String packageLines, frameworkLines, edgeLines;
    StringArray modules;

    const auto addNode = [&nodes] (const String& name, const String& version, const char* kind)
    {
        nodes.add (makeCliObject ({ { "name", name }, { "version", version }, { "kind", kind } }));
    };

    const auto addEdge = [&] (const String& from, const String& to, const String& group)
    {
        DynamicObject::Ptr edge = new DynamicObject();
        setTexts (*edge, { { "from", from }, { "to", to }, { "group", group } });
        edges.add (var (edge.get()));

        edgeLines << "  " << quoteDot (from) << " -> " << quoteDot (to)
                  << (group.isNotEmpty() ? " [style=dashed, label=" + quoteDot (group) + "]" : String()) << ";\n";

        modules.addIfNotAlreadyThere (to);
    };

    addNode (projectName, projectVersion, "project");

    for (const auto& name : lock.value->dependencies)
        addEdge (projectName, name, {});

    for (const auto& group : lock.value->groups)
        for (const auto& name : group.dependencies)
            if (! lock.value->dependencies.contains (name))
                addEdge (projectName, name, group.name);

    // The list grows while it is walked: every module is told once, with what it depends on
    for (int i = 0; i < modules.size(); ++i)
    {
        const auto name = modules[i];
        const auto* package = findPackage (*lock.value, name);

        if (package != nullptr)
            packageLines << "  " << quoteDot (name) << labelDot (name, package->version) << "];\n";
        else
            frameworkLines << "    " << quoteDot (name) << ";\n";

        addNode (name, package != nullptr ? package->version : framework.version, package != nullptr ? "package" : "framework");

        for (const auto& dependency : package != nullptr ? package->dependencies : readFrameworkDependencies (frameworkFolder, name))
            addEdge (name, dependency, {});
    }

    String dot;
    dot << "digraph " << quoteDot (projectName) << " {\n"
        << "  rankdir=LR;\n"
        << "  node [shape=box, style=rounded, fontname=\"Helvetica\"];\n"
        << "  edge [fontname=\"Helvetica\", fontsize=10];\n\n"
        << "  " << quoteDot (projectName) << labelDot (projectName, projectVersion) << ", style=\"rounded,bold\"];\n"
        << packageLines;

    if (frameworkLines.isNotEmpty())
        dot << "\n  subgraph cluster_yup {\n    label=" << quoteDot ("YUP " + framework.version) << ";\n    fontname=\"Helvetica\";\n    style=dashed;\n"
            << frameworkLines << "  }\n";

    dot << (edgeLines.isNotEmpty() ? "\n" : "") << edgeLines << "}";

    DynamicObject::Ptr data = new DynamicObject();
    data->setProperty ("name", projectName);
    data->setProperty ("version", projectVersion);
    data->setProperty ("nodes", nodes);
    data->setProperty ("edges", edges);
    data->setProperty ("dot", dot + "\n");

    auto text = dot;

    if (writesFile)
    {
        const auto file = File::getCurrentWorkingDirectory().getChildFile (output);

        if (! file.getParentDirectory().createDirectory().wasOk() || ! file.replaceWithText (dot + "\n", false, false, "\n"))
            return CliResult::fail (CliErrorCode::internal, "can't write " + file.getFullPathName());

        data->setProperty ("output", file.getFullPathName());
        text = "Wrote the graph of " + String (modules.size()) + (modules.size() == 1 ? " module to " : " modules to ") + file.getFullPathName();
    }

    auto result = CliResult::ok (var (data.get()), text);

    if (frameworkLines.isNotEmpty() && ! frameworkFolder.isDirectory())
        result.warn ("framework_missing", "the framework is not fetched, so the graph stops at its modules: run yup sync to see what they depend on");

    return result;
}

//==============================================================================

CliResult runMetadata (const CliContext& context)
{
    if (const auto error = refuseArguments (context, "metadata"))
        return CliResult::fail (*error);

    const auto root = findCliProjectRoot();
    if (root.failed())
        return CliResult::fail (*root.error);

    const auto manifest = readCliProjectManifest (*root.value);
    if (manifest.failed())
        return CliResult::fail (*manifest.error);

    const auto lockFile = root.value->getChildFile ("yup.lock");
    const auto lock = readCliProjectLock (*root.value);

    if (lock.failed() && lockFile.existsAsFile())
        return CliResult::fail (*lock.error);

    const auto isLockCurrent = ! lock.failed() && isCliProjectLockCurrent (*root.value, *lock.value);

    DynamicObject::Ptr data = new DynamicObject();
    data->setProperty ("root", root.value->getFullPathName());
    data->setProperty ("manifest", root.value->getChildFile ("yup.yaml").getFullPathName());
    data->setProperty ("lock", lockFile.getFullPathName());
    data->setProperty ("store", root.value->getChildFile (".yup").getFullPathName());
    data->setProperty ("isLocked", ! lock.failed());
    data->setProperty ("isLockCurrent", isLockCurrent);

    for (const auto& [name, section] : { std::pair { "project", &manifest.value->project }, std::pair { "app", &manifest.value->app }, std::pair { "plugin", &manifest.value->plugin }, std::pair { "custom", &manifest.value->custom } })
        if (section->isObject())
            data->setProperty (name, *section);

    String text;
    text << manifest.value->project["name"].toString() << " " << manifest.value->project["version"].toString() << "\n"
         << "root: " << root.value->getFullPathName();

    if (! lock.failed())
    {
        data->setProperty ("framework", describeFramework (lock.value->framework));
        data->setProperty ("dependencies", lock.value->dependencies);
        data->setProperty ("packages", describePackages (*lock.value));

        text << "\nYUP " << lock.value->framework.version << ", " << String (lock.value->packages.size())
             << (lock.value->packages.size() == 1 ? " package" : " packages")
             << (isLockCurrent ? "" : "\nyup.yaml changed since yup.lock was written: run yup sync");
    }
    else
    {
        text << "\nnot locked yet: run yup sync";
    }

    return CliResult::ok (var (data.get()), text);
}

//==============================================================================

CliResult runGet (const CliContext& context)
{
    if (context.arguments.size() != 1)
        return CliResult::fail (CliErrorCode::usage, "yup get takes one key, such as project.version", "run 'yup help get'");

    const auto root = findCliProjectRoot();
    if (root.failed())
        return CliResult::fail (*root.error);

    // The manifest is checked first, then read as it is written: any of its keys can be asked for
    const auto manifest = readCliProjectManifest (*root.value);
    if (manifest.failed())
        return CliResult::fail (*manifest.error);

    const auto key = context.arguments[0].text;
    auto value = YAML::parse (root.value->getChildFile ("yup.yaml").loadFileAsString());

    for (const auto& part : StringArray::fromTokens (key, ".", {}))
    {
        const Identifier name (part);

        if (! value.hasProperty (name))
            return CliResult::fail (CliErrorCode::notFound, "yup.yaml has no " + key);

        value = var (value[name]);
    }

    // A list also tells it is an object: only a mapping has an object behind it
    if (value.getDynamicObject() != nullptr)
        return CliResult::fail (CliErrorCode::usage, key + " is a section: ask for one of its keys");

    return CliResult::ok (makeCliObject ({ { "key", key }, { "value", value } }), toText (value));
}

} // namespace

//==============================================================================

CliCommand makeCliSyncCommand()
{
    return { "sync", "", "Makes the lock, the fetched sources and the bootstrap match the manifest", { { "--locked", "", "Fail instead of changing yup.lock" }, { "--dry-run", "", "Tell what would be locked, without writing yup.lock" } }, runSync };
}

CliCommand makeCliListCommand()
{
    return { "list", "", "Lists the framework and the packages the lock pins", {}, runList };
}

CliCommand makeCliTreeCommand()
{
    return { "tree", "", "Shows what the project depends on, and what those depend on", {}, runTree };
}

CliCommand makeCliGraphCommand()
{
    return { "graph", "", "Prints the modules of the project and what they depend on as a Graphviz graph", { { "--output", "<file>", "Write the graph to a file instead of printing it" } }, runGraph };
}

CliCommand makeCliMetadataCommand()
{
    return { "metadata", "", "Tells everything about the project: its values, its lock and its folders", {}, runMetadata };
}

CliCommand makeCliGetCommand()
{
    return { "get", "<key>", "Prints a value of the manifest, such as project.version", {}, runGet };
}
