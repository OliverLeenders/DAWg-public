#pragma once

#include <juce_core/juce_core.h>

#include <bit>
#include <initializer_list>
#include <span>
#include <utility>

namespace dawg
{

/**
    Creates an empty JSON object to fill with setProperty().

    @return  A new reference-counted DynamicObject.
*/
[[nodiscard]] inline juce::DynamicObject::Ptr newObject()
{
    // NOLINTNEXTLINE(cppcoreguidelines-owning-memory): DynamicObject is reference-counted by Ptr and var.
    return juce::DynamicObject::Ptr (new juce::DynamicObject());
}

/**
    Builds a JSON object from key/value pairs.

    Wraps the one place where juce::var takes ownership of a raw DynamicObject pointer, so the rest of the
    code never calls new directly.

    @param properties  The properties to set, in order.
    @return            A var holding a new DynamicObject.
*/
[[nodiscard]] inline juce::var makeObject (std::initializer_list<std::pair<const char*, juce::var>> properties)
{
    const auto object = newObject();
    for (const auto& [key, value] : properties)
        object->setProperty (key, value);

    return juce::var (object.get());
}

/**
    Packs samples for a device panel: 32-bit floats, little-endian, as standard base64 (what the UI's atob() reads).

    @param samples  The samples, oldest first.
    @return         The text.
*/
[[nodiscard]] inline juce::String samplesToBase64 (std::span<const float> samples)
{
    static_assert (std::endian::native == std::endian::little);
    return juce::Base64::toBase64 (samples.data(), samples.size_bytes());
}

} // namespace dawg
