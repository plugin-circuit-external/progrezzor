/*
    What the editor (ui.wasm) and the engine (module.wasm) exchange beside parameters and states. Both sides hold a complete
    ProgrezzorProcessor. The editor's never plays: it is what the editor edits and shows.

        session    module -> UI   Session: when a page opens and after a state was loaded. The state itself comes from the kit, this
                                  has what isn't in it: the blocks' identities, undo and redo, the settings of the user
        status     module -> UI   Status, when it has changed
        trial      module -> UI   u8 pad, played while a block is selected
        bar        UI -> module   u8 Step, i32 next identity, the progression
        loop       UI -> module   u8 1 = restart, engine::LoopSnapshot: what the loop plays, with a chord that is tried out
        controls   UI -> module   Controls, when they have changed
        press      UI -> module   Press: a pad or a block goes down or up
        play       UI -> module   u8: the plug-in's own clock runs
        holding    UI -> module   nothing: once per frame while something is pressed. Without it the module lets go after a second

    Everything here runs on the main thread.
*/

#pragma once

#include "PluginProcessor.h"

#include <wclap_juce/protocol.h>

#include <cstring>
#include <type_traits>

/** What the editor shows of the engine. */
struct Status
{
    uint64_t sounding[2], heldKeys[2];
    double barBeats;
    uint32_t lit, historyCount;
    int32_t history[32];
    int32_t playingBlock, lastPreviewVoice;
    uint8_t hostIsPlaying, internalRun, reserved[6];
};

/** What the editor sets beside parameters and the progression. */
struct Controls
{
    int32_t selectedBlock, homeOctave, lastSuggestion;
    int32_t padVariant[ProgrezzorProcessor::kNumPads];
    uint8_t isLearning, learnHints, showTooltips, suggestInversions;
    uint8_t isSuggestion, reserved[3]; // the bar is still the last suggestion

    bool operator!= (const Controls& other) const { return std::memcmp (this, &other, sizeof (*this)) != 0; }
};

struct Press
{
    int32_t source, pad;
    engine::Chord chord;
    int32_t isDown;
};

static_assert (std::is_trivially_copyable_v<engine::LoopSnapshot> && std::is_trivially_copyable_v<Press>);

/** What happened to the progression, for undo and redo. */
enum class Step : uint8_t { live, edit, undo, redo };

namespace progrezzor_sync
{
enum Frame : uint8_t
{
    kSession = juce::webclap::protocol::firstPluginType,
    kStatus,
    kTrial,
    kBar,
    kLoop,
    kControls,
    kPress,
    kPlay,
    kHolding
};

inline void write (juce::MemoryOutputStream& out, const engine::Progression& progression)
{
    out.writeInt ((int) progression.size());
    for (const auto& block : progression)
    {
        out.writeInt (block.id);
        out.writeDouble (block.beats);
        for (const auto value : { block.chord.root, (int) block.chord.type, block.chord.inversion, block.chord.octave,
                                  (block.locked ? 1 : 0) | (block.disabled ? 2 : 0) | (block.rest ? 4 : 0) })
            out.writeByte ((char) value);
    }
}

inline engine::Progression readProgression (juce::MemoryInputStream& in)
{
    engine::Progression progression;
    const auto count = juce::jlimit (0, engine::kMaxBlocks, in.readInt());
    for (int i = 0; i < count && in.getNumBytesRemaining() >= 17; ++i)
    {
        engine::Block block;
        block.id = in.readInt();
        block.beats = juce::jlimit (engine::kMinBlockBeats, engine::kMaxBlockBeats, in.readDouble());
        block.chord.root = engine::wrap12 (in.readByte());
        block.chord.type = (engine::ChordType) juce::jlimit (0, engine::kNumChordTypes - 1, (int) in.readByte());
        block.chord.inversion = juce::jlimit (engine::kAutoInversion, 4, (int) in.readByte());
        block.chord.octave = juce::jlimit (-engine::kMaxOctaveShift, engine::kMaxOctaveShift, (int) in.readByte());
        const auto flags = in.readByte();
        block.locked = (flags & 1) != 0;
        block.disabled = (flags & 2) != 0;
        block.rest = (flags & 4) != 0;
        progression.push_back (block);
    }
    return progression;
}
} // namespace progrezzor_sync

