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
#include "yup_CliGit.h"
#include "yup_CliManifestEditor.h"
#include "yup_CliModuleCheck.h"
#include "yup_CliProject.h"

#include <algorithm>

using namespace yup;

namespace
{

CliError makeError (CliErrorCode code, String message, String hint = {})
{
    return { code, std::move (message), std::move (hint), {} };
}

String getCmake()
{
    return SystemStats::getEnvironmentVariable ("YUP_CMAKE", "cmake");
}

/** ctest is the one that comes with the cmake that is used. */
String getCtest()
{
    const auto cmake = getCmake();
    const auto name = cmake.replaceCharacter ('\\', '/').fromLastOccurrenceOf ("/", false, false);

    return name == cmake ? String ("ctest") : cmake.dropLastCharacters (name.length()) + name.replace ("cmake", "ctest");
}

/** The name of the build folder of the machine: build/mac, build/win or build/linux. */
String getHostPlatform()
{
#if YUP_MAC
    return "mac";
#elif YUP_WINDOWS
    return "win";
#else
    return "linux";
#endif
}

//==============================================================================
/** What the build commands are told. */
struct BuildOptions
{
    /** Takes the options and what follows "--" out of the arguments of a command, leaving its names. */
    static CliOutcome<BuildOptions> take (ArgumentList& arguments)
    {
        BuildOptions options;

        for (int i = 0; i < arguments.size(); ++i)
        {
            if (arguments[i].text != "--")
                continue;

            for (int j = i + 1; j < arguments.size(); ++j)
                options.passedOn.add (arguments[j].text);

            arguments.arguments.removeRange (i, arguments.size() - i);
            break;
        }

        for (const auto& [option, value] : { std::pair { "--platform", &options.platform }, std::pair { "--generator", &options.generator }, std::pair { "--config", &options.config }, std::pair { "--target", &options.target } })
        {
            if (! arguments.containsOption (option))
                continue;

            *value = arguments.removeValueForOption (option).value_or (String());

            if (value->isEmpty())
                return makeError (CliErrorCode::usage, String (option) + " takes a value");
        }

        if (options.platform.containsAnyOf ("/\\") || options.platform == "..")
            return makeError (CliErrorCode::usage, "--platform is the name of a folder of build/, such as mac or ios");

        return options;
    }

    String platform, generator, config, target;

    /** The arguments after "--": for CMake, the build tool, the program or CTest. */
    StringArray passedOn;
};

/** A project and the folder it is built in. */
struct Build
{
    File root, folder;
    CliGlobalOptions options;

    /** A value of CMakeCache.txt, or an empty string. */
    String getCached (const String& name) const
    {
        for (const auto& line : StringArray::fromLines (folder.getChildFile ("CMakeCache.txt").loadFileAsString()))
            if (line.startsWith (name + ":"))
                return line.fromFirstOccurrenceOf ("=", false, false).trim();

        return {};
    }

    bool isConfigured() const { return folder.getChildFile ("CMakeCache.txt").existsAsFile(); }

    /** Whether the generator builds every configuration from one build folder: Xcode, Visual Studio, Ninja Multi-Config. */
    bool isMultiConfig (const String& wantedGenerator = {}) const
    {
        auto generator = wantedGenerator.isNotEmpty() ? wantedGenerator : getCached ("CMAKE_GENERATOR");

        if (generator.isEmpty())
            generator = SystemStats::getEnvironmentVariable ("CMAKE_GENERATOR", {});

#if YUP_WINDOWS
        if (generator.isEmpty())
            return true;
#endif

        return generator == "Xcode" || generator.startsWith ("Visual Studio") || generator.contains ("Multi-Config");
    }

