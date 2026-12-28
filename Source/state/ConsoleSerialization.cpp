#include "ConsoleSerialization.h"
#include "EffectChainSerialization.h"
#include "OutputCalibrationSerialization.h"

#include <algorithm>
#include <charconv>
#include <cmath>
#include <limits>
#include <set>
#include <utility>

namespace
{
using Channels = juce::AudioChannelSet;
using Tree = juce::ValueTree;
using Result = juce::Result;

ConsoleChannelState speakerStrip (Channels::ChannelType speaker)
{
    ConsoleChannelState channel;
    channel.id = consoleSpeakerId (speaker);
    channel.name = channel.id.fromFirstOccurrenceOf (".", false, false);
    channel.kind = ConsoleChannelKind::speaker;
    channel.busFormat = ConsoleBusFormat::mono;
    channel.speaker = speaker;
    const auto label = channel.name;
    const auto colour = speaker == Channels::LFE ? 0xffc26c50u : speaker == Channels::centre ? 0xffd6a954u
        : label.startsWith ("T") ? 0xff8397abu : label.containsIgnoreCase ("s") ? 0xff489f9cu : 0xff718faa;
    channel.colour = juce::Colour (colour);
    return channel;
}

void ensureSpeaker (ConsoleState& state, Channels::ChannelType speaker)
{
    if (state.findChannel (consoleSpeakerId (speaker)) == nullptr)
    {
        const auto firstBus = std::find_if (state.channels.begin(), state.channels.end(),
            [] (const auto& channel) { return channel.kind != ConsoleChannelKind::speaker; });
        state.channels.insert (firstBus, speakerStrip (speaker));
    }
}

bool inRange (double value, double minimum, double maximum)
{
    return value >= minimum && value <= maximum;
}

Result validateChannel (const ConsoleChannelState& channel)
{
    if (channel.id.isEmpty() || channel.name.trim().isEmpty())
        return Result::fail ("A console channel needs an ID and a name.");
    if (channel.role != ConsoleBusRole::aux && channel.role != ConsoleBusRole::group)
        return Result::fail ("Unknown console bus role.");
    switch (channel.kind)
    {
        case ConsoleChannelKind::speaker:
            if (! isValidOutputChannelMix ({ channel.speaker }) || channel.id != consoleSpeakerId (channel.speaker)
                || channel.busFormat != ConsoleBusFormat::mono)
                return Result::fail ("Speaker strip has an invalid identity or format.");
            break;
        case ConsoleChannelKind::virtualBus:
            if (channel.id == "master" || channel.id == "none" || channel.id.startsWith ("speaker.")
                || (channel.busFormat != ConsoleBusFormat::stereo && channel.busFormat != ConsoleBusFormat::mono
                    && channel.busFormat != ConsoleBusFormat::outputLayout))
                return Result::fail ("Virtual channel has an invalid identity or format.");
            break;
        case ConsoleChannelKind::master:
            if (channel.id != "master" || channel.busFormat != ConsoleBusFormat::outputLayout
                || channel.outputRoute.targetChannelId != "none" || ! channel.sends.empty())
                return Result::fail ("Master must feed the monitor output directly.");
            break;
        default: return Result::fail ("Unknown console channel type.");
    }
    // Legacy speaker gain was linear [0, 2], including finite gains below the fader's -60 dB stop.
    const bool speaker = channel.kind == ConsoleChannelKind::speaker;
    if (! inRange (channel.trimDb, -24, 12)
        || ! inRange (channel.faderDb, speaker ? 20.0 * std::log10 (std::numeric_limits<float>::denorm_min()) : -60.0,
                     speaker ? juce::Decibels::gainToDecibels (2.0f) : 6.0f))
        return Result::fail ("Trim or fader gain is outside its range on " + channel.name + ".");
    if (! isValidOutputEqualizer (channel.equalizer))
        return Result::fail ("Invalid EQ band on " + channel.name + ".");
    return Result::ok();
}

template <typename T>
bool readNumber (const Tree& tree, const char* key, T& value)
{
    const auto text = tree[key].toString().toStdString();
    if constexpr (std::is_integral_v<T>)
    {
        const auto result = std::from_chars (text.data(), text.data() + text.size(), value);
        return result.ec == std::errc {} && result.ptr == text.data() + text.size();
    }
    else
    {
        char* end = nullptr;
        value = static_cast<T> (std::strtod (text.c_str(), &end));
        return ! text.empty() && end == text.data() + text.size() && std::isfinite (value);
    }
}

bool readBool (const Tree& tree, const char* key, bool& value)
{
    const auto s = tree[key].toString();
    if (s == "1" || s == "true") value = true;
    else if (s == "0" || s == "false") value = false;
    else return false;
    return true;
}

template <typename Enum>
bool readEnum (const Tree& tree, const char* key, Enum& value, Enum last)
{
    int i = 0;
    if (! readNumber (tree, key, i) || i < 0 || i > static_cast<int> (last)) return false;
    value = static_cast<Enum> (i);
    return true;
}

template <typename Route>
void writeRoute (Tree& tree, const Route& route)
{
    tree.setProperty ("target", route.targetChannelId, nullptr);
    tree.setProperty ("targetSlot", route.targetSlot, nullptr);
    tree.setProperty ("targetRightSlot", route.targetRightSlot, nullptr);
    tree.setProperty ("pan", route.pan, nullptr);
}

template <typename Route>
bool readRoute (const Tree& tree, Route& route)
{
    route.targetChannelId = tree["target"].toString();
    return route.targetChannelId.isNotEmpty() && readNumber (tree, "targetSlot", route.targetSlot)
        && readNumber (tree, "targetRightSlot", route.targetRightSlot) && readNumber (tree, "pan", route.pan);
}

Tree encodeChannel (const ConsoleChannelState& value)
{
    Tree channel ("Strip");
    channel.setProperty ("id", value.id, nullptr);
    channel.setProperty ("name", value.name, nullptr);
    channel.setProperty ("colour", value.colour.toString(), nullptr);
    channel.setProperty ("kind", static_cast<int> (value.kind), nullptr);
    channel.setProperty ("busFormat", static_cast<int> (value.busFormat), nullptr);
    channel.setProperty ("role", static_cast<int> (value.role), nullptr);
    channel.setProperty ("speaker", static_cast<int> (value.speaker), nullptr);
    channel.setProperty ("trimDb", value.trimDb, nullptr);
    channel.setProperty ("polarityInverted", value.polarityInverted, nullptr);
    channel.setProperty ("faderDb", value.faderDb, nullptr);
    channel.setProperty ("muted", value.muted, nullptr);
    channel.setProperty ("solo", value.solo, nullptr);
    channel.setProperty ("soloSafe", value.soloSafe, nullptr);
    writeRoute (channel, value.outputRoute);
    channel.appendChild (EffectChainSerialization::toValueTree (value.inserts), nullptr);
    channel.appendChild (OutputCalibrationSerialization::equalizerToValueTree (value.equalizer), nullptr);
    for (const auto& send : value.sends)
    {
        Tree tree ("Send", { { "id", send.id }, { "gainDb", send.gainDb }, { "enabled", send.enabled },
                             { "tap", static_cast<int> (send.tap) } });
        writeRoute (tree, send);
        channel.appendChild (tree, nullptr);
    }
    return channel;
}

Result decodeChannel (const Tree& tree, ConsoleChannelState& value, ConsoleSerialization::Document document)
{
    value.id = tree["id"].toString();
    value.name = tree["name"].toString();
    const auto colour = tree["colour"].toString();
    int speaker = 0;
    if (! tree.hasType ("Strip") || colour.isEmpty() || colour.length() > 8
        || ! colour.containsOnly ("0123456789abcdefABCDEF")
        || ! readEnum (tree, "kind", value.kind, ConsoleChannelKind::master)
        || ! readEnum (tree, "busFormat", value.busFormat, ConsoleBusFormat::outputLayout)
        || ! readEnum (tree, "role", value.role, ConsoleBusRole::aux)
        || ! readNumber (tree, "speaker", speaker) || ! readNumber (tree, "trimDb", value.trimDb)
        || ! readBool (tree, "polarityInverted", value.polarityInverted)
        || ! readNumber (tree, "faderDb", value.faderDb) || ! readBool (tree, "muted", value.muted)
        || ! readBool (tree, "solo", value.solo) || ! readBool (tree, "soloSafe", value.soloSafe)
        || ! readRoute (tree, value.outputRoute))
        return Result::fail ("Invalid console strip settings.");
    value.colour = juce::Colour::fromString (colour);
    value.speaker = static_cast<Channels::ChannelType> (speaker);
    bool hasEq = false, hasInserts = false;
    for (const auto child : tree)
    {
        if (child.hasType ("EffectChain") && ! hasInserts)
        {
            const auto result = ConsoleSerialization::readInserts (child, value.inserts, document);
            if (result.failed()) return result;
            hasInserts = true;
        }
        else if (child.hasType ("Equalizer") && ! hasEq)
        {
            if (! OutputCalibrationSerialization::readEqualizer (child, value.equalizer))
                return Result::fail ("Invalid strip equalizer.");
            hasEq = true;
        }
        else if (child.hasType ("Send"))
        {
            ConsoleSendState send;
            send.id = child["id"].toString();
            if (value.sends.size() >= maximumConsoleSends || ! readRoute (child, send)
                || ! readNumber (child, "gainDb", send.gainDb) || ! readBool (child, "enabled", send.enabled)
                || ! readEnum (child, "tap", send.tap, ConsoleSendTap::postFader))
                return Result::fail ("Invalid console send.");
            value.sends.push_back (std::move (send));
        }
        else return Result::fail ("Unexpected or repeated section in console strip.");
    }
    return hasEq && hasInserts ? Result::ok() : Result::fail ("Missing console EQ or inserts.");
}
}