/** A friend of the processor: what the two sides copy has no setters, or setters that do more. */
struct WebSync
{
    using Processor = ProgrezzorProcessor;
    using Stack = std::vector<engine::Progression>;

    //==============================================================================
    static Status readStatus (const Processor& p)
    {
        Status s {};
        for (size_t i = 0; i < 2; ++i)
        {
            s.sounding[i] = p.soundingMask[i].load();
            s.heldKeys[i] = p.heldKeys[i].load();
        }
        s.barBeats = p.hostBarBeats.load();
        s.lit = p.lit.load();
        s.historyCount = p.historyCount.load (std::memory_order_acquire);
        for (size_t i = 0; i < 32; ++i)
            s.history[i] = p.history[i].load();
        s.playingBlock = p.playingBlock.load();
        s.lastPreviewVoice = p.lastPreviewVoice.load();
        s.hostIsPlaying = p.hostIsPlaying.load();
        s.internalRun = p.internalRun.load();
        return s;
    }

    static void show (Processor& p, const Status& s)
    {
        for (size_t i = 0; i < 2; ++i)
        {
            p.soundingMask[i].store (s.sounding[i]);
            p.heldKeys[i].store (s.heldKeys[i]);
        }
        p.hostBarBeats.store (s.barBeats);
        p.lit.store (s.lit);
        for (size_t i = 0; i < 32; ++i)
            p.history[i].store (s.history[i]);
        p.historyCount.store (s.historyCount, std::memory_order_release);
        p.playingBlock.store (s.playingBlock);
        p.lastPreviewVoice.store (s.lastPreviewVoice);
        p.hostIsPlaying.store (s.hostIsPlaying != 0);
        p.internalRun.store (s.internalRun != 0);
    }

    //==============================================================================
    static Controls readControls (const Processor& p)
    {
        Controls c {};
        c.selectedBlock = p.selectedBlock.load();
        c.homeOctave = p.homeOctave.load();
        c.lastSuggestion = p.lastSuggestion;
        for (size_t i = 0; i < Processor::kNumPads; ++i)
            c.padVariant[i] = p.padVariant[i].load();
        c.isLearning = p.learnOn.load();
        c.learnHints = p.learnHints.load();
        c.showTooltips = p.showTooltips.load();
        c.suggestInversions = p.suggestInversions.load();
        c.isSuggestion = p.progressionVersion.load() == p.generatedVersion;
        return c;
    }

    /** Returns whether the state changes with it. */
    static bool apply (Processor& p, const Controls& c, bool withVariants)
    {
        const auto before = readControls (p);
        p.selectedBlock.store (juce::jlimit (-1, engine::kMaxBlocks - 1, (int) c.selectedBlock));
        p.homeOctave.store (juce::jlimit (-engine::kMaxHomeOctave, engine::kMaxHomeOctave, (int) c.homeOctave));
        p.lastSuggestion = c.lastSuggestion;
        p.learnOn.store (c.isLearning != 0);
        p.learnHints.store (c.learnHints != 0);
        p.showTooltips.store (c.showTooltips != 0);
        p.suggestInversions.store (c.suggestInversions != 0);
        p.generatedVersion = c.isSuggestion != 0 ? p.progressionVersion.load() : -1;

        if (! withVariants || std::memcmp (before.padVariant, c.padVariant, sizeof (c.padVariant)) == 0)
            return false;

        for (size_t i = 0; i < Processor::kNumPads; ++i)
            p.padVariant[i].store (c.padVariant[i]);
        ++p.variantVersion;
        return true;
    }

    static void saveSettingsIfChanged (const Processor& p, const Controls& before)
    {
        const auto now = readControls (p);
        if (now.homeOctave != before.homeOctave || now.learnHints != before.learnHints || now.showTooltips != before.showTooltips
            || now.suggestInversions != before.suggestInversions)
            p.writeSettings();
    }