    /** The path of the build folder as it is told: from the project. */
    String getName() const { return folder.getRelativePathFrom (root).replaceCharacter ('\\', '/'); }
};

CliOutcome<Build> openBuild (const CliContext& context, const BuildOptions& options)
{
    const auto root = findCliProjectRoot();
    if (root.failed())
        return *root.error;

    const auto manifest = readCliProjectManifest (*root.value);
    if (manifest.failed())
        return *manifest.error;

    if (manifest.value->isModule())
        return makeError (CliErrorCode::usage, "this is the manifest of a module", "a module is built from a project that depends on it by path");

    return Build { *root.value, root.value->getChildFile ("build").getChildFile (options.platform.isNotEmpty() ? options.platform : getHostPlatform()), context.options };
}

/** Runs cmake or ctest, showing what it prints unless the tool is asked to be quiet: then only when it fails. */
std::optional<CliError> runTool (const Build& build, StringArray command, const String& failure)
{
    if (build.options.verbose)
        std::cerr << "+ " << command.joinIntoString (" ") << std::endl;

    String output;
    const auto exitCode = runCliProcessShown (command, false, build.options.quiet ? &output : nullptr);

    if (exitCode == 0)
        return std::nullopt;

    if (exitCode < 0)
        return makeError (CliErrorCode::toolchainMissing, "can't run " + command[0], "install CMake 3.31 or later, or set YUP_CMAKE to its executable: yup doctor tells what is missing");

    if (output.isNotEmpty())
        std::cerr << output << std::endl;

    return makeError (CliErrorCode::buildFailed, failure);
}

/** Fetches what the lock pins, without changing it, and configures the project with the configuration asked for. */
std::optional<CliError> configure (const Build& build, const BuildOptions& options, const StringArray& cmakeArguments)
{
    CliSyncOptions syncOptions;
    syncOptions.isLocked = true;
    syncOptions.isOffline = build.options.offline;

    if (const auto synced = syncCliProject (build.root, syncOptions); synced.failed())
        return *synced.error;

    // What `yup run` reads to find the programs of the project: the file API of CMake answers when it is asked before configuring
    const auto query = build.folder.getChildFile (".cmake/api/v1/query/codemodel-v2");

    if (! query.getParentDirectory().createDirectory().wasOk() || ! query.create().wasOk())
        return makeError (CliErrorCode::internal, "can't write in " + build.folder.getFullPathName());

    StringArray command;
    command.add (getCmake());
    command.add ("-S");
    command.add (build.root.getFullPathName());
    command.add ("-B");
    command.add (build.folder.getFullPathName());

    if (options.generator.isNotEmpty())
    {
        command.add ("-G");
        command.add (options.generator);
    }

    // A generator that builds one configuration is told which: the one asked for, the one it has, or Debug
    auto changesConfig = false;

    if (! build.isMultiConfig (options.generator))
    {
        const auto cached = build.getCached ("CMAKE_BUILD_TYPE");
        const auto config = options.config.isNotEmpty() ? options.config : cached.isNotEmpty() ? cached : String ("Debug");

        command.add ("-DCMAKE_BUILD_TYPE=" + config);
        changesConfig = cached.isNotEmpty() && cached != config;
    }

    command.addArray (cmakeArguments);

    if (const auto error = runTool (build, command, "CMake could not configure the project"))
        return error;

    // make tells what to build again by times of one second: it would keep what was built a moment ago for the other configuration
    if (! changesConfig || ! build.getCached ("CMAKE_GENERATOR").contains ("Makefiles"))
        return std::nullopt;

    StringArray clean;
    clean.add (getCmake());
    clean.add ("--build");
    clean.add (build.folder.getFullPathName());
    clean.add ("--target");
    clean.add ("clean");

    return runTool (build, clean, "what was built for the other configuration could not be removed");
}

/** Configures a project that is not, or that is for another configuration than the one asked for. */
std::optional<CliError> configureWhenNeeded (const Build& build, const BuildOptions& options)
{
    const auto hasReply = build.folder.getChildFile (".cmake/api/v1/reply").getNumberOfChildFiles (File::findFiles, "index-*.json") > 0;
    const auto isOtherConfig = options.config.isNotEmpty() && ! build.isMultiConfig() && build.getCached ("CMAKE_BUILD_TYPE") != options.config;

    if (build.isConfigured() && hasReply && ! isOtherConfig && options.generator.isEmpty())
        return std::nullopt;

    return configure (build, options, {});
}

/** The configuration a command works with: the one asked for, or Debug where a build folder has several. */
String getConfig (const Build& build, const BuildOptions& options)
{
    if (options.config.isNotEmpty())
        return options.config;

    return build.isMultiConfig() ? String ("Debug") : build.getCached ("CMAKE_BUILD_TYPE");
}

std::optional<CliError> buildTarget (const Build& build, const BuildOptions& options, const String& target, const StringArray& toolArguments)
{
    StringArray command;
    command.add (getCmake());
    command.add ("--build");
    command.add (build.folder.getFullPathName());
    command.add ("--parallel");

    if (build.isMultiConfig())
    {
        command.add ("--config");
        command.add (getConfig (build, options));
    }

    if (target.isNotEmpty())
    {
        command.add ("--target");
        command.add (target);
    }

    if (! toolArguments.isEmpty())
    {
        command.add ("--");
        command.addArray (toolArguments);
    }

    return runTool (build, command, "the build failed");
}

//==============================================================================
/** A program the project builds. */
struct Program
{
    String target;
    File executable;
};

/** The programs of the project itself, as CMake tells them: not the ones of the framework nor of its packages. */
CliOutcome<std::vector<Program>> findPrograms (const Build& build, const String& config)
{
    const auto reply = build.folder.getChildFile (".cmake/api/v1/reply");
    auto indexes = reply.findChildFiles (File::findFiles, false, "index-*.json");

    std::sort (indexes.begin(), indexes.end(), [] (const File& first, const File& second)
    {
        return first.getFileName() < second.getFileName();
    });

    if (indexes.isEmpty())
        return makeError (CliErrorCode::internal, "CMake did not tell the targets of the project in " + reply.getFullPathName());

    const auto index = JSON::parse (indexes.getLast());
    const auto codemodel = JSON::parse (reply.getChildFile (index["reply"]["codemodel-v2"]["jsonFile"].toString()));
    const auto* configurations = codemodel["configurations"].getArray();

    std::vector<Program> programs;

    if (configurations == nullptr || configurations->isEmpty())
        return programs;

    // A build folder of one configuration has one, whatever its name
    auto configuration = configurations->getFirst();

    for (const auto& candidate : *configurations)
        if (candidate["name"].toString() == config)
            configuration = candidate;

    for (const auto& entry : configuration["targets"].getArray() != nullptr ? *configuration["targets"].getArray() : Array<var>())
    {
        const auto target = JSON::parse (reply.getChildFile (entry["jsonFile"].toString()));
        const auto source = target["paths"]["source"].toString();
        const auto isOfProject = ! File::isAbsolutePath (source) && ! source.startsWith ("..") && ! source.startsWith (".yup");
        const auto* artifacts = target["artifacts"].getArray();

        if (target["type"].toString() == "EXECUTABLE" && isOfProject && artifacts != nullptr && ! artifacts->isEmpty())
            programs.push_back ({ target["name"].toString(), build.folder.getChildFile (artifacts->getFirst()["path"].toString()) });
    }

    return programs;
}

//==============================================================================

CliResult runConfigure (const CliContext& context)
{
    auto arguments = context.arguments;
    const auto options = BuildOptions::take (arguments);

    if (options.failed())
        return CliResult::fail (*options.error);

    if (arguments.size() > 0 || options.value->target.isNotEmpty())
        return CliResult::fail (CliErrorCode::usage, "yup configure takes options, and the arguments of CMake after --", "run 'yup help configure'");

    const auto build = openBuild (context, *options.value);
    if (build.failed())
        return CliResult::fail (*build.error);

    if (const auto error = configure (*build.value, *options.value, options.value->passedOn))
        return CliResult::fail (*error);

    const auto config = getConfig (*build.value, *options.value);

    return CliResult::ok (makeCliObject ({ { "root", build.value->root.getFullPathName() },
                                           { "build", build.value->folder.getFullPathName() },
                                           { "generator", build.value->getCached ("CMAKE_GENERATOR") },
                                           { "config", config } }),
                          "Configured " + build.value->getName() + " with " + build.value->getCached ("CMAKE_GENERATOR") + (config.isNotEmpty() ? " (" + config + ")" : String()));
}

CliResult runBuild (const CliContext& context)
{
    auto arguments = context.arguments;
    const auto options = BuildOptions::take (arguments);

    if (options.failed())
        return CliResult::fail (*options.error);

    if (arguments.size() > 0)
        return CliResult::fail (CliErrorCode::usage, "unexpected argument '" + arguments[0].text + "'", "--target <name> builds one target: run 'yup help build'");

    const auto build = openBuild (context, *options.value);
    if (build.failed())
        return CliResult::fail (*build.error);

    if (const auto error = configureWhenNeeded (*build.value, *options.value))
        return CliResult::fail (*error);

    if (const auto error = buildTarget (*build.value, *options.value, options.value->target, options.value->passedOn))
        return CliResult::fail (*error);

    const auto config = getConfig (*build.value, *options.value);

    DynamicObject::Ptr data = new DynamicObject();
    data->setProperty ("build", build.value->folder.getFullPathName());
    data->setProperty ("config", config);

    if (options.value->target.isNotEmpty())
        data->setProperty ("target", options.value->target);

    return CliResult::ok (var (data.get()),
                          "Built " + (options.value->target.isNotEmpty() ? options.value->target : String ("the project")) + " in " + build.value->getName() + (config.isNotEmpty() ? " (" + config + ")" : String()));
}

CliResult runRun (const CliContext& context)
{
    auto arguments = context.arguments;
    const auto options = BuildOptions::take (arguments);

    if (options.failed())
        return CliResult::fail (*options.error);

    if (arguments.size() > 1 || options.value->target.isNotEmpty())
        return CliResult::fail (CliErrorCode::usage, "yup run takes the target to run, and its arguments after --", "run 'yup help run'");

    const auto build = openBuild (context, *options.value);
    if (build.failed())
        return CliResult::fail (*build.error);

    if (const auto error = configureWhenNeeded (*build.value, *options.value))
        return CliResult::fail (*error);

    const auto programs = findPrograms (*build.value, getConfig (*build.value, *options.value));
    if (programs.failed())
        return CliResult::fail (*programs.error);

    StringArray names;
    for (const auto& program : *programs.value)
        names.add (program.target);

    const auto wanted = arguments.size() == 1 ? arguments[0].text : String();

    if (names.isEmpty())
        return CliResult::fail (CliErrorCode::notFound, "the project builds no program");

    if (wanted.isEmpty() && names.size() > 1)
        return CliResult::fail (CliErrorCode::usage, "the project builds " + String (names.size()) + " programs: " + names.joinIntoString (", "), "yup run <target> runs one of them");

    if (wanted.isNotEmpty() && ! names.contains (wanted))
        return CliResult::fail (CliErrorCode::notFound, "the project builds no program named " + wanted, "it builds " + names.joinIntoString (", "));

    const auto& program = (*programs.value)[(size_t) jmax (0, names.indexOf (wanted))];

    if (const auto error = buildTarget (*build.value, *options.value, program.target, {}))
        return CliResult::fail (*error);

    if (! program.executable.existsAsFile())
        return CliResult::fail (CliErrorCode::notFound, program.target + " was built, and " + program.executable.getFullPathName() + " is not there");

    StringArray command;
    command.add (program.executable.getFullPathName());
    command.addArray (options.value->passedOn);

    // What the program prints is the result: as JSON it goes aside, since the result is then one document
    const auto exitCode = runCliProcessShown (command, ! context.options.json);

    if (exitCode < 0)
        return CliResult::fail (CliErrorCode::internal, "can't run " + program.executable.getFullPathName());

    auto result = CliResult::ok (makeCliObject ({ { "target", program.target }, { "executable", program.executable.getFullPathName() }, { "exitCode", exitCode } }), {});
    result.exitCode = exitCode;
    return result;
}

CliOutcome<Build> openModuleTest (const File& module, const File& root, const CliContext& context, const BuildOptions& options)
{
    const auto manifest = readCliProjectManifest (module);
    if (manifest.failed())
        return *manifest.error;

    const auto name = module.getFileName();
    if (! manifest.value->isModule() || ! isCliModuleName (name))
        return makeError (CliErrorCode::usage, module.getFullPathName() + " is not a module folder");

    String project;
    project << "manifest: 1\nproject:\n  name: ModuleTests\n  version: 0.1.0\nyup:\n  version: "
            << CliManifestEditor::quoteYaml (manifest.value->framework.range)
            << "\ndependencies:\n  " << name << ":\n    path: " << CliManifestEditor::quoteYaml (module.getFullPathName().replaceCharacter ('\\', '/')) << "\n";

    const auto cmake = R"(cmake_minimum_required (VERSION 3.31)
include (cmake/yup_bootstrap.cmake)
project (${YUP_PROJECT_NAME} VERSION ${YUP_PROJECT_VERSION})
yup_bootstrap_dependencies()
enable_testing()
yup_module_test_target (${YUP_PROJECT_NAME} ${YUP_PROJECT_MODULES})
file (GLOB tests "${MODULE_DIR}/tests/*.cpp")
if (tests)
    set_source_files_properties (${tests} PROPERTIES HEADER_FILE_ONLY OFF)
    target_sources (${YUP_PROJECT_NAME} PRIVATE ${tests})
else()
    target_sources (${YUP_PROJECT_NAME} PRIVATE main.cpp)
endif()
add_test (NAME ${YUP_PROJECT_MODULES} COMMAND ${YUP_PROJECT_NAME})
)";

