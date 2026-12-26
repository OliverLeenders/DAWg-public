#include "dawg/VoiceAllocator.h"

#include "dawg/Sequence.h"

#include <algorithm>
#include <cmath>

namespace dawg
{

namespace
{
constexpr float sustainThreshold = 0.5f;
} // namespace

void VoiceAllocator::clear() noexcept
{
    m_voices = {};
    m_sustain = false;
}

void VoiceAllocator::setVoiceCount (size_t count) noexcept
{
    m_count = std::clamp (count, size_t { 1 }, maxVoices);

    for (auto i = m_count; i < maxVoices; ++i)
        m_voices[i] = {};
}

size_t VoiceAllocator::startMany (const NoteEvent& event, std::span<size_t> indices) noexcept
{
    if (event.note == nullptr)
        return 0;

    // Voices this call starts are younger than `first`, so choose() never takes one of them again.
    const auto first = m_ageCounter;
    const auto count = std::min (indices.size(), m_count);

    for (size_t i = 0; i < count; ++i)
    {
        indices[i] = i == 0 ? chooseFor (event) : choose (first);
        start (event, indices[i]);
    }

    return count;
}

void VoiceAllocator::retake (size_t index, const NoteEvent& event) noexcept
{
    auto& voice = m_voices[index];

    if (event.note == nullptr)
        return;

    voice.state = VoiceState::held;
    voice.noteId = event.noteId;
    voice.note = event.note;
    voice.age = ++m_ageCounter;
    voice.velocity = event.note->velocity;
    voice.basePitch = event.note->pitch;
    voice.live = false;
    voice.sustained = false;
    voice.glide.active = false;
}

void VoiceAllocator::adoptSequence (const TrackSequence& sequence) noexcept
{
    if (&sequence == m_sequence)
        return;

    for (auto& voice : std::span (m_voices).first (m_count))
    {
        // Live (audition) notes have negative ids and don't belong to any sequence.
        if (voice.state == VoiceState::free || voice.note == nullptr || voice.noteId < 0)
            continue;

        voice.note = sequence.find (voice.noteId);

        if (voice.note == nullptr)
            voice.state = VoiceState::choking;
    }

    m_sequence = &sequence;
}

std::optional<size_t> VoiceAllocator::handle (const NoteEvent& event) noexcept
{
    switch (event.type)
    {
        case NoteEventType::noteOn:
        {
            if (event.note == nullptr)
                return std::nullopt;

            const auto index = chooseFor (event);
            start (event, index);
            return index;
        }

        case NoteEventType::legato:
        {
            if (event.note == nullptr)
                return std::nullopt;

            // Every voice of the earlier note goes on as the later one: with Unison a note has several.
            auto continued = false;

            for (auto& voice : m_voices)
            {
                if (voice.state != VoiceState::held || voice.noteId != event.fromNoteId)
                    continue;

                voice.glide.begin (voice.expression.pitch, voice.expression.pressure, voice.expression.timbre,
                                   voice.velocity);
                voice.noteId = event.noteId;
                voice.note = event.note;
                voice.basePitch = event.note->pitch;
                voice.sustained = false;
                continued = true;
            }

            if (continued)
                return std::nullopt;

            const auto index = chooseFor (event);
            start (event, index);
            return index;
        }

        case NoteEventType::noteOff:
            release (event.noteId);
            break;

        case NoteEventType::expression:
            for (auto& voice : m_voices)
                if (plays (voice, event.noteId))
                    applyExpression (voice, event);
            break;

        case NoteEventType::sustain:
            setSustain (event.value >= sustainThreshold);
            break;

        case NoteEventType::controller:
            break; // for plugins only

        case NoteEventType::choke:
            for (auto& voice : m_voices)
                if (plays (voice, event.noteId))
                    voice.state = VoiceState::choking;
            break;

        case NoteEventType::releaseAll:
        case NoteEventType::chokeAll:
            endAll (event.type == NoteEventType::releaseAll);
            break;

        case NoteEventType::sourceChanged:
            // The notes may be gone with what sent them (docs/design/midi-effects.md, ME6): every voice, live ones too,
            // fades out on the expression it has.
            for (auto& voice : m_voices)
            {
                if (voice.state == VoiceState::free)
                    continue;

                voice.state = VoiceState::choking;
                voice.note = nullptr;
                voice.glide.active = false;
            }

            m_sustain = false;
            break;
    }

    return std::nullopt;
}

const VoiceExpression& VoiceAllocator::updateExpression (size_t index, double tick, const Transport& transport) noexcept
{
    auto& voice = m_voices[index];

    if (voice.live)
    {
        voice.expression = { voice.basePitch + voice.liveExpression.pitch, voice.liveExpression.pressure,
                             voice.liveExpression.timbre };
    }
    else if (voice.note != nullptr)
    {
        const auto& map = transport.timeMap.tempoMap();
        voice.expression = { voice.note->pitch + voice.note->pitchOffset (tick, map),
                             voice.note->evaluate (Lane::pressure, tick), voice.note->evaluate (Lane::timbre, tick) };

        if (voice.glide.active)
            voice.glide.apply (*voice.note, tick, map, voice.expression.pitch, voice.expression.pressure,
                               voice.expression.timbre, voice.velocity);
    }

    return voice.expression;
}

void VoiceAllocator::free (size_t index) noexcept
{
    m_voices[index] = {};
}

// A free voice, or else one to steal: the oldest; with releasedFirst the oldest that is no longer held; with quietest
// the quietest that is no longer held; with sameNoteFirst one playing the note's pitch, else as releasedFirst. A voice
// younger than `youngerExcluded` (one a unison start just took) is never chosen while another is left.
size_t VoiceAllocator::choose (juce::uint64 youngerExcluded) const noexcept
{
    const auto excluded = [youngerExcluded] (const Voice& voice)
    { return youngerExcluded > 0 && voice.age > youngerExcluded; };

    for (size_t i = 0; i < m_count; ++i)
        if (m_voices[i].state == VoiceState::free)
            return i;

    const auto rank = [this, &excluded] (const Voice& voice)
    {
        if (excluded (voice))
            return 3;

        if (m_policy == StealPolicy::oldest)
            return 0;

        return voice.state == VoiceState::held ? 2 : 1;
    };

    // Ties go to the oldest, or with quietest to the quietest.
    const auto before = [this] (const Voice& a, const Voice& b)
    {
        if (m_policy == StealPolicy::quietest && (a.level < b.level || b.level < a.level))
            return a.level < b.level;

        return a.age < b.age;
    };

    size_t chosen = 0;

    for (size_t i = 1; i < m_count; ++i)
    {
        const auto& voice = m_voices[i];
        const auto& best = m_voices[chosen];

        if (rank (voice) < rank (best) || (rank (voice) == rank (best) && before (voice, best)))
            chosen = i;
    }

    return chosen;
}

size_t VoiceAllocator::chooseFor (const NoteEvent& event) const noexcept
{
    if (m_policy == StealPolicy::sameNoteFirst && event.note != nullptr)
    {
        // The oldest voice on the same key: a repeated note takes over its own voice.
        std::optional<size_t> same;

        for (size_t i = 0; i < m_count; ++i)
        {
            const auto& voice = m_voices[i];

            if (voice.state != VoiceState::free && std::abs (voice.basePitch - event.note->pitch) < 0.5
                && (! same.has_value() || voice.age < m_voices[*same].age))
                same = i;
        }

        if (same.has_value()
            && std::ranges::none_of (std::span (m_voices).first (m_count),
                                     [] (const Voice& v) { return v.state == VoiceState::free; }))
            return *same;
    }

    return choose();
}

void VoiceAllocator::start (const NoteEvent& event, size_t index) noexcept
{
    auto& voice = m_voices[index];
    voice = {};
    voice.state = VoiceState::held;
    voice.noteId = event.noteId;
    voice.note = event.note;
    voice.age = ++m_ageCounter;
    voice.velocity = event.note->velocity;
    voice.basePitch = event.note->pitch;
    voice.expression.pitch = event.note->pitch;
}

bool VoiceAllocator::plays (const Voice& voice, ObjectId noteId) noexcept
{
    return voice.state != VoiceState::free && voice.noteId == noteId;
}

// The transport stopped (release) or jumped (choke): every voice ends, except live notes, which the player still holds.
void VoiceAllocator::endAll (bool release) noexcept
{
    for (auto& voice : m_voices)
        if (voice.state != VoiceState::free && voice.noteId >= 0)
            voice.state = release && voice.state == VoiceState::held ? VoiceState::releasing : VoiceState::choking;
}

// A note-off: held voices release, or wait for the sustain pedal to lift.
void VoiceAllocator::release (ObjectId noteId) noexcept
{
    for (auto& voice : m_voices)
    {
        if (voice.state != VoiceState::held || voice.noteId != noteId)
            continue;

        if (m_sustain)
            voice.sustained = true;
        else
            voice.state = VoiceState::releasing;
    }
}

void VoiceAllocator::setSustain (bool down) noexcept
{
    m_sustain = down;

    if (! down)
        for (auto& voice : m_voices)
            if (voice.sustained && voice.state == VoiceState::held)
                voice.state = VoiceState::releasing;
}

// Live expression (docs/design/phase9-export-midi-input.md, M2): from now on the voice follows live values.
void VoiceAllocator::applyExpression (Voice& voice, const NoteEvent& event) noexcept
{
    if (! voice.live)
    {
        voice.live = true;
        voice.liveExpression = { voice.expression.pitch - voice.basePitch, voice.expression.pressure,
                                 voice.expression.timbre };
    }

    switch (static_cast<Lane> (event.lane))
    {
        case Lane::pitch:
            voice.liveExpression.pitch = static_cast<double> (event.value);
            break;
        case Lane::pressure:
            voice.liveExpression.pressure = std::clamp (static_cast<double> (event.value), 0.0, 1.0);
            break;
        case Lane::timbre:
            voice.liveExpression.timbre = std::clamp (static_cast<double> (event.value), 0.0, 1.0);
            break;
        case Lane::vibrato:
            break;
    }
}

} // namespace dawg
