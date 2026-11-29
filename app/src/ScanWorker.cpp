#include "ScanWorker.h"

#include "dawg/ClapPlugin.h"

#include <juce_audio_processors_headless/juce_audio_processors_headless.h>

namespace dawg
{

namespace
{
/**
    Makes the one format a scan needs. Only that one: LV2's constructor loads every LV2 bundle on the system, which
    a worker scanning a VST3 shouldn't pay for (or print lilv's complaints about).
*/
[[nodiscard]] std::unique_ptr<juce::AudioPluginFormat> makeFormat (const juce::String& name)
{
    if (name == ClapPluginFormat::formatName)
        return std::make_unique<ClapPluginFormat>();

#if JUCE_INTERNAL_HAS_VST3
    if (name == juce::VST3PluginFormatHeadless::getFormatName())
        return std::make_unique<juce::VST3PluginFormatHeadless>();
#endif

#if JUCE_INTERNAL_HAS_VST
    if (name == juce::VSTPluginFormatHeadless::getFormatName())
        return std::make_unique<juce::VSTPluginFormatHeadless>();
#endif

#if JUCE_INTERNAL_HAS_AU
    if (name == juce::AudioUnitPluginFormatHeadless::getFormatName())
        return std::make_unique<juce::AudioUnitPluginFormatHeadless>();
#endif

#if JUCE_INTERNAL_HAS_LV2
    if (name == juce::LV2PluginFormatHeadless::getFormatName())
        return std::make_unique<juce::LV2PluginFormatHeadless>();
#endif

    return nullptr;
}
} // namespace

ScanWorkerExitCode runScanWorker (const juce::StringArray& args)
{
    const auto switchIndex = args.indexOf (scanWorkerSwitch);

    if (switchIndex < 0 || args.size() < switchIndex + 4)
        return ScanWorkerExitCode::badArguments;

    const auto formatName = args[switchIndex + 1].unquoted();
    const juce::File list (args[switchIndex + 2].unquoted());
    const juce::File output (args[switchIndex + 3].unquoted());

    const auto format = makeFormat (formatName);

    if (format == nullptr)
        return ScanWorkerExitCode::unknownFormat;

    juce::StringArray identifiers;
    list.readLines (identifiers);
    identifiers.removeEmptyStrings();

    if (identifiers.isEmpty())
        return ScanWorkerExitCode::badArguments;

    // A folder (not itself a plugin bundle) stands for the plugins found in it. LV2 lists a bundle once per plugin
    // in it, so each is scanned once.
    juce::StringArray files;

    for (const auto& identifier : identifiers)
    {
        if (format->fileMightContainThisPluginType (identifier) || ! juce::File (identifier).isDirectory())
            files.add (identifier);
        else
            files.addArray (format->searchPathsForPlugins (juce::FileSearchPath (identifier), true, false));
    }

    files.removeDuplicates (false);

    juce::XmlElement root ("PLUGINS");

    for (const auto& file : files)
    {
        juce::OwnedArray<juce::PluginDescription> found;
        format->findAllTypesForFile (found, file);

        for (const auto* description : found)
            root.addChildElement (description->createXml().release());
    }

    return root.writeTo (output) ? ScanWorkerExitCode::success : ScanWorkerExitCode::writeFailed;
}

} // namespace dawg