    if (! root.createDirectory().wasOk()
        || ! root.getChildFile ("yup.yaml").replaceWithText (project)
        || ! root.getChildFile ("CMakeLists.txt").replaceWithText (cmake)
        || ! root.getChildFile ("main.cpp").replaceWithText ("#include <" + name + "/" + name + ".h>\nint main() { return 0; }\n"))
        return makeError (CliErrorCode::internal, "can't write the test project in " + root.getFullPathName());

    CliSyncOptions sync;
    sync.isOffline = context.options.offline;
    if (const auto synced = syncCliProject (root, sync); synced.failed())
        return *synced.error;

    return Build { root, root.getChildFile ("build").getChildFile (options.platform.isNotEmpty() ? options.platform : getHostPlatform()), context.options };
}

CliResult runTest (const CliContext& context)
{
    auto arguments = context.arguments;
    const auto options = BuildOptions::take (arguments);

    if (options.failed())
        return CliResult::fail (*options.error);

    if (arguments.size() > 1 || options.value->target.isNotEmpty())
        return CliResult::fail (CliErrorCode::usage, "yup test takes one optional module folder, and the arguments of CTest after --", "run 'yup help test'");

    const auto isModule = arguments.size() == 1;
    const auto module = isModule ? File::getCurrentWorkingDirectory().getChildFile (arguments[0].text) : File();
    CliScopedFolder temporary { isModule ? CliScopedFolder::makeTemporary ("yup_test") : File() };
    const auto build = isModule ? openModuleTest (module, temporary.folder, context, *options.value) : openBuild (context, *options.value);
    if (build.failed())
        return CliResult::fail (*build.error);

    if (const auto error = isModule ? configure (*build.value, *options.value, { ("-DMODULE_DIR=" + module.getFullPathName()).toRawUTF8() })
                                    : configureWhenNeeded (*build.value, *options.value))
        return CliResult::fail (*error);

    if (const auto error = buildTarget (*build.value, *options.value, {}, {}))
        return CliResult::fail (*error);

    const auto config = getConfig (*build.value, *options.value);

    StringArray command;
    command.add (getCtest());
    command.add ("--test-dir");
    command.add (build.value->folder.getFullPathName());
    command.add ("--output-on-failure");

    if (config.isNotEmpty())
    {
        command.add ("-C");
        command.add (config);
    }

    command.addArray (options.value->passedOn);

    if (const auto error = runTool (*build.value, command, "the tests failed"))
        return CliResult::fail (*error);

    if (isModule)
        return CliResult::ok (makeCliObject ({ { "module", module.getFileName() }, { "config", config } }), "The tests pass");

    return CliResult::ok (makeCliObject ({ { "build", build.value->folder.getFullPathName() }, { "config", config } }), "The tests pass");
}

