/*
    Progrezzor's editor as ui.wasm.

    The original editor runs on the original's processor, which never plays here. The kit's bridge carries the parameters and
    states. The rest is the glue in this file, see sync.h: the progression with undo and redo, the pads and blocks that are
    pressed, the user's settings, and what the engine plays.

    The editor is created once the module has sent its session.

    The exports at the end are called from webclap-ui.js.
*/

#include <emscripten.h>

#include <wclap_juce/editor.h>
#include <wclap_juce/editor_bridge.h>

#include "PluginEditor.h"
#include "WebFonts.h"
#include "sync.h"

#include <set>

EM_JS (void, wclap_js_send, (const void* data, int size), {
    const host = Module["webclapHost"];
    if (host && host.send) host.send (HEAPU8.slice (data, data + size));
});

namespace
{
using namespace progrezzor_sync;

struct App
{
    std::unique_ptr<juce::ScopedJuceInitialiser_GUI> juce;
    std::unique_ptr<ProgrezzorProcessor> processor;
    std::unique_ptr<juce::webclap::ProcessorBridge> bridge;
    std::unique_ptr<juce::AudioProcessorEditor> editor;

    // What the module has
    Controls controls {};
    engine::Progression progression;
    int version = 0, restartSerial = 0;
    size_t numUndo = 0, numRedo = 0;
    bool isRunning = false;

    std::set<int> pressed; // sources
    bool sessionReceived = false, isReceiving = false;
    int lastWidth = 0, lastHeight = 0;
    double pixelRatio = 1.0, startTime = -1.0;
};

App* app = nullptr;

void sendToHost (const void* data, size_t size) { wclap_js_send (data, (int) size); }

void createEditor()
{
    app->editor.reset (app->processor->createEditorIfNeeded());
    app->editor->setTopLeftPosition (0, 0);
    app->lastWidth = app->editor->getWidth();
    app->lastHeight = app->editor->getHeight();
    juce::webclap::setDesktop (app->lastWidth, app->lastHeight, app->pixelRatio);

    app->editor->addToDesktop (0);
    app->editor->setVisible (true);
    app->bridge->sendResize (app->lastWidth, app->lastHeight);
}

void followSize()
{
    const auto width = app->editor->getWidth(), height = app->editor->getHeight();

    if (width == app->lastWidth && height == app->lastHeight)
        return;

    app->lastWidth = width;
    app->lastHeight = height;
    app->bridge->sendResize (width, height);
}

//==============================================================================
/** The module has what is here now. */
void assumeSent()
{
    auto& p = *app->processor;
    if (const auto* loop = WebSync::takeLoop (p))
        app->restartSerial = loop->restartSerial;
    app->controls = WebSync::readControls (p);
    app->progression = p.getProgression();
    app->version = p.getProgressionVersion();
    app->numUndo = WebSync::getUndo (p).size();
    app->numRedo = WebSync::getRedo (p).size();
    app->isRunning = WebSync::isRunning (p);
}

Step findStep()
{
    const auto& p = *app->processor;
    const auto &undo = WebSync::getUndo (p), &redo = WebSync::getRedo (p);
    if (undo.size() + 1 == app->numUndo && redo.size() == app->numRedo + 1)
        return Step::undo;
    if (undo.size() == app->numUndo + 1)
        return redo.size() + 1 == app->numRedo ? Step::redo : Step::edit;
    // A full list keeps its size: then the last entry is what the module has
    const auto isEdit = undo.size() == app->numUndo && redo.empty() && ! undo.empty() && p.getProgression() != app->progression
                        && undo.back() == app->progression;
    return isEdit ? Step::edit : Step::live;
}

/** Called after every edit, before the next one, and once per frame. */
void sendEdits()
{
    auto& p = *app->processor;

    if (p.getProgressionVersion() != app->version)
    {
        juce::MemoryOutputStream out;
        out.writeByte ((char) findStep());
        out.writeInt (WebSync::getNextId (p));
        write (out, p.getProgression());
        app->bridge->sendPluginFrame (kBar, out.getData(), out.getDataSize());
        app->progression = p.getProgression();
        app->version = p.getProgressionVersion();
        app->numUndo = WebSync::getUndo (p).size();
        app->numRedo = WebSync::getRedo (p).size();
    }

    if (const auto* loop = WebSync::takeLoop (p))
    {
        juce::MemoryOutputStream out;
        out.writeByte (std::exchange (app->restartSerial, loop->restartSerial) != loop->restartSerial ? 1 : 0);
        out.write (loop, sizeof (*loop));
        app->bridge->sendPluginFrame (kLoop, out.getData(), out.getDataSize());
    }

    if (const auto controls = WebSync::readControls (p); controls != app->controls)
    {
        app->controls = controls;
        app->bridge->sendPluginFrame (kControls, &controls, sizeof (controls));
    }

    if (const auto isRunning = WebSync::isRunning (p); isRunning != app->isRunning)
    {
        app->isRunning = isRunning;
        const uint8_t byte = isRunning ? 1 : 0;
        app->bridge->sendPluginFrame (kPlay, &byte, 1);
    }

    for (Press press; WebSync::takePress (p, press);)
    {
        if (press.isDown != 0)
            app->pressed.insert (press.source);
        else
            app->pressed.erase (press.source);
        app->bridge->sendPluginFrame (kPress, &press, sizeof (press));
    }
}

void receiveSession (const juce::uint8* payload, size_t size)
{
    auto& p = *app->processor;
    Controls controls;
    if (size < sizeof (controls))
        return;

    juce::MemoryInputStream in (payload, size, false);
    in.read (&controls, sizeof (controls));
    const auto nextId = in.readInt();
    auto progression = readProgression (in);
    WebSync::Stack stacks[2];
    for (auto& stack : stacks)
        for (auto count = in.readInt(); --count >= 0 && in.getNumBytesRemaining() >= 4;)
            stack.push_back (readProgression (in));

    controls.selectedBlock = p.getSelectedBlock();
    WebSync::applySession (p, nextId, std::move (progression), std::move (stacks[0]), std::move (stacks[1]));
    WebSync::apply (p, controls, true);
    app->sessionReceived = true;
    assumeSent();
}

void receiveFrame (juce::uint8 type, const juce::uint8* payload, size_t size)
{
    if (type == kSession)
    {
        receiveSession (payload, size);
    }
    else if (type == kStatus && size == sizeof (Status))
    {
        Status status;
        std::memcpy (&status, payload, sizeof (status));
        WebSync::show (*app->processor, status);
        app->isRunning = status.internalRun != 0;
    }
    else if (type == kTrial && size == 1)
    {
        WebSync::queueTrial (*app->processor, payload[0]);
    }
}
} // namespace