    //==============================================================================
    static int getNextId (const Processor& p) { return p.nextBlockId; }
    static const Stack& getUndo (const Processor& p) { return p.undoStack; }
    static const Stack& getRedo (const Processor& p) { return p.redoStack; }

    /** Module: the editor has changed the progression. What the loop plays comes separately. */
    static void applyBar (Processor& p, Step step, int nextId, engine::Progression progression)
    {
        auto move = [&p] (Stack& from, Stack& to)
        {
            to.push_back (p.progression);
            if (! from.empty())
                from.pop_back();
        };
        if (step == Step::undo)
            move (p.undoStack, p.redoStack);
        else if (step == Step::redo)
            move (p.redoStack, p.undoStack);
        else if (step == Step::edit)
        {
            p.undoStack.push_back (p.progression);
            p.redoStack.clear();
        }
        if (p.undoStack.size() > Processor::kMaxUndo)
            p.undoStack.erase (p.undoStack.begin());

        p.progression = std::move (progression);
        p.nextBlockId = nextId;
        ++p.progressionVersion;
    }

    /** Editor: the same progression with the module's identities, and its undo and redo. */
    static void applySession (Processor& p, int nextId, engine::Progression progression, Stack undo, Stack redo)
    {
        const auto isNew = progression != p.progression;
        p.progression = std::move (progression);
        p.nextBlockId = nextId;
        p.undoStack = std::move (undo);
        p.redoStack = std::move (redo);
        if (isNew)
            ++p.progressionVersion;
    }

    //==============================================================================
    /** Editor: what the loop is to play now, null if nothing has been published since the last call. */
    static const engine::LoopSnapshot* takeLoop (Processor& p) { return p.loopBuffer.update() ? &p.loopBuffer.read() : nullptr; }

    /** Module: hands it to the audio thread. */
    static void publish (Processor& p, const engine::LoopSnapshot& loop, bool restart)
    {
        auto& slot = p.loopBuffer.writeSlot();
        slot = loop;
        slot.count = juce::jlimit (0, engine::kMaxBlocks, slot.count);
        if (restart)
            ++p.restartSerial;
        slot.restartSerial = p.restartSerial;
        p.loopBuffer.publish();
    }

    //==============================================================================
    /** Editor: the next press or release for the module. */
    static bool takePress (Processor& p, Press& press)
    {
        const auto read = p.fifo.read (1);
        if (read.blockSize1 + read.blockSize2 == 0)
            return false;
        const auto& event = p.queue[(size_t) (read.blockSize1 > 0 ? read.startIndex1 : read.startIndex2)];
        press = { event.source, event.pad, event.chord, event.down ? 1 : 0 };
        return true;
    }

    /** Module: false if it was dropped. Half of the queue is kept for releases, which must never be. */
    static bool send (Processor& p, const Press& press)
    {
        if (press.source < 0 || press.source >= engine::NoteTracker::loopSource() || press.pad >= Processor::kNumPads
            || (press.isDown != 0 && p.fifo.getFreeSpace() < Processor::kQueueSize / 2))
            return false;
        p.sendGuiEvent ({ press.source, press.isDown != 0, press.pad, press.chord });
        return true;
    }

    /** Module: the next pad that was played with a block selected, -1 for none. */
    static int takeTrial (Processor& p)
    {
        const auto read = p.trialFifo.read (1);
        return read.blockSize1 + read.blockSize2 == 0 ? -1 : p.trialQueue[(size_t) (read.blockSize1 > 0 ? read.startIndex1 : read.startIndex2)];
    }

    /** Editor: the original's pollTrial() takes it from here. */
    static void queueTrial (Processor& p, int pad)
    {
        const auto write = p.trialFifo.write (1);
        if (write.blockSize1 + write.blockSize2 > 0)
            p.trialQueue[(size_t) (write.blockSize1 > 0 ? write.startIndex1 : write.startIndex2)] = pad;
    }

    static bool isRunning (const Processor& p) { return p.internalRun.load(); }

    static void setRunning (Processor& p, bool shouldRun)
    {
        if (! p.hostIsPlaying.load())
            p.internalRun.store (shouldRun);
    }
};