CliResult runClean (const CliContext& context)
{
    auto arguments = context.arguments;
    const auto isDryRun = arguments.removeOptionIfFound ("--dry-run");
    const auto removesAll = arguments.removeOptionIfFound ("--all");
    const auto options = BuildOptions::take (arguments);

    if (options.failed())
        return CliResult::fail (*options.error);

    if (arguments.size() > 0 || ! options.value->passedOn.isEmpty())
        return CliResult::fail (CliErrorCode::usage, "unexpected argument", "run 'yup help clean'");

    const auto root = findCliProjectRoot();
    if (root.failed())
        return CliResult::fail (*root.error);

    // One platform, or every build. What is fetched is only removed when asked: it comes back from the network
    Array<File> folders;
    folders.add (options.value->platform.isNotEmpty() ? root.value->getChildFile ("build").getChildFile (options.value->platform) : root.value->getChildFile ("build"));

    if (removesAll)
        folders.add (root.value->getChildFile (".yup"));

    StringArray removed;

    for (const auto& folder : folders)
    {
        if (! folder.isDirectory())
            continue;

        if (! isDryRun && ! deleteCliFolder (folder))
            return CliResult::fail (CliErrorCode::internal, "can't remove " + folder.getFullPathName());

        removed.add (folder.getRelativePathFrom (*root.value).replaceCharacter ('\\', '/'));
    }

    return CliResult::ok (makeCliObject ({ { "removed", removed } }),
                          removed.isEmpty() ? String ("There is nothing to remove") : (isDryRun ? "Would remove " : "Removed ") + removed.joinIntoString (", "));
}

