/*
    Progrezzor as module.wasm: the original's processor, wrapped by the kit's plugin.cpp. PROGREZZOR_HEADLESS leaves out the
    editor, which is ui.wasm (editor.cpp). sync.h lists what the two exchange beside parameters and states.
*/

#include "sync.h"

#include <wclap_juce/plugin.h>

#include <clap/plugin-features.h>

#include <map>
#include <optional>

namespace
{
using namespace progrezzor_sync;

/** Runs on the main thread, while the audio thread may be processing. */
struct Page final : wclap_juce::PageExtension
{
    void receive (juce::AudioProcessor& processor, std::uint8_t type, const void* payload, std::size_t size) override
    {
        auto& p = static_cast<ProgrezzorProcessor&> (processor);
        const auto* bytes = static_cast<const std::uint8_t*> (payload);

        if (type == kBar && size > 5)
        {
            juce::MemoryInputStream in (payload, size, false);
            const auto step = (Step) in.readByte();
            const auto nextId = in.readInt();
            WebSync::applyBar (p, step, nextId, readProgression (in));
            knownVersion = p.getProgressionVersion();
            pageEditedState = true;
        }
        else if (type == kLoop && size == 1 + sizeof (engine::LoopSnapshot))
        {
            engine::LoopSnapshot loop;
            std::memcpy (&loop, bytes + 1, sizeof (loop));
            WebSync::publish (p, loop, bytes[0] != 0);
        }
        else if (type == kControls && size == sizeof (Controls))
        {
            Controls controls;
            std::memcpy (&controls, payload, sizeof (controls));
            const auto before = WebSync::readControls (p);
            pageEditedState = WebSync::apply (p, controls, true);
            WebSync::saveSettingsIfChanged (p, before);
        }
        else if (type == kPress && size == sizeof (Press))
        {
            Press press;
            std::memcpy (&press, payload, sizeof (press));
            lastHeld = juce::Time::getMillisecondCounter();
            if (press.isDown != 0)
            {
                if (WebSync::send (p, press))
                    pressed[press.source] = press;
            }
            else if (pressed.erase (press.source) > 0)
            {
                WebSync::send (p, press);
            }
        }
        else if (type == kPlay && size == 1)
        {
            WebSync::setRunning (p, bytes[0] != 0);
        }
        else if (type == kHolding)
        {
            lastHeld = juce::Time::getMillisecondCounter();
        }
    }

    void opened() override { justOpened = true; }

    void runMainThread (juce::AudioProcessor& processor) override
    {
        if (! pressed.empty() && (justOpened || juce::Time::getMillisecondCounter() - lastHeld > 1000)) // the page is gone
            releaseAll (static_cast<ProgrezzorProcessor&> (processor));
    }

    void update (juce::AudioProcessor& processor, const Sender& send) override
    {
        auto& p = static_cast<ProgrezzorProcessor&> (processor);

        if (std::exchange (justOpened, false))
        {
            auto controls = WebSync::readControls (p);
            controls.selectedBlock = -1; // a new editor has none, and nobody tries out a chord
            WebSync::apply (p, controls, false);
            while (WebSync::takeTrial (p) >= 0) {}
            knownVersion.reset();
            sentStatus.reset();
        }

        if (knownVersion != p.getProgressionVersion())
        {
            knownVersion = p.getProgressionVersion();
            sendSession (p, send);
        }

        if (const auto status = WebSync::readStatus (p); ! sentStatus || std::memcmp (&status, &*sentStatus, sizeof (status)) != 0)
        {
            sentStatus = status;
            send (kStatus, &status, sizeof (status));
        }

        for (int pad; (pad = WebSync::takeTrial (p)) >= 0;)
        {
            const auto byte = (std::uint8_t) pad;
            send (kTrial, &byte, 1);
        }
    }

private:
    void releaseAll (ProgrezzorProcessor& p)
    {
        for (auto& [source, press] : pressed)
        {
            press.isDown = 0;
            WebSync::send (p, press);
        }
        pressed.clear();
    }

    static void sendSession (ProgrezzorProcessor& p, const Sender& send)
    {
        juce::MemoryOutputStream out;
        const auto controls = WebSync::readControls (p);
        out.write (&controls, sizeof (controls));
        out.writeInt (WebSync::getNextId (p));
        write (out, p.getProgression());
        for (const auto* stack : { &WebSync::getUndo (p), &WebSync::getRedo (p) })
        {
            out.writeInt ((int) stack->size());
            for (const auto& progression : *stack)
                write (out, progression);
        }
        send (kSession, out.getData(), out.getDataSize());
    }

    std::map<int, Press> pressed; // by source
    std::uint32_t lastHeld = 0;
    std::optional<int> knownVersion; // the progression the page has
    std::optional<Status> sentStatus;
    bool justOpened = false;
};
} // namespace

std::unique_ptr<wclap_juce::PageExtension> wclap_juce::createPageExtension() { return std::make_unique<Page>(); }

const wclap_juce::PluginInfo& wclap_juce::getPluginInfo()
{
    static const char* const features[] = { CLAP_PLUGIN_FEATURE_NOTE_EFFECT, CLAP_PLUGIN_FEATURE_UTILITY, nullptr };

    static const PluginInfo info {
        "com.henrik.progrezzor",
        "Progrezzor",
        "Henrik Juhl",
        "https://github.com/travisdk/Progrezzor",
        JucePlugin_VersionString,
        "Chord pads and progressions as MIDI",
        features,
        "/ui/index.html",
        1100,
        560
    };

    return info;
}
