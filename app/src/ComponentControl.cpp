#include "MainComponent.h"
#include "dawg/ProjectFile.h"
#include "dawg/VarUtils.h"

#include <algorithm>
#include <vector>

// Saved components (docs/design/component-nodes.md, N9): one file each in a folder of their own, as a plugin's state can be megabytes. The list
// leaves out what's in them, which is only read when one is dropped in. The stock sounds (docs/design/sound-library.md, SL2)
// are files of the same kind next to the app, in a folder for each category.

namespace dawg
{

namespace
{
constexpr const char* componentExtension = ".dawgcomponent";

[[nodiscard]] juce::File componentsFolder()
{
    return juce::File::getSpecialLocation (juce::File::userApplicationDataDirectory)
        .getChildFile ("DAWg")
        .getChildFile ("Components");
}

// The stock sounds: next to the executable, or in the macOS bundle's Resources.
[[nodiscard]] juce::File soundsFolder()
{
    const auto exeDir = juce::File::getSpecialLocation (juce::File::currentExecutableFile).getParentDirectory();

    for (const auto& candidate :
         { exeDir.getChildFile ("sounds"), exeDir.getParentDirectory().getChildFile ("Resources/sounds") })
        if (candidate.isDirectory())
            return candidate;

    return {};
}

struct StockSound
{
    juce::File file;
    juce::String id; // "Keys/FM Electric Piano.dawgcomponent": a saved component's name never has a slash
};

[[nodiscard]] std::vector<StockSound> stockSounds()
{
    std::vector<StockSound> sounds;
    const auto folder = soundsFolder();

    if (folder == juce::File())
        return sounds;

    for (const auto& file :
         folder.findChildFiles (juce::File::findFiles, true, juce::String ("*") + componentExtension))
        sounds.push_back ({ file, file.getParentDirectory().getFileName() + "/" + file.getFileName() });

    return sounds;
}

// What the browser shows of a component's file; void if the file is damaged.
[[nodiscard]] juce::var listed (const juce::File& file, const juce::String& id, const char* source)
{
    const auto json = juce::JSON::parse (file);

    if (! json.isObject())
        return {};

    auto entry =
        makeObject ({ { "file", id },
                      { "name", json["name"].toString().isNotEmpty() ? json["name"]
                                                                     : juce::var (file.getFileNameWithoutExtension()) },
                      { "source", source },
                      { "inputs", json["inputs"] },
                      { "outputs", json["outputs"] } });

    if (json["sound"].isObject())
        entry.getDynamicObject()->setProperty ("sound", json["sound"]);

    return entry;
}

// What a component's file says about it as a sound: the one being replaced, or else the stock sound of its name.
[[nodiscard]] juce::var soundOf (const juce::File& replaced)
{
    if (const auto json = juce::JSON::parse (replaced); json["sound"].isObject())
        return json["sound"];

    for (const auto& sound : stockSounds())
        if (sound.file.getFileName() == replaced.getFileName())
            return juce::JSON::parse (sound.file)["sound"];

    return {};
}

// A file named by the list, and only in that folder. The stock sounds aren't in it, so they can't be deleted.
[[nodiscard]] juce::File savedComponentFile (const juce::String& name)
{
    const auto file = componentsFolder().getChildFile (juce::File::createLegalFileName (name));

    if (file.getFileExtension() != componentExtension || ! file.existsAsFile())
        throw std::runtime_error ("No such saved component");

    return file;
}
} // namespace

void MainComponent::registerComponentHandlers()
{
    m_bridge.on ("components.list",
                 [] (const juce::var&)
                 {
                     juce::Array<juce::var> list;

                     for (const auto& file : componentsFolder().findChildFiles (
                              juce::File::findFiles, false, juce::String ("*") + componentExtension))
                         if (const auto entry = listed (file, file.getFileName(), "user"); entry.isObject())
                             list.add (entry);

                     for (const auto& sound : stockSounds())
                         if (const auto entry = listed (sound.file, sound.id, "factory"); entry.isObject())
                             list.add (entry);

                     return juce::var (list);
                 });

    m_bridge.on ("components.load",
                 [] (const juce::var& p)
                 {
                     const auto id = p["file"].toString();
                     const auto stock = stockSounds();
                     const auto sound = std::ranges::find (stock, id, &StockSound::id);
                     const auto json = juce::JSON::parse (sound != stock.end() ? sound->file : savedComponentFile (id));

                     if (! json.isObject())
                         throw std::runtime_error ("That saved component is damaged");

                     return projectfile::migrateSavedComponent (json);
                 });

    // Saves a component under its name, replacing one of the same name, with its plugins' latest state. A changed stock
    // sound becomes one of the user's own.
    m_bridge.on (
        "components.save",
        [this] (const juce::var& p)
        {
            const auto trackId = static_cast<ObjectId> (p["trackId"]);
            const auto nodeId = static_cast<ObjectId> (p["nodeId"]);
            const auto* before = m_session.project()->findTrackOrMaster (trackId);

            if (before == nullptr)
                throw std::runtime_error ("No such track");

            stampTrackPlugins (*before);

            const auto project = m_session.project();
            const auto* track = project->findTrackOrMaster (trackId);
            const auto* node = track != nullptr ? track->findNode (nodeId) : nullptr;

            if (node == nullptr || node->component == nullptr)
                throw std::runtime_error ("Not a component");

            const auto name = node->component->name.isNotEmpty() ? node->component->name : juce::String ("Component");
            const auto file =
                componentsFolder().getChildFile (juce::File::createLegalFileName (name) + componentExtension);

            auto json = projectfile::savedComponentVar (*node);

            if (const auto sound = soundOf (file); sound.isObject())
                json.getDynamicObject()->setProperty ("sound", sound);

            if (! componentsFolder().createDirectory() || ! file.replaceWithText (juce::JSON::toString (json)))
                throw std::runtime_error ("Cannot write to " + componentsFolder().getFullPathName().toStdString());

            return juce::var (file.getFileName());
        });

    m_bridge.on ("components.delete",
                 [] (const juce::var& p)
                 {
                     if (! savedComponentFile (p["file"].toString()).deleteFile())
                         throw std::runtime_error ("Cannot delete that saved component");

                     return juce::var();
                 });
}

} // namespace dawg