ConsoleChannelState* ConsoleState::findChannel (const ConsoleChannelId& id)
{
    return const_cast<ConsoleChannelState*> (std::as_const (*this).findChannel (id));
}

const ConsoleChannelState* ConsoleState::findChannel (const ConsoleChannelId& id) const
{
    const auto it = std::find_if (channels.begin(), channels.end(), [&] (const auto& c) { return c.id == id; });
    return it == channels.end() ? nullptr : &*it;
}

ConsoleChannelId consoleSpeakerId (Channels::ChannelType speaker)
{
    return "speaker." + (speaker == Channels::LFE ? juce::String ("LFE") : Channels::getAbbreviatedChannelTypeName (speaker));
}

ConsoleState makeDefaultConsoleState()
{
    ConsoleState state;
    for (const auto type : toAudioChannelSet (OutputLayout::nineOneSix).getChannelTypes())
        state.channels.push_back (speakerStrip (type));
    ConsoleChannelState master;
    master.id = "master";
    master.kind = ConsoleChannelKind::master;
    master.name = "Master";
    master.colour = juce::Colour (0xffaaa18bu);
    master.busFormat = ConsoleBusFormat::outputLayout;
    master.outputRoute.targetChannelId = "none";
    state.channels.push_back (std::move (master));
    return state;
}

