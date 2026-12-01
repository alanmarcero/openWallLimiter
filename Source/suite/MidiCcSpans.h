#pragma once

#include "MidiCcMapping.h"

// Render the preceding samples before applying a mapped controller.
template <typename Render>
void renderMidiCcSpans(const juce::MidiBuffer& midi, int numSamples,
                       MidiCcMapping& mapping, Render&& render)
{
    int start = 0;
    for (const auto event : midi) {
        if (event.samplePosition >= numSamples && numSamples > 0)
            break;
        if (event.numBytes != 3 || (event.data[0] & 0xf0) != 0xb0 || !mapping.hasMapping(event.data[1]))
            continue;

        const int position = juce::jlimit(0, numSamples, event.samplePosition);
        if (position > start)
            render(start, position - start);
        mapping.applyCc(event.data[1], event.data[2]);
        start = position;
    }
    if (start < numSamples)
        render(start, numSamples - start);
}
