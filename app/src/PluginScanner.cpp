#include "PluginScanner.h"

#include "ScanWorker.h"
#include "dawg/VarUtils.h"

#include <algorithm>
#include <thread>
#include <vector>

namespace dawg
{

namespace
{
constexpr const char* knownPluginsKey = "knownPlugins";
constexpr int stopTimeoutMs = PluginScanner::sharedJobTimeoutMs + 5000;

[[nodiscard]] juce::String displayName (juce::AudioPluginFormat& format, const juce::String& identifier)
{
    return juce::File::isAbsolutePath (identifier) ? juce::File (identifier).getFileNameWithoutExtension()
                                                   : format.getNameOfPluginFromIdentifier (identifier);
}

[[nodiscard]] juce::var describe (const juce::PluginDescription& type)
{
    return makeObject ({
        { "id", type.createIdentifierString() },
        { "name", type.name },
        { "manufacturer", type.manufacturerName },
        { "format", type.pluginFormatName },
        { "category", type.category },
        { "version", type.version },
        { "isInstrument", type.isInstrument },
        { "file", type.fileOrIdentifier },
    });
}
} // namespace

PluginScanner::PluginScanner (juce::AudioPluginFormatManager& formats, juce::PropertiesFile& settings)
    : juce::Thread ("DAWg plugin scanner"),
      m_formats (formats),
      m_settings (settings)
{
    if (const auto xml = m_settings.getXmlValue (knownPluginsKey))
        m_knownPlugins.recreateFromXml (*xml);
}

PluginScanner::~PluginScanner()
{
    std::ignore = stopThread (stopTimeoutMs);
    cancelPendingUpdate();
}

void PluginScanner::startScan (bool full)
{
    if (m_scanning.exchange (true))
        return;

    // The previous run has finished but the thread object may still be winding down.
    std::ignore = stopThread (stopTimeoutMs);

    {
        const juce::ScopedLock sl (m_stateLock);
        m_progress = 0.0f;
        m_current.clear();
        m_failed.clear();
    }

    m_full = full;
    std::ignore = startThread();
    triggerAsyncUpdate();
}

std::vector<PluginScanner::Job> PluginScanner::planJobs (std::vector<juce::PluginDescription>& kept)
{
    const auto known = m_knownPlugins.getTypes();
    const auto blacklisted = m_knownPlugins.getBlacklistedFiles();
    std::vector<Job> jobs;

    for (auto* format : m_formats.getFormats())
    {
        // LV2 plugins are read from their bundles' descriptions, not loaded, so one child finds and reads them all
        // from the folders to search. Listing them here would reload every bundle into this process's LV2 world,
        // and lilv warns about each plugin it loads again.
        if (format->getName() == "LV2")
        {
            const auto folders = format->getDefaultLocationsToSearch();
            juce::StringArray identifiers;

            for (int i = 0; i < folders.getNumPaths(); ++i)
                if (folders[i].isDirectory())
                    identifiers.add (folders[i].getFullPathName());

            if (! identifiers.isEmpty())
                jobs.push_back ({ format, identifiers, sharedJobTimeoutMs });

            continue;
        }

        const auto identifiers = format->searchPathsForPlugins (format->getDefaultLocationsToSearch(), true, false);

        for (const auto& identifier : identifiers)
        {
            if (! m_full)
            {
                // Files that failed before only get another try in a full scan: a plugin that hangs would otherwise
                // cost its timeout on every rescan.
                if (blacklisted.contains (identifier))
                {
                    const juce::ScopedLock sl (m_stateLock);
                    m_failed.add (identifier);
                    continue;
                }

                std::vector<juce::PluginDescription> found;

                for (const auto& type : known)
                    if (type.pluginFormatName == format->getName() && type.fileOrIdentifier == identifier)
                        found.push_back (type);

                const auto unchanged = std::none_of (found.begin(), found.end(), [format] (const auto& type)
                                                     { return format->pluginNeedsRescanning (type); });

                if (! found.empty() && unchanged)
                {
                    kept.insert (kept.end(), found.begin(), found.end());
                    continue;
                }
            }

            jobs.push_back ({ format, { identifier }, perPluginTimeoutMs });
        }
    }

    return jobs;
}

void PluginScanner::run()
{
    // What a rescan keeps: plugins whose files haven't changed since they were scanned. Plugins whose files are gone
    // aren't found any more, so they drop out.
    std::vector<juce::PluginDescription> kept;

    if (m_full)
        m_knownPlugins.clearBlacklistedFiles();

    const auto jobs = planJobs (kept);

    m_knownPlugins.clear();

    for (const auto& type : kept)
        std::ignore = m_knownPlugins.addType (type);

    // Several plugins at once: most of a scan is waiting for plugins to load.
    const auto workers = std::min (
        static_cast<size_t> (std::clamp (juce::SystemStats::getNumPhysicalCpus(), 1, maxParallelScans)), jobs.size());
    std::atomic<size_t> next { 0 };
    std::atomic<size_t> done { 0 };
    std::vector<std::thread> threads;
    threads.reserve (workers);
    juce::CriticalSection timedOutLock;
    std::vector<size_t> timedOut;

    for (size_t w = 0; w < workers; ++w)
        threads.emplace_back (
            [&]
            {
                for (auto i = next++; i < jobs.size() && ! threadShouldExit(); i = next++)
                {
                    const auto& job = jobs[i];
                    const auto name = job.identifiers.size() == 1 ? displayName (*job.format, job.identifiers[0])
                                                                  : job.format->getName() + " plugins";
                    setCurrent (name, static_cast<float> (done.load()) / static_cast<float> (jobs.size()));

                    if (scan (job, false) == Outcome::timedOut)
                    {
                        const juce::ScopedLock sl (timedOutLock);
                        timedOut.push_back (i);
                    }

                    ++done;
                }
            });

    for (auto& thread : threads)
        thread.join();

    // A plugin that loads slowly can run out of time while others load beside it, so those get a second try, alone.
    std::sort (timedOut.begin(), timedOut.end());

    for (const auto i : timedOut)
    {
        if (threadShouldExit())
            break;

        setCurrent (displayName (*jobs[i].format, jobs[i].identifiers[0]), 1.0f);
        std::ignore = scan (jobs[i], true);
    }

    setCurrent ({}, 1.0f);
    m_scanning.store (false);
    triggerAsyncUpdate();
}

void PluginScanner::setCurrent (const juce::String& name, float progress)
{
    {
        const juce::ScopedLock sl (m_stateLock);
        m_current = name;
        m_progress = progress;
    }

    triggerAsyncUpdate();
}

PluginScanner::Outcome PluginScanner::scan (const Job& job, bool lastTry)
{
    const juce::TemporaryFile list (".txt");
    const juce::TemporaryFile output (".xml");
    auto ok = list.getFile().replaceWithText (job.identifiers.joinIntoString ("\n"));

    const auto exe = juce::File::getSpecialLocation (juce::File::currentExecutableFile);
    const juce::StringArray command { exe.getFullPathName(), scanWorkerSwitch, job.format->getName(),
                                      list.getFile().getFullPathName(), output.getFile().getFullPathName() };

    juce::ChildProcess child;
    ok = ok && child.start (command, 0);

    if (ok && ! child.waitForProcessToFinish (job.timeoutMs))
    {
        std::ignore = child.kill();

        if (! lastTry)
            return Outcome::timedOut;

        ok = false;
    }

    ok = ok && child.getExitCode() == static_cast<juce::uint32> (ScanWorkerExitCode::success);

    const auto xml = ok ? juce::parseXML (output.getFile()) : nullptr;

    if (xml != nullptr)
    {
        for (const auto* element : xml->getChildIterator())
        {
            juce::PluginDescription description;

            if (description.loadFromXml (*element))
                std::ignore = m_knownPlugins.addType (description);
        }

        return Outcome::scanned;
    }

    const juce::ScopedLock sl (m_stateLock);
    m_failed.addArray (job.identifiers);

    // Remembered (and saved with the list), so rescans skip it. Not for LV2's shared job: that would skip nothing.
    if (job.identifiers.size() == 1)
        m_knownPlugins.addToBlacklist (job.identifiers[0]);

    return Outcome::failed;
}

void PluginScanner::handleAsyncUpdate()
{
    if (! m_scanning.load())
        save();

    if (m_onChange != nullptr)
        m_onChange();
}

void PluginScanner::save()
{
    if (const auto xml = m_knownPlugins.createXml())
        m_settings.setValue (knownPluginsKey, xml.get());

    std::ignore = m_settings.saveIfNeeded();
}

juce::var PluginScanner::toVar() const
{
    juce::Array<juce::var> plugins;

    for (const auto& type : m_knownPlugins.getTypes())
        plugins.add (describe (type));

    const juce::ScopedLock sl (m_stateLock);
    return makeObject ({
        { "plugins", plugins },
        { "scanning", m_scanning.load() },
        { "progress", m_progress },
        { "current", m_current },
        { "failed", juce::var (m_failed) },
    });
}

} // namespace dawg