void ensureConsoleSpeakersForLayout (ConsoleState& state, OutputLayout layout)
{
    for (const auto type : toAudioChannelSet (layout).getChannelTypes())
        ensureSpeaker (state, type);
}

int consoleChannelWidth (const ConsoleChannelState& channel, OutputLayout layout)
{
    if (channel.kind == ConsoleChannelKind::speaker) return 1;
    if (channel.kind == ConsoleChannelKind::master || channel.busFormat == ConsoleBusFormat::outputLayout)
        return getChannelCount (layout);
    return channel.busFormat == ConsoleBusFormat::mono ? 1 : 2;
}

int resolveConsoleSlot (int slot, OutputLayout layout)
{
    if (slot < maximumOutputChannels) return slot;
    const int index = toAudioChannelSet (layout).getChannelIndexForType (
        static_cast<Channels::ChannelType> (slot - maximumOutputChannels));
    return index >= 0 ? index : -2;
}

void anchorConsoleRoutes (ConsoleState& state, OutputLayout layout)
{
    const auto speakers = toAudioChannelSet (layout);
    for (auto& source : state.channels)
    {
        const auto anchor = [&] (auto& route)
        {
            const auto* target = state.findChannel (route.targetChannelId);
            if (target == nullptr || target->busFormat != ConsoleBusFormat::outputLayout) return;
            const auto width = consoleChannelWidth (source, layout);
            if (width == 1 && speakers.size() == 2 && route.targetSlot == 2 && route.targetRightSlot == -1)
            {
                route.targetSlot = 0;
                route.targetRightSlot = 1;
            }
            if (route.targetSlot < 0 || route.targetSlot >= speakers.size()) return;
            if (width == 2 && route.targetRightSlot == -1)
            {
                if (route.targetSlot + 1 >= speakers.size()) return;
                route.targetRightSlot = route.targetSlot + 1;
            }
            const auto logicalSlot = [&] (int index)
            {
                return maximumOutputChannels + static_cast<int> (speakers.getTypeOfChannel (index));
            };
            route.targetSlot = logicalSlot (route.targetSlot);
            if (juce::isPositiveAndBelow (route.targetRightSlot, speakers.size()))
                route.targetRightSlot = logicalSlot (route.targetRightSlot);
        };
        anchor (source.outputRoute);
        for (auto& send : source.sends) anchor (send);
    }
}