const std::vector<CliOption> platformOption { { "--platform", "<name>", "The folder of build/ to work in: the one of this machine otherwise, which is mac, win or linux" } };

std::vector<CliOption> withOptions (std::vector<CliOption> options)
{
    options.insert (options.begin(), platformOption.begin(), platformOption.end());
    return options;
}

} // namespace

//==============================================================================

CliCommand makeCliConfigureCommand()
{
    return { "configure", "[-- <cmake arguments>]", "Fetches what the lock pins, then configures the project with CMake into build/<platform>",
             withOptions ({ { "--generator", "<name>", "The generator of CMake, such as Ninja or Xcode" },
                            { "--config", "<name>", "The configuration of a generator that builds one: Debug otherwise" } }),
             runConfigure };
}

CliCommand makeCliBuildCommand()
{
    return { "build", "[-- <build tool arguments>]", "Builds the project, configuring it first when it is not",
             withOptions ({ { "--config", "<name>", "The configuration to build, such as Release: Debug otherwise" },
                            { "--target", "<name>", "The target to build, everything otherwise" },
                            { "--generator", "<name>", "Configure again with this generator of CMake" } }),
             runBuild };
}

CliCommand makeCliRunCommand()
{
    return { "run", "[<target>] [-- <arguments>]", "Builds a program of the project and runs it: its exit code is the one of yup",
             withOptions ({ { "--config", "<name>", "The configuration to build and run: Debug otherwise" } }),
             runRun };
}

CliCommand makeCliTestCommand()
{
    return { "test", "[<module-dir>] [-- <ctest arguments>]", "Builds and tests the project or an individual module with CTest",
             withOptions ({ { "--config", "<name>", "The configuration to build and test: Debug otherwise" } }),
             runTest };
}

CliCommand makeCliCleanCommand()
{
    return { "clean", "", "Removes the build folders of the project",
             withOptions ({ { "--all", "", "Remove .yup too: what is fetched comes back with yup sync" },
                            { "--dry-run", "", "Tell what would be removed without removing it" } }),
             runClean };
}
