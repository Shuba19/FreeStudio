#include "freestudio/midi/ControllerProfile.hpp"

#include <algorithm>
#include <cctype>
#include <cstdlib>
#include <fstream>
#include <sstream>

namespace freestudio::midi {

namespace {

std::string lower(std::string_view s)
{
    std::string out(s);
    std::transform(out.begin(), out.end(), out.begin(),
                   [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
    return out;
}

constexpr std::pair<EncoderMode, std::string_view> kModes[] = {
    {EncoderMode::Absolute, "absolute"},
    {EncoderMode::RelativeTwos, "relative-twos"},
    {EncoderMode::RelativeOffset, "relative-offset"},
    {EncoderMode::RelativeSignBit, "relative-signbit"},
};

constexpr std::pair<ControlRole, std::string_view> kRoles[] = {
    {ControlRole::Generic, "generic"},
    {ControlRole::NoteRepeat, "noteRepeat"},
    {ControlRole::NoteRepeatLatch, "noteRepeatLatch"},
    {ControlRole::FullLevel, "fullLevel"},
    {ControlRole::SixteenLevels, "sixteenLevels"},
    {ControlRole::BankA, "bankA"},
    {ControlRole::BankB, "bankB"},
    {ControlRole::BankC, "bankC"},
    {ControlRole::BankD, "bankD"},
    {ControlRole::BankNext, "bankNext"},
    {ControlRole::BankPrev, "bankPrev"},
    {ControlRole::RepeatRate, "repeatRate"},
};

constexpr std::pair<SourceType, std::string_view> kSourceTypes[] = {
    {SourceType::CC, "cc"},
    {SourceType::Note, "note"},
    {SourceType::PitchBend, "pitchbend"},
    {SourceType::ChannelPressure, "pressure"},
};

/// JSON channels are 1-based like the hardware's display; "any" or absent means any.
int channelFromJson(const json::Value& v, int def, const std::string& field, std::vector<ProfileError>& errors)
{
    if (v.isNull()) return def;
    if (v.isString() && v.asString() == "any") return kAnyChannel;
    if (!v.isNumber() || v.asInt() < 1 || v.asInt() > 16) {
        errors.push_back({field, "channel must be 1-16 or \"any\""});
        return def;
    }
    return v.asInt() - 1;
}

json::Value channelToJson(int ch) { return ch == kAnyChannel ? json::Value("any") : json::Value(ch + 1); }

bool byte7(const json::Value& v, std::uint8_t& out)
{
    if (!v.isNumber()) return false;
    const int n = v.asInt();
    if (n < 0 || n > 127 || v.asNumber() != n) return false;
    out = static_cast<std::uint8_t>(n);
    return true;
}

} // namespace

std::string_view toString(EncoderMode m)
{
    for (auto [k, s] : kModes) if (k == m) return s;
    return "absolute";
}

std::optional<EncoderMode> encoderModeFromString(std::string_view s)
{
    for (auto [k, n] : kModes) if (n == s) return k;
    return std::nullopt;
}

std::string_view toString(ControlRole r)
{
    for (auto [k, s] : kRoles) if (k == r) return s;
    return "generic";
}

std::optional<ControlRole> controlRoleFromString(std::string_view s)
{
    for (auto [k, n] : kRoles) if (n == s) return k;
    return std::nullopt;
}

bool MidiSource::matches(const MidiMessage& m) const noexcept
{
    const auto s = sourceOf(m);
    if (!s || s->type != type) return false;
    if (channel != kAnyChannel && s->channel != channel) return false;
    if (type == SourceType::CC || type == SourceType::Note) return s->number == number;
    return true;
}

std::optional<MidiSource> sourceOf(const MidiMessage& m) noexcept
{
    using K = MidiMessage::Kind;
    switch (m.kind()) {
    case K::ControlChange: return MidiSource{SourceType::CC, m.channel(), m.data1()};
    case K::NoteOn:
    case K::NoteOff: return MidiSource{SourceType::Note, m.channel(), m.data1()};
    case K::PitchBend: return MidiSource{SourceType::PitchBend, m.channel(), 0};
    case K::ChannelPressure: return MidiSource{SourceType::ChannelPressure, m.channel(), 0};
    default: return std::nullopt;
    }
}

bool ControllerProfile::matchesPort(std::string_view portName) const
{
    const auto p = lower(portName);
    return std::any_of(portMatch.begin(), portMatch.end(),
                       [&](const std::string& m) { return !m.empty() && p.find(lower(m)) != std::string::npos; });
}

const ControlSpec* ControllerProfile::findControl(const MidiMessage& m) const
{
    for (const auto& c : controls)
        if (c.source.matches(m)) return &c;
    return nullptr;
}

std::optional<ControllerProfile> profileFromJson(const json::Value& v, std::vector<ProfileError>& errors)
{
    const auto before = errors.size();
    if (!v.isObject()) {
        errors.push_back({"", "profile must be a JSON object"});
        return std::nullopt;
    }
    if (v["format"].asString() != ControllerProfile::kFormat)
        errors.push_back({"format", std::string("must be \"") + ControllerProfile::kFormat + "\""});
    if (v["formatVersion"].asInt(-1) != ControllerProfile::kFormatVersion)
        errors.push_back({"formatVersion", "unsupported version"});

    ControllerProfile p;
    p.id = v["id"].asString();
    p.name = v["name"].asString();
    p.vendor = v["vendor"].asString();
    if (p.id.empty()) errors.push_back({"id", "required"});
    if (p.name.empty()) errors.push_back({"name", "required"});
    for (const auto& m : v["match"]["portName"].asArray())
        if (m.isString()) p.portMatch.push_back(m.asString());

    const auto& pads = v["pads"];
    p.padChannel = channelFromJson(pads["channel"], kAnyChannel, "pads.channel", errors);
    p.padsSendPolyPressure = pads["polyPressure"].asBool();
    p.padsSendChannelPressure = pads["channelPressure"].asBool();
    int bankIndex = 0;
    for (const auto& bank : pads["banks"].asArray()) {
        const auto field = "pads.banks[" + std::to_string(bankIndex) + "]";
        const auto& notes = bank.asArray();
        if (notes.size() != kPadsPerBank) {
            errors.push_back({field, "needs exactly 16 notes"});
        } else {
            std::array<std::uint8_t, kPadsPerBank> a{};
            bool ok = true;
            for (int k = 0; k < kPadsPerBank; ++k) ok = byte7(notes[static_cast<std::size_t>(k)], a[static_cast<std::size_t>(k)]) && ok;
            if (!ok) errors.push_back({field, "notes must be 0-127"});
            else p.padNotes.push_back(a);
        }
        ++bankIndex;
    }
    if (p.padNotes.size() > kPadBanks)
        errors.push_back({"pads.banks", "at most 4 banks"});

    int ci = 0;
    for (const auto& c : v["controls"].asArray()) {
        const auto field = "controls[" + std::to_string(ci++) + "]";
        ControlSpec spec;
        spec.id = c["id"].asString();
        spec.label = c["label"].asString(spec.id);
        if (spec.id.empty()) errors.push_back({field + ".id", "required"});
        const auto typeName = c["type"].asString("cc");
        bool typeOk = false;
        for (auto [t, n] : kSourceTypes)
            if (n == typeName) { spec.source.type = t; typeOk = true; }
        if (!typeOk) errors.push_back({field + ".type", "must be cc, note, pitchbend or pressure"});
        spec.source.channel = channelFromJson(c["channel"], p.padChannel == kAnyChannel ? kAnyChannel : 0,
                                              field + ".channel", errors);
        if (spec.source.type == SourceType::CC || spec.source.type == SourceType::Note) {
            if (!byte7(c["number"], spec.source.number))
                errors.push_back({field + ".number", "must be 0-127"});
        }
        if (const auto m = encoderModeFromString(c["mode"].asString("absolute"))) spec.mode = *m;
        else errors.push_back({field + ".mode", "unknown encoder mode"});
        if (const auto r = controlRoleFromString(c["role"].asString("generic"))) spec.role = *r;
        else errors.push_back({field + ".role", "unknown role"});
        p.controls.push_back(std::move(spec));
    }

    const auto& leds = v["leds"];
    if (leds.isObject()) {
        p.leds.enabled = leds["enabled"].asBool(true);
        p.leds.channel = channelFromJson(leds["channel"], p.padChannel == kAnyChannel ? 0 : p.padChannel,
                                         "leds.channel", errors);
        if (p.leds.channel == kAnyChannel) {
            errors.push_back({"leds.channel", "LEDs need a fixed channel"});
            p.leds.channel = 0;
        }
        if (!leds["off"].isNull() && !byte7(leds["off"], p.leds.off)) errors.push_back({"leds.off", "0-127"});
        if (!leds["assigned"].isNull() && !byte7(leds["assigned"], p.leds.assigned)) errors.push_back({"leds.assigned", "0-127"});
        if (!leds["playing"].isNull() && !byte7(leds["playing"], p.leds.playing)) errors.push_back({"leds.playing", "0-127"});
    }

    if (errors.size() != before) return std::nullopt;
    return p;
}

json::Value profileToJson(const ControllerProfile& p)
{
    json::Value v;
    v.set("format", ControllerProfile::kFormat);
    v.set("formatVersion", ControllerProfile::kFormatVersion);
    v.set("id", p.id);
    v.set("name", p.name);
    if (!p.vendor.empty()) v.set("vendor", p.vendor);
    json::Value::Array match;
    for (const auto& m : p.portMatch) match.emplace_back(m);
    json::Value matchObj;
    matchObj.set("portName", std::move(match));
    v.set("match", std::move(matchObj));

    json::Value pads;
    pads.set("channel", channelToJson(p.padChannel));
    json::Value::Array banks;
    for (const auto& b : p.padNotes) {
        json::Value::Array notes;
        for (auto n : b) notes.emplace_back(static_cast<int>(n));
        banks.emplace_back(std::move(notes));
    }
    pads.set("banks", std::move(banks));
    if (p.padsSendPolyPressure) pads.set("polyPressure", true);
    if (p.padsSendChannelPressure) pads.set("channelPressure", true);
    v.set("pads", std::move(pads));

    json::Value::Array controls;
    for (const auto& c : p.controls) {
        json::Value o;
        o.set("id", c.id);
        if (c.label != c.id) o.set("label", c.label);
        for (auto [t, n] : kSourceTypes)
            if (t == c.source.type) o.set("type", std::string(n));
        o.set("channel", channelToJson(c.source.channel));
        if (c.source.type == SourceType::CC || c.source.type == SourceType::Note)
            o.set("number", static_cast<int>(c.source.number));
        if (c.mode != EncoderMode::Absolute) o.set("mode", std::string(toString(c.mode)));
        if (c.role != ControlRole::Generic) o.set("role", std::string(toString(c.role)));
        controls.push_back(std::move(o));
    }
    v.set("controls", std::move(controls));

    if (p.leds.enabled) {
        json::Value l;
        l.set("channel", p.leds.channel + 1);
        l.set("off", static_cast<int>(p.leds.off));
        l.set("assigned", static_cast<int>(p.leds.assigned));
        l.set("playing", static_cast<int>(p.leds.playing));
        v.set("leds", std::move(l));
    }
    return v;
}

std::optional<ControllerProfile> loadProfile(const std::filesystem::path& file, std::vector<ProfileError>& errors)
{
    std::ifstream in(file, std::ios::binary);
    if (!in) {
        errors.push_back({"", "cannot open " + file.string()});
        return std::nullopt;
    }
    std::ostringstream ss;
    ss << in.rdbuf();
    const auto text = ss.str();
    if (text.size() > 1'000'000) {
        errors.push_back({"", "file too large"});
        return std::nullopt;
    }
    json::ParseError pe;
    const auto v = json::parse(text, &pe);
    if (!v) {
        errors.push_back({"", "JSON error at byte " + std::to_string(pe.offset) + ": " + pe.message});
        return std::nullopt;
    }
    return profileFromJson(*v, errors);
}

ControllerProfile genericPadProfile()
{
    ControllerProfile p;
    p.id = "org.freestudio.generic-pads";
    p.name = "Generic pad controller";
    p.padChannel = kAnyChannel;
    std::array<std::uint8_t, kPadsPerBank> notes{};
    for (int k = 0; k < kPadsPerBank; ++k) notes[static_cast<std::size_t>(k)] = static_cast<std::uint8_t>(36 + k);
    p.padNotes.push_back(notes);
    return p;
}

int ProfileLibrary::loadDirectory(const std::filesystem::path& dir, std::vector<std::string>* warnings)
{
    std::error_code ec;
    if (!std::filesystem::is_directory(dir, ec)) return 0;
    std::vector<std::filesystem::path> files;
    for (const auto& e : std::filesystem::directory_iterator(dir, ec))
        if (e.is_regular_file() && e.path().extension() == ".json") files.push_back(e.path());
    std::sort(files.begin(), files.end());
    int loaded = 0;
    for (const auto& f : files) {
        std::vector<ProfileError> errors;
        auto p = loadProfile(f, errors);
        if (!p) {
            if (warnings)
                for (const auto& e : errors)
                    warnings->push_back(f.filename().string() + ": " + (e.field.empty() ? "" : e.field + ": ") + e.message);
            continue;
        }
        if (byId(p->id)) continue;
        profiles_.push_back(std::move(*p));
        ++loaded;
    }
    return loaded;
}

std::vector<std::filesystem::path> ProfileLibrary::defaultDirectories()
{
    std::vector<std::filesystem::path> dirs;
    if (const char* env = std::getenv("FREESTUDIO_CONTROLLER_DIR"); env && *env) dirs.emplace_back(env);
    if (const char* xdg = std::getenv("XDG_DATA_HOME"); xdg && *xdg)
        dirs.emplace_back(std::filesystem::path(xdg) / "freestudio" / "controllers");
    else if (const char* home = std::getenv("HOME"); home && *home)
        dirs.emplace_back(std::filesystem::path(home) / ".local" / "share" / "freestudio" / "controllers");
#ifdef FREESTUDIO_BUNDLED_CONTROLLER_DIR
    dirs.emplace_back(FREESTUDIO_BUNDLED_CONTROLLER_DIR);
#endif
    return dirs;
}

void ProfileLibrary::loadDefaultLocations(std::vector<std::string>* warnings)
{
    for (const auto& d : defaultDirectories()) loadDirectory(d, warnings);
}

void ProfileLibrary::add(ControllerProfile p)
{
    if (!byId(p.id)) profiles_.push_back(std::move(p));
}

const ControllerProfile* ProfileLibrary::match(std::string_view portName) const
{
    const auto name = lower(portName);
    const ControllerProfile* best = nullptr;
    std::size_t bestLen = 0;
    for (const auto& p : profiles_)
        for (const auto& m : p.portMatch)
            if (!m.empty() && m.size() > bestLen && name.find(lower(m)) != std::string::npos) {
                best = &p;
                bestLen = m.size();
            }
    return best;
}

const ControllerProfile* ProfileLibrary::byId(std::string_view id) const
{
    for (const auto& p : profiles_)
        if (p.id == id) return &p;
    return nullptr;
}

} // namespace freestudio::midi