Result validateConsoleState (const ConsoleState& state, OutputLayout layout)
{
    if (state.schemaVersion != 2 || state.findChannel ("master") == nullptr
        || state.findChannel (state.selectedChannelId) == nullptr)
        return Result::fail ("Console version, Master or selected strip is invalid.");
    std::set<ConsoleChannelId> ids;
    int busCount = 0;
    const size_t n = state.channels.size();
    std::vector<std::vector<size_t>> edges (n);
    const auto active = toAudioChannelSet (layout);
    for (size_t i = 0; i < n; ++i)
    {
        const auto& source = state.channels[i];
        const auto channelValidation = validateChannel (source);
        if (channelValidation.failed()) return channelValidation;
        if (! ids.insert (source.id).second) return Result::fail ("Duplicate console channel ID: " + source.id);
        if (source.kind == ConsoleChannelKind::virtualBus && ++busCount > maximumConsoleVirtualChannels)
            return Result::fail ("The console supports up to 16 virtual channels.");
        const auto checkEdge = [&] (const auto& route, bool send) -> Result
        {
            if (! send && route.targetChannelId == "none") return Result::ok();
            const auto* target = state.findChannel (route.targetChannelId);
            if (target == nullptr || (target->kind != ConsoleChannelKind::virtualBus
                && (send || target->kind != ConsoleChannelKind::master)))
                return Result::fail ("Choose a valid destination for " + source.name + ".");
            const int from = consoleChannelWidth (source, layout);
            const bool dormant = source.kind == ConsoleChannelKind::speaker && active.getChannelIndexForType (source.speaker) < 0;
            const int to = dormant && target->busFormat == ConsoleBusFormat::outputLayout
                ? maximumOutputChannels : consoleChannelWidth (*target, layout);
            if (from > to)
                return Result::fail ("Cannot route " + source.name + juce::String::fromUTF8 (" → ") + target->name
                                     + ": choose a bus with at least " + juce::String (from) + " channels.");
            const auto resolve = [&] (int slot)
            {
                if (target->busFormat != ConsoleBusFormat::outputLayout || slot < maximumOutputChannels) return slot;
                if (dormant)
                {
                    const auto logical = static_cast<Channels::ChannelType> (slot - maximumOutputChannels);
                    return isValidOutputChannelMix ({ logical }) ? 0 : -2;
                }
                return resolveConsoleSlot (slot, layout);
            };
            const bool customPair = route.targetRightSlot >= 0;
            const int first = resolve (route.targetSlot), right = resolve (route.targetRightSlot);
            const int maxSlot = ! customPair && from == 1 && to == 2 ? 2 : to - 1;
            const bool missingRight = from == 2 && ! customPair && first == to - 1;
            if (first == -2 || right == -2)
                return Result::fail ("The selected speaker for " + source.name + " is unavailable in " + outputLayoutDisplayName (layout) + ".");
            if (missingRight || ! inRange (route.pan, -1, 1) || first < -1 || first > maxSlot
                || right < -1 || right >= to || (customPair && (first < 0 || route.targetSlot == route.targetRightSlot
                    || (! dormant && first == right))))
                return Result::fail ("Invalid destination speaker mapping on " + source.name + ".");
            const auto j = static_cast<size_t> (target - state.channels.data());
            edges[i].push_back (j);
            return Result::ok();
        };
        if (auto r = checkEdge (source.outputRoute, false); r.failed()) return r;
        std::set<juce::String> sendIds;
        if (source.sends.size() > maximumConsoleSends) return Result::fail ("A strip supports up to eight sends.");
        for (const auto& send : source.sends)
        {
            if (send.id.isEmpty() || ! sendIds.insert (send.id).second || ! inRange (send.gainDb, -60, 6)
                || (send.tap != ConsoleSendTap::preFader && send.tap != ConsoleSendTap::postFader))
                return Result::fail ("Send ID, tap or gain is invalid on " + source.name + ".");
            if (auto r = checkEdge (send, true); r.failed()) return r;
        }
    }
    for (const auto type : toAudioChannelSet (OutputLayout::nineOneSix).getChannelTypes())
        if (state.findChannel (consoleSpeakerId (type)) == nullptr) return Result::fail ("Missing canonical speaker strip.");
    for (const auto type : toAudioChannelSet (layout).getChannelTypes())
        if (state.findChannel (consoleSpeakerId (type)) == nullptr) return Result::fail ("Missing active speaker strip.");
    enum Visit { unseen, visiting, finished };
    std::vector<Visit> marks (n, unseen);
    const auto visit = [&] (auto& self, size_t i) -> Result
    {
        marks[i] = visiting;
        for (const auto j : edges[i])
        {
            if (marks[j] == visiting)
                return Result::fail ("Cannot route " + state.channels[i].name + juce::String::fromUTF8 (" → ") + state.channels[j].name
                                     + ": this would create a feedback loop.");
            if (marks[j] == unseen)
                if (auto status = self (self, j); status.failed()) return status;
        }
        marks[i] = finished;
        return Result::ok();
    };
    for (size_t i = 0; i < n; ++i)
        if (marks[i] == unseen)
            if (auto status = visit (visit, i); status.failed()) return status;
    return Result::ok();
}

