// SPDX-FileCopyrightText: 2026 CNRS
// SPDX-FileContributor: Julien Bayle, PRISM <https://www.prism.cnrs.fr/>

#pragma once
#include "GainProcessor.h"

// The generic editor of JUCE, and under it the publish mode (kept in the state
// of the plugin) and a status line: who publishes, the name and the ports of
// the server, the instance ID, the strikes dropped.
class GainEditor final
    : public juce::AudioProcessorEditor
    , private juce::Timer
{
public:
  explicit GainEditor(GainProcessor& p)
      : AudioProcessorEditor{p}
      , m_processor{p}
      , m_generic{p}
  {
    addAndMakeVisible(m_generic);

    m_publish_label.setText("Publish", juce::dontSendNotification);
    addAndMakeVisible(m_publish_label);
    m_publish.addItem("Auto", 1);
    m_publish.addItem("Yes", 2);
    m_publish.addItem("No", 3);
    m_publish.onChange = [this] {
      auto o = m_processor.server().get_options();
      switch(m_publish.getSelectedId())
      {
        case 2:
          o.publish_mode = ossia::juce::publish::yes;
          break;
        case 3:
          o.publish_mode = ossia::juce::publish::no;
          break;
        default:
          o.publish_mode = ossia::juce::publish::automatic;
          break;
      }
      m_processor.server().set_options(o);
      refresh();
    };
    addAndMakeVisible(m_publish);

    m_status.setFont(juce::FontOptions{12.f});
    m_status.setJustificationType(juce::Justification::topLeft);
    addAndMakeVisible(m_status);

    setSize(std::max(m_generic.getWidth(), 460), m_generic.getHeight() + 80);
    refresh();
    startTimerHz(4);
  }

  void resized() override
  {
    auto r = getLocalBounds();
    m_generic.setBounds(r.removeFromTop(m_generic.getHeight()));
    auto row = r.removeFromTop(28).reduced(6, 2);
    m_publish_label.setBounds(row.removeFromLeft(70));
    m_publish.setBounds(row.removeFromLeft(120));
    m_status.setBounds(r.reduced(6, 2));
  }

private:
  void timerCallback() override { refresh(); }

  void refresh()
  {
    auto& s = m_processor.server();
    switch(s.get_options().publish_mode)
    {
      case ossia::juce::publish::yes:
        m_publish.setSelectedId(2, juce::dontSendNotification);
        break;
      case ossia::juce::publish::no:
        m_publish.setSelectedId(3, juce::dontSendNotification);
        break;
      default:
        m_publish.setSelectedId(1, juce::dontSendNotification);
        break;
    }
    const char* who = "none";
    switch(s.who_publishes())
    {
      case ossia::juce::publisher::plugin:
        who = "plugin";
        break;
      case ossia::juce::publisher::host:
        who = "host";
        break;
      case ossia::juce::publisher::plugin_and_host:
        who = "plugin+host";
        break;
      default:
        break;
    }
    juce::String text;
    text << "Published by: " << who;
    if(s.running())
      text << "    server \"" << juce::String{s.name()} << "\", OSC " << int(s.osc_port())
           << ", WS " << int(s.ws_port());
    text << "\nInstance: " << juce::String{s.instance_id()}
         << "    strikes dropped: " << juce::String{(juce::int64)m_processor.strikes_dropped()};
    m_status.setText(text, juce::dontSendNotification);
  }

  GainProcessor& m_processor;
  juce::GenericAudioProcessorEditor m_generic;
  juce::Label m_publish_label;
  juce::ComboBox m_publish;
  juce::Label m_status;
};
