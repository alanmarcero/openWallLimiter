#pragma once

#include "MidiCcMapping.h"

inline void refreshMidiCcControl(juce::Component& control, const juce::String& id,
                                 const juce::AudioProcessorValueTreeState& state, const MidiCcMapping& mapping)
{
    const auto* raw = state.getRawParameterValue(id);
    if (raw == nullptr || control.isMouseButtonDown(true))
        return;

    const float host = raw->load(std::memory_order_relaxed);
    const float effective = mapping.valueFor(raw);
    const bool showingMidi = host != effective;
    const juce::Identifier mirrorProperty("midiCcMirror");
    auto& properties = control.getProperties();
    if (!showingMidi && !properties.contains(mirrorProperty))
        return;

    if (auto* slider = dynamic_cast<juce::Slider*>(&control)) {
        for (auto* child : slider->getChildren())
            if (auto* label = dynamic_cast<juce::Label*>(child); label != nullptr && label->isBeingEdited())
                return;
        slider->setValue(effective, juce::dontSendNotification);
    } else if (auto* combo = dynamic_cast<juce::ComboBox*>(&control)) {
        const auto* parameter = state.getParameter(id);
        const float selected = parameter->convertTo0to1(effective) * static_cast<float>(combo->getNumItems() - 1);
        combo->setSelectedItemIndex(juce::roundToInt(selected), juce::dontSendNotification);
    } else if (auto* button = dynamic_cast<juce::Button*>(&control)) {
        button->setToggleState(effective > 0.5f, juce::dontSendNotification);
    } else {
        return;
    }

    if (showingMidi)
        properties.set(mirrorProperty, true);
    else
        properties.remove(mirrorProperty);
}

class MidiCcControlBindings final : private juce::MouseListener {
public:
    MidiCcControlBindings(const juce::AudioProcessorValueTreeState& state, MidiCcMapping& mapping)
        : state_(state), mapping_(mapping) {}

    ~MidiCcControlBindings() override
    {
        for (const auto& binding : bindings_)
            if (binding.control != nullptr && binding.showPopup)
                binding.control->removeMouseListener(this);
    }

    void bind(juce::Component& control, juce::String id, bool showPopup = true)
    {
        bindings_.push_back({&control, std::move(id), showPopup});
        if (showPopup)
            control.addMouseListener(this, true);
    }

    void refresh() const
    {
        for (const auto& binding : bindings_)
            if (binding.control != nullptr)
                refreshMidiCcControl(*binding.control, binding.id, state_, mapping_);
    }

private:
    void mouseDown(const juce::MouseEvent& event) override
    {
        if (!event.mods.isPopupMenu()) return;
        for (const auto& binding : bindings_) {
            auto* control = binding.control.getComponent();
            if (control != nullptr && binding.showPopup
                && (event.originalComponent == control || control->isParentOf(event.originalComponent))) {
                mapping_.showMenu(binding.id, *control);
                return;
            }
        }
    }

    struct Binding {
        juce::Component::SafePointer<juce::Component> control;
        juce::String id;
        bool showPopup;
    };

    const juce::AudioProcessorValueTreeState& state_;
    MidiCcMapping& mapping_;
    std::vector<Binding> bindings_;
};
