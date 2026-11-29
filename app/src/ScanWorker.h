#pragma once

#include <juce_core/juce_core.h>

namespace dawg
{

/**
    Command-line switch that runs the executable as a one-shot plugin scanner.

    Usage: `DAWg --scan-plugin FORMAT_NAME LIST_FILE OUTPUT_XML_FILE`, where LIST_FILE holds the files or identifiers
    to scan, one per line, or folders to find them in, and the plugins found in all of them are written to
    OUTPUT_XML_FILE.

    Scanning happens in a child process so a plugin that crashes or hangs while being loaded cannot take
    the DAW down with it. Plugins that are loaded to be scanned (VST3, CLAP, VST, AU) get a process each; LV2's are
    only read, not loaded, so they share one.
*/
inline constexpr const char* scanWorkerSwitch = "--scan-plugin";

/**
    Process exit codes of the scan worker.
*/
enum class ScanWorkerExitCode
{
    success = 0,
    badArguments = 2,
    writeFailed = 3,
    unknownFormat = 4,
};

/**
    Runs the scan described by the command line and writes the found plugins as XML.

    @param args  The process command line, split into arguments.
    @return      The process exit code.
*/
[[nodiscard]] ScanWorkerExitCode runScanWorker (const juce::StringArray& args);

} // namespace dawg