extern "C"
{
EMSCRIPTEN_KEEPALIVE void wclap_ui_set_screen (int width, int height)
{
    juce::webclap::setScreenSize (width, height);
}

EMSCRIPTEN_KEEPALIVE int wclap_ui_init (double pixelRatio)
{
    if (app != nullptr)
        return 1;

    app = new App();
    app->pixelRatio = pixelRatio;

    juce::webclap::registerFont (WebFonts::DejaVuSans_ttf, (size_t) WebFonts::DejaVuSans_ttfSize, true);
    juce::webclap::registerFont (WebFonts::DejaVuSansBold_ttf, (size_t) WebFonts::DejaVuSansBold_ttfSize);
    juce::webclap::setDesktop (16, 16, pixelRatio);

    app->juce = std::make_unique<juce::ScopedJuceInitialiser_GUI>();
    app->processor = std::make_unique<ProgrezzorProcessor>();
    app->bridge = std::make_unique<juce::webclap::ProcessorBridge> (*app->processor, sendToHost);
    app->bridge->onRemoteState = assumeSent;
    app->bridge->onPluginFrame = receiveFrame;
    assumeSent();
    app->processor->onEdit = []
    {
        if (! app->isReceiving) // a state from the module
            sendEdits();
    };
    app->bridge->sendHello();
    return 1;
}

/** Returns the number of dirty rectangles to copy to the canvas. */
EMSCRIPTEN_KEEPALIVE int wclap_ui_frame (double timeMs)
{
    if (app == nullptr)
        return 0;

    if (app->startTime < 0)
        app->startTime = timeMs;

    // Without an answer from the module after a second, it shows the defaults
    if (app->editor == nullptr && (app->sessionReceived || timeMs - app->startTime > 1000.0))
        createEditor();

    const auto changed = juce::webclap::tick (timeMs);

    if (app->editor != nullptr)
    {
        followSize();
        sendEdits();
        if (! app->pressed.empty())
            app->bridge->sendPluginFrame (kHolding, nullptr, 0);
    }

    app->bridge->flush();

    return changed ? (int) juce::webclap::getDirtyRects().size() : 0;
}

EMSCRIPTEN_KEEPALIVE void wclap_ui_set_desktop (int width, int height, double pixelRatio)
{
    if (app != nullptr)
        app->pixelRatio = pixelRatio;

    juce::webclap::setDesktop (width, height, pixelRatio);
}

EMSCRIPTEN_KEEPALIVE const uint8_t* wclap_ui_framebuffer() { return juce::webclap::getFramebuffer(); }
EMSCRIPTEN_KEEPALIVE int wclap_ui_framebuffer_width()      { return juce::webclap::getFramebufferWidth(); }
EMSCRIPTEN_KEEPALIVE int wclap_ui_framebuffer_height()     { return juce::webclap::getFramebufferHeight(); }

/** x, y, width, height per rectangle, physical pixels. */
EMSCRIPTEN_KEEPALIVE const int* wclap_ui_dirty_rects()
{
    return reinterpret_cast<const int*> (juce::webclap::getDirtyRects().data());
}

EMSCRIPTEN_KEEPALIVE void wclap_ui_mouse (int type, float x, float y, int buttons, int modifiers)
{
    juce::webclap::mouse ((juce::webclap::MouseEventType) type, x, y, buttons, modifiers);
}

EMSCRIPTEN_KEEPALIVE int wclap_ui_wheel (float x, float y, float deltaX, float deltaY, int isSmooth, int modifiers)
{
    return juce::webclap::wheel (x, y, deltaX, deltaY, isSmooth != 0, modifiers) ? 1 : 0;
}

EMSCRIPTEN_KEEPALIVE int wclap_ui_key (int isDown, int keyCode, int textCharacter, int modifiers)
{
    return juce::webclap::key (isDown != 0, keyCode, (juce::juce_wchar) textCharacter, modifiers) ? 1 : 0;
}

EMSCRIPTEN_KEEPALIVE void wclap_ui_focus (int hasFocus) { juce::webclap::focus (hasFocus != 0); }

EMSCRIPTEN_KEEPALIVE void wclap_ui_clipboard (const char* utf8)
{
    juce::webclap::setClipboardText (juce::String::fromUTF8 (utf8));
}

/** A protocol frame from the DSP side (relayed by the host). */
EMSCRIPTEN_KEEPALIVE void wclap_ui_receive (const uint8_t* data, int size)
{
    if (app == nullptr)
        return;

    const juce::ScopedValueSetter<bool> receiving (app->isReceiving, true);
    app->bridge->receive (data, (size_t) size);
}

/** Parameter list as JSON, for test hosts that have no DSP module to ask. Not part of the protocol. */
EMSCRIPTEN_KEEPALIVE const char* wclap_ui_describe()
{
    static std::string json;

    if (app == nullptr)
        return "[]";

    juce::Array<juce::var> list;

    for (auto* parameter : app->processor->getParameters())
    {
        auto* object = new juce::DynamicObject();
        object->setProperty ("id", (juce::int64) juce::webclap::ProcessorBridge::clapIdFor (*parameter));
        object->setProperty ("name", parameter->getName (64));
        object->setProperty ("value", parameter->getValue());
        object->setProperty ("text", parameter->getCurrentValueAsText());
        list.add (juce::var (object));
    }

    json = juce::JSON::toString (juce::var (list), true).toStdString();
    return json.c_str();
}

/** Display text for a normalised value, for the same test hosts. */
EMSCRIPTEN_KEEPALIVE const char* wclap_ui_value_text (uint32_t clapId, double value)
{
    static std::string text;

    if (app == nullptr)
        return "";

    if (auto* parameter = app->bridge->findParameter (clapId))
        text = parameter->getText ((float) value, 32).toStdString();
    else
        text.clear();

    return text.c_str();
}
}
