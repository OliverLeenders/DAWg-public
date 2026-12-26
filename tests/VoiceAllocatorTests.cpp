#include "TestUtils.h"
#include "dawg/Sequence.h"
#include "dawg/VoiceAllocator.h"

#include <catch2/catch_test_macros.hpp>
#include <catch2/matchers/catch_matchers_floating_point.hpp>

#include <array>
#include <deque>
#include <set>

using namespace dawg;
using namespace dawg::test;
using Catch::Matchers::WithinAbs;

namespace
{
// Notes for the allocator, kept at stable addresses.
struct Notes
{
    const CompiledNote* make (ObjectId id, double pitch = 60.0)
    {
        auto& note = storage.emplace_back();
        note.id = id;
        note.pitch = pitch;
        return &note;
    }

    std::deque<CompiledNote> storage;
};

[[nodiscard]] NoteEvent noteOn (const CompiledNote* note)
{
    return { 0, NoteEventType::noteOn, note->id, note };
}

[[nodiscard]] NoteEvent event (NoteEventType type, ObjectId noteId = 0, int lane = 0, float value = 0.0f)
{
    return { 0, type, noteId, nullptr, lane, value };
}

[[nodiscard]] VoiceState stateOf (const VoiceAllocator& voices, ObjectId noteId)
{
    for (const auto& voice : voices.voices())
        if (voice.state != VoiceState::free && voice.noteId == noteId)
            return voice.state;

    return VoiceState::free;
}
} // namespace

TEST_CASE ("the voice allocator takes free voices, then steals the oldest", "[voice]")
{
    VoiceAllocator voices;
    Notes notes;

    for (ObjectId id = 1; id <= static_cast<ObjectId> (VoiceAllocator::numVoices); ++id)
        CHECK (voices.handle (noteOn (notes.make (id))) == static_cast<size_t> (id - 1));

    // The pool is full: the next note takes the first note's voice.
    CHECK (voices.handle (noteOn (notes.make (100))) == 0u);
    CHECK (stateOf (voices, 1) == VoiceState::free);
    CHECK (stateOf (voices, 100) == VoiceState::held);

    // A freed voice is taken before stealing.
    voices.free (5);
    CHECK (voices.handle (noteOn (notes.make (101))) == 5u);
}

TEST_CASE ("the voice allocator releases, sustains and chokes", "[voice]")
{
    VoiceAllocator voices;
    Notes notes;
    std::ignore = voices.handle (noteOn (notes.make (1)));
    std::ignore = voices.handle (noteOn (notes.make (2)));
    std::ignore = voices.handle (noteOn (notes.make (-3))); // live

    // With the pedal down a note-off waits for the pedal to lift.
    std::ignore = voices.handle (event (NoteEventType::sustain, 0, 0, 1.0f));
    std::ignore = voices.handle (event (NoteEventType::noteOff, 1));
    CHECK (stateOf (voices, 1) == VoiceState::held);
    std::ignore = voices.handle (event (NoteEventType::sustain, 0, 0, 0.0f));
    CHECK (stateOf (voices, 1) == VoiceState::releasing);

    std::ignore = voices.handle (event (NoteEventType::choke, 2));
    CHECK (stateOf (voices, 2) == VoiceState::choking);

    // Releasing everything (the transport stopped) leaves live notes playing.
    std::ignore = voices.handle (noteOn (notes.make (4)));
    std::ignore = voices.handle (event (NoteEventType::releaseAll));
    CHECK (stateOf (voices, 4) == VoiceState::releasing);
    CHECK (stateOf (voices, -3) == VoiceState::held);
}

TEST_CASE ("the voice allocator chokes voices whose notes left the sequence", "[voice]")
{
    VoiceAllocator voices;
    Notes notes;
    std::ignore = voices.handle (noteOn (notes.make (1)));
    std::ignore = voices.handle (noteOn (notes.make (-2))); // live notes belong to no sequence

    const TrackSequence empty { std::span<const ClipPtr> {} };
    voices.adoptSequence (empty);
    CHECK (stateOf (voices, 1) == VoiceState::choking);
    CHECK (stateOf (voices, -2) == VoiceState::held);
}

