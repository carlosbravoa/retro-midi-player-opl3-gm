/*
 * coremidi.cpp — the macOS implementation of AlsaMidi (see alsamidi.hpp), on
 * CoreMIDI. Built instead of alsamidi.cpp on macOS.
 *
 * A destination is identified by its CoreMIDI unique id (the `addr` the GUI
 * passes around) and remembered across runs by its display name.
 */
#include "alsamidi.hpp"

#include <CoreMIDI/CoreMIDI.h>
#include <mach/mach_time.h>

#include <cctype>
#include <cstdio>
#include <cstdlib>
#include <cstring>

namespace {

// One client for the whole process. CoreMIDI tells a client about devices
// coming and going through the run loop of the thread that created it; the GUI
// creates it from the main thread, whose run loop SDL pumps.
MIDIClientRef client()
{
    static MIDIClientRef c = 0;
    if (!c && MIDIClientCreate(CFSTR("OPL3 RetroWave MIDI Player"), nullptr, nullptr, &c) != noErr)
        c = 0;
    return c;
}

std::string str_prop(MIDIObjectRef obj, CFStringRef prop)
{
    CFStringRef s = nullptr;
    char buf[256] = "";
    if (MIDIObjectGetStringProperty(obj, prop, &s) == noErr && s) {
        CFStringGetCString(s, buf, sizeof buf, kCFStringEncodingUTF8);
        CFRelease(s);
    }
    return buf;
}

struct Dest {
    MIDIEndpointRef ep;
    SInt32          uid;
    std::string     name;   // "Device Port", as shown in Audio MIDI Setup
};

std::vector<Dest> destinations()
{
    std::vector<Dest> out;
    if (!client()) return out;
    ItemCount n = MIDIGetNumberOfDestinations();
    for (ItemCount i = 0; i < n; ++i) {
        MIDIEndpointRef ep = MIDIGetDestination(i);
        if (!ep) continue;
        Dest d{ ep, 0, str_prop(ep, kMIDIPropertyDisplayName) };
        if (d.name.empty()) d.name = str_prop(ep, kMIDIPropertyName);
        MIDIObjectGetIntegerProperty(ep, kMIDIPropertyUniqueID, &d.uid);
        out.push_back(d);
    }
    return out;
}

std::string lower(std::string s)
{
    for (char &c : s) c = (char)tolower((unsigned char)c);
    return s;
}

// `ns` from now, in the host-time units CoreMIDI timestamps use; 0 = now.
MIDITimeStamp stamp_in(long long ns)
{
    if (ns <= 0) return 0;
    static mach_timebase_info_data_t tb = { 0, 0 };
    if (tb.denom == 0) mach_timebase_info(&tb);
    return mach_absolute_time() + (uint64_t)ns * tb.denom / tb.numer;
}

void send_bytes(MIDIPortRef out, MIDIEndpointRef dest, const uint8_t *data, size_t len,
                MIDITimeStamp when)
{
    // A packet list holding one packet of `len` bytes (SysEx can be long).
    std::vector<uint8_t> buf(len + 64);
    MIDIPacketList *pl = reinterpret_cast<MIDIPacketList *>(buf.data());
    MIDIPacket *pk = MIDIPacketListInit(pl);
    if (MIDIPacketListAdd(pl, buf.size(), pk, when, len, data))
        MIDISend(out, dest, pl);
}

} // namespace

