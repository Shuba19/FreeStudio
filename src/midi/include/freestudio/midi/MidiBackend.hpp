#pragma once

#include "freestudio/midi/MidiMessage.hpp"

#include <functional>
#include <memory>
#include <string>
#include <vector>

namespace freestudio::midi {

struct MidiPortInfo {
    std::string id;          // backend address, e.g. "24:0" for ALSA
    std::string name;        // port name, e.g. "MPD218 MIDI 1"
    std::string clientName;  // device name, e.g. "MPD218"
    bool canRead = false;    // the device sends MIDI (we can take input from it)
    bool canWrite = false;   // the device accepts MIDI (LEDs, feedback)
    bool hardware = false;   // a physical device rather than software

    /// Text profiles are matched against: "<client> <port>".
    [[nodiscard]] std::string matchName() const { return clientName + " " + name; }
};

/// MIDI device access behind one interface. Handlers run on the backend's own
/// thread: keep them short and hand messages on through an SPSC queue.
class MidiBackend {
public:
    using MessageHandler = std::function<void(const MidiMessage&)>;
    using HotplugHandler = std::function<void(const MidiPortInfo&, bool added)>;

    virtual ~MidiBackend() = default;

    virtual bool open(const std::string& clientName) = 0;
    virtual void close() = 0;
    [[nodiscard]] virtual std::vector<MidiPortInfo> ports() = 0;

    /// Start receiving from a device port. MidiMessage::port is set to the index returned.
    virtual int connectInput(const std::string& portId) = 0;      // -1 on failure
    virtual bool disconnectInput(const std::string& portId) = 0;
    /// Route our output (LED feedback) to a device port.
    virtual bool connectOutput(const std::string& portId) = 0;
    virtual bool send(const MidiMessage& m) = 0;

    virtual void setMessageHandler(MessageHandler h) = 0;
    virtual void setHotplugHandler(HotplugHandler h) = 0;
    [[nodiscard]] virtual std::string name() const = 0;
};

#ifdef FREESTUDIO_HAVE_ALSA
/// ALSA sequencer backend. PipeWire exposes every MIDI device here too, so this
/// covers plain ALSA, PipeWire and JACK setups (with a2jmidid or PipeWire's bridge).
std::unique_ptr<MidiBackend> makeAlsaSeqBackend();
#endif

} // namespace freestudio::midi