ConsoleState ConsoleSerialization::migrateLegacy (const std::vector<OutputChannelMix>& mixes, const EffectChainState& chain,
                                                 OutputLayout layout)
{
    auto result = makeDefaultConsoleState();
    ensureConsoleSpeakersForLayout (result, layout);
    for (const auto& mix : mixes)
    {
        if (! isValidOutputChannelMix (mix) || mix == OutputChannelMix { mix.channel }) continue;
        ensureSpeaker (result, mix.channel);
        auto& ch = *result.findChannel (consoleSpeakerId (mix.channel));
        ch.faderDb = mix.gain == 0.0f ? -60.0f : 20.0f * std::log10 (mix.gain);
        if (mix.gain > 0.0f && juce::exactlyEqual (ch.faderDb, -60.0f))
            ch.faderDb = std::nextafter (-60.0f, -std::numeric_limits<float>::infinity());
        ch.muted = mix.muted;
        ch.solo = mix.solo;
    }
    for (const auto& slot : chain.getSlots())
    {
        ConsoleChannelId id = "master";
        if (slot.scope.size() == 1 && isValidOutputChannelMix ({ slot.scope.front() }))
        {
            ensureSpeaker (result, slot.scope.front());
            id = consoleSpeakerId (slot.scope.front());
        }
        auto& inserts = result.findChannel (id)->inserts;
        inserts.addSlotWithId (slot.id, slot.pluginName, slot.pluginFormat, slot.pluginIdentifier);
        auto& migrated = *inserts.getSlotById (slot.id);
        migrated = slot;
        if (id != "master") migrated.scope.clear();
    }
    return result;
}

void ConsoleSerialization::appendTo (Tree& parent, const ConsoleState& state)
{
    parent.setProperty ("consoleSchemaVersion", state.schemaVersion, nullptr);
    Tree tree ("Console");
    tree.setProperty ("selectedChannelId", state.selectedChannelId, nullptr);
    tree.setProperty ("inspectorExpanded", state.inspectorExpanded, nullptr);
    tree.setProperty ("showPreRack", state.showPreRack, nullptr);
    tree.setProperty ("showEqMiniRack", state.showEqMiniRack, nullptr);
    tree.setProperty ("showInsertsRack", state.showInsertsRack, nullptr);
    tree.setProperty ("showSendsRack", state.showSendsRack, nullptr);
    tree.setProperty ("showRoutingRack", state.showRoutingRack, nullptr);
    for (const auto& channel : state.channels) tree.appendChild (encodeChannel (channel), nullptr);
    parent.appendChild (tree, nullptr);
}

Result ConsoleSerialization::read (const Tree& parent, OutputLayout layout, ConsoleState& result, Document document)
{
    ConsoleState state;
    const auto tree = parent.getChildWithName ("Console");
    if (std::count_if (parent.begin(), parent.end(), [] (const auto& child) { return child.hasType ("Console"); }) != 1)
        return Result::fail ("Expected one console section.");
    if (! readNumber (parent, "consoleSchemaVersion", state.schemaVersion) || state.schemaVersion != 2)
        return Result::fail ("Unsupported or missing console schema version.");
    state.selectedChannelId = tree["selectedChannelId"].toString();
    if (! readBool (tree, "inspectorExpanded", state.inspectorExpanded)
        || ! readBool (tree, "showPreRack", state.showPreRack) || ! readBool (tree, "showEqMiniRack", state.showEqMiniRack)
        || ! readBool (tree, "showInsertsRack", state.showInsertsRack) || ! readBool (tree, "showSendsRack", state.showSendsRack)
        || ! readBool (tree, "showRoutingRack", state.showRoutingRack))
        return Result::fail ("Invalid console rack settings.");
    const auto maxStrips = defaultOutputChannelMix().size() + maximumConsoleVirtualChannels + 1;
    if (static_cast<size_t> (tree.getNumChildren()) > maxStrips) return Result::fail ("Too many console strips.");
    for (const auto child : tree)
    {
        ConsoleChannelState channel;
        auto status = decodeChannel (child, channel, document);
        if (status.failed()) return status;
        state.channels.push_back (std::move (channel));
    }
    const auto valid = validateConsoleState (state, layout);
    if (valid.wasOk())
    {
        anchorConsoleRoutes (state, layout);
        result = std::move (state);
    }
    return valid;
}