bool AlsaMidi::open(const std::string &port)
{
    close();

    std::vector<Dest> dests = destinations();
    if (!client()) {
        fprintf(stderr, "coremidi: cannot create a CoreMIDI client\n");
        return false;
    }
    if (dests.empty()) {
        fprintf(stderr, "coremidi: no MIDI destination found (try --list-midi)\n");
        return false;
    }

    // The one asked for: by unique id, by exact name, then by part of the name.
    // A saved spec may carry the ALSA-style ":port" suffix of dest_spec().
    const Dest *pick = nullptr;
    if (port.empty()) {
        pick = &dests[0];
    } else {
        char *end = nullptr;
        long uid = strtol(port.c_str(), &end, 10);
        bool numeric = end && *end == '\0' && end != port.c_str();
        for (const Dest &d : dests)
            if (!pick && numeric && d.uid == (SInt32)uid) pick = &d;
        for (const Dest &d : dests)
            if (!pick && d.name == port) pick = &d;
        std::string want = lower(port);
        for (const Dest &d : dests)
            if (!pick && lower(d.name).find(want) != std::string::npos) pick = &d;
        if (!pick) {
            fprintf(stderr, "coremidi: no MIDI destination matches '%s' (try --list-midi)\n", port.c_str());
            return false;
        }
    }

    MIDIPortRef out = 0;
    if (MIDIOutputPortCreate(client(), CFSTR("Output"), &out) != noErr || !out) {
        fprintf(stderr, "coremidi: cannot create an output port\n");
        return false;
    }

    m_out = out; m_dest = pick->ep; m_seq = &m_out;
    m_port = 0; m_dst_client = (int)pick->uid; m_dst_port = 0;
    m_delay_ns = 0;
    m_dest_name = m_dest_client = pick->name;
    fprintf(stderr, "coremidi: connected to %s\n", m_dest_name.c_str());
    return true;
}

void AlsaMidi::close()
{
    if (m_seq) { panic(); MIDIPortDispose(m_out); }
    m_seq = nullptr; m_out = 0; m_dest = 0;
    m_port = -1; m_dst_client = m_dst_port = -1;
    m_queue = -1; m_delay_ns = 0;
    m_dest_name.clear();
    m_dest_client.clear();
}

void AlsaMidi::deliver(void *, bool) { }   // ALSA only

void AlsaMidi::send(uint8_t type, uint8_t channel, uint8_t d0, uint8_t d1)
{
    if (!m_seq || type < 0x8 || type > 0xE) return;
    uint8_t msg[3] = { (uint8_t)((type << 4) | (channel & 0x0f)),
                       (uint8_t)(d0 & 0x7f), (uint8_t)(d1 & 0x7f) };
    size_t len = (type == 0xC || type == 0xD) ? 2 : 3;   // program / channel pressure
    send_bytes(m_out, m_dest, msg, len, stamp_in(m_delay_ns));
}

void AlsaMidi::send_sysex(const uint8_t *data, size_t len)
{
    if (!m_seq || !data || len == 0 || len > 65000) return;
    send_bytes(m_out, m_dest, data, len, stamp_in(m_delay_ns));
}

void AlsaMidi::panic()
{
    if (!m_seq) return;
    // Forget anything still scheduled (notes about to start), then silence
    // what is sounding — immediately, not on the delay.
    MIDIFlushOutput(m_dest);
    static const uint8_t ccs[] = { 120, 123, 121 };   // sound off, notes off, reset ctrls
    for (int ch = 0; ch < 16; ++ch)
        for (uint8_t cc : ccs) {
            uint8_t msg[3] = { (uint8_t)(0xB0 | ch), cc, 0 };
            send_bytes(m_out, m_dest, msg, 3, 0);
        }
}

std::string AlsaMidi::dest_addr() const
{
    return m_seq ? std::to_string(m_dst_client) : std::string();
}

std::string AlsaMidi::dest_spec() const
{
    return m_seq ? m_dest_client : std::string();
}

std::vector<MidiPort> AlsaMidi::enumerate()
{
    std::vector<MidiPort> out;
    for (const Dest &d : destinations())
        out.push_back(MidiPort{ std::to_string(d.uid), d.name });
    return out;
}

bool AlsaMidi::any_available()
{
    return client() && MIDIGetNumberOfDestinations() > 0;
}

void AlsaMidi::list_ports()
{
    std::vector<Dest> dests = destinations();
    if (dests.empty()) {
        printf("No CoreMIDI destinations found.\n");
        return;
    }
    printf("Available CoreMIDI destinations (use the name, or part of it, with -m):\n");
    for (const Dest &d : dests)
        printf("  %s\n", d.name.c_str());
}