TEST_CASE ("the voice allocator follows curves, then live expression", "[voice]")
{
    VoiceAllocator voices;
    Notes notes;
    auto* note = const_cast<CompiledNote*> (notes.make (1, 64.0));
    const std::array<CurvePoint, 1> pressure { CurvePoint { 0, 0.25 } };
    note->lanes[static_cast<size_t> (Lane::pressure)] = pressure;

    const auto index = voices.handle (noteOn (note));
    REQUIRE (index.has_value());

    Transport transport;
    transport.timeMap = TimeMap (constantTempo(), sampleRate);
    const auto curves = voices.updateExpression (*index, 0.0, transport);
    CHECK_THAT (curves.pitch, WithinAbs (64.0, 1e-9));
    CHECK_THAT (curves.pressure, WithinAbs (0.25, 1e-9));

    // A live event takes over from the curves; live pitch is relative to the base pitch.
    std::ignore = voices.handle (event (NoteEventType::expression, 1, static_cast<int> (Lane::pitch), 2.0f));
    const auto live = voices.updateExpression (*index, 0.0, transport);
    CHECK_THAT (live.pitch, WithinAbs (66.0, 1e-9));
    CHECK_THAT (live.pressure, WithinAbs (0.25, 1e-9));
}

TEST_CASE ("the voice allocator plays as many voices as it is set to", "[voice]")
{
    VoiceAllocator voices;
    Notes notes;
    voices.setVoiceCount (2);
    CHECK (voices.voices().size() == 2);

    CHECK (voices.handle (noteOn (notes.make (1))) == 0u);
    CHECK (voices.handle (noteOn (notes.make (2))) == 1u);
    CHECK (voices.handle (noteOn (notes.make (3))) == 0u); // the third steals the first

    voices.setVoiceCount (VoiceAllocator::maxVoices);
    CHECK (voices.voices().size() == VoiceAllocator::maxVoices);
    CHECK (voices.handle (noteOn (notes.make (4))) == 2u);
}

TEST_CASE ("the voice allocator can steal the quietest voice, or the one on the same key", "[voice]")
{
    Notes notes;

    {
        VoiceAllocator voices (StealPolicy::quietest);
        voices.setVoiceCount (3);

        for (ObjectId id = 1; id <= 3; ++id)
            std::ignore = voices.handle (noteOn (notes.make (id, 60.0 + static_cast<double> (id))));

        voices.setLevel (0, 0.5f);
        voices.setLevel (1, 0.1f);
        voices.setLevel (2, 0.9f);
        CHECK (voices.handle (noteOn (notes.make (10))) == 1u);
    }

    {
        VoiceAllocator voices (StealPolicy::sameNoteFirst);
        voices.setVoiceCount (3);
        std::ignore = voices.handle (noteOn (notes.make (1, 60.0)));
        std::ignore = voices.handle (noteOn (notes.make (2, 64.0)));
        std::ignore = voices.handle (noteOn (notes.make (3, 67.0)));
        CHECK (voices.handle (noteOn (notes.make (4, 64.0))) == 1u); // the voice on its key, not the oldest
        CHECK (voices.handle (noteOn (notes.make (5, 72.0))) == 0u); // no voice on its key: the oldest
    }
}

TEST_CASE ("a linked note takes over every voice of the note before it", "[voice][links]")
{
    VoiceAllocator voices;
    Notes notes;
    std::array<size_t, 3> started {};
    REQUIRE (voices.startMany (noteOn (notes.make (1)), started) == 3);

    auto legato = noteOn (notes.make (2, 72.0));
    legato.type = NoteEventType::legato;
    legato.fromNoteId = 1;
    CHECK_FALSE (voices.handle (legato).has_value());

    for (const auto index : started)
    {
        CHECK (voices.voices()[index].noteId == 2);
        CHECK (voices.voices()[index].state == VoiceState::held);
    }

    std::ignore = voices.handle (event (NoteEventType::noteOff, 2));
    CHECK (stateOf (voices, 1) == VoiceState::free);

    for (const auto index : started)
        CHECK (voices.voices()[index].state == VoiceState::releasing);
}

TEST_CASE ("the voice allocator starts a note in several voices, and a voice can take another note", "[voice]")
{
    VoiceAllocator voices;
    Notes notes;
    voices.setVoiceCount (4);
    std::ignore = voices.handle (noteOn (notes.make (1)));

    // Unison: three voices for one note, never the same twice, the oldest stolen once the free ones are taken.
    std::array<size_t, 3> started {};
    CHECK (voices.startMany (noteOn (notes.make (2)), started) == 3);
    CHECK (started == std::array<size_t, 3> { 1, 2, 3 });

    std::array<size_t, 3> again {};
    CHECK (voices.startMany (noteOn (notes.make (3)), again) == 3);
    CHECK (std::set<size_t> (again.begin(), again.end()).size() == 3);
    CHECK (stateOf (voices, 3) == VoiceState::held);

    // A voice in its release takes a new note and is held again.
    std::ignore = voices.handle (event (NoteEventType::noteOff, 3));
    voices.retake (again[0], noteOn (notes.make (4, 72.0)));
    CHECK (voices.voices()[again[0]].state == VoiceState::held);
    CHECK (voices.voices()[again[0]].noteId == 4);
    CHECK_THAT (voices.voices()[again[0]].basePitch, WithinAbs (72.0, 1e-9));
}
