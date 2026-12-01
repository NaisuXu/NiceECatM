// Copyright (C) 2026 Naisu Xu
// SPDX-License-Identifier: GPL-3.0-only

#pragma once
#include <cstddef>
#include <cstdint>
#include <functional>
#include <memory>
#include <map>
#include <optional>
#include <string>
#include <vector>

namespace niceecatm {
enum class AlState : uint16_t { Init=1, PreOp=2, Boot=3, SafeOp=4, Op=8 };
const char* stateName(uint16_t state);
struct Adapter { std::string name, description; };
enum class ConnectionMode { Simulation, Hardware, Programming };
struct Connection {
    ConnectionMode mode=ConnectionMode::Hardware;
    bool redundant=false, overlap=false;
    std::string primary, secondary;
    int cycleUs=10000;
};
struct LocalizedText { uint32_t lcid=0; std::string text; };
// CoE object descriptions are metadata, never cached live values. Access bits
// are CoE read PRE-OP/SAFE-OP/OP (0..2), write PRE-OP/SAFE-OP/OP (3..5).
struct SdoEntry {
    uint8_t subindex=0;
    uint16_t dataType=0, access=0;
    unsigned bitLength=0;
    bool accessKnown=false, online=false, esi=false;
    std::string type;
    std::vector<LocalizedText> names;
};
inline bool sdoAccessAllowed(uint16_t state,const SdoEntry* entry,bool write) {
    unsigned bit;
    switch(static_cast<AlState>(state)) {
        case AlState::PreOp: bit=0;break;
        case AlState::SafeOp: bit=1;break;
        case AlState::Op: bit=2;break;
        default: return false;
    }
    return !entry||!entry->accessKnown||(entry->access&(1u<<(bit+(write?3:0))))!=0;
}
inline bool isSdoMappingIndex(uint16_t index) {
    return index>=0x1600 && index<=0x1c2f;
}
struct SdoObject {
    uint16_t index=0;
    uint8_t objectCode=0, maxSubindex=0;
    bool online=false, esi=false;
    std::vector<LocalizedText> names;
    std::vector<SdoEntry> entries;
};
struct SdoDictionary {
    std::vector<SdoObject> objects;
    bool complete=false;
    std::string status;
};
// All offsets are relative to the compact per-slave IN or OUT image, in bits.
// Padding participates in layout validation but is not an editable signal.
struct PdoEntry {
    bool input=true, padding=false;
    unsigned bitOffset=0, bitLength=0;
    uint16_t pdoIndex=0, index=0;
    uint8_t subindex=0;
    int syncManager=-1;
    std::string type, source;
    std::vector<LocalizedText> names;
};
std::string pdoEntryName(const PdoEntry&, bool chinese);
std::string pdoType(const std::string& name, unsigned bits);
std::string pdoType(uint16_t ethercatType, unsigned bits);
struct Slave {
    int position=0;
    std::string name;
    uint32_t vendor=0, product=0, revision=0, serial=0;
    uint16_t state=1, requested=1, alCode=0, address=0, mailboxProtocols=0;
    bool dc=false;
    // Programming inventory contains only values successfully read from the
    // physical target. A blank/invalid SII never borrows its identity from ESI.
    bool eepromIdentityKnown=false, eepromSizeKnown=false;
    uint32_t eepromCapacity=0, escId=0;
    uint16_t eepromAlias=0;
    unsigned inputBits=0, outputBits=0, inputStartBit=0, outputStartBit=0;
    int inputOffset=-1, outputOffset=-1;
    std::vector<uint8_t> inputs, outputs;
    bool inputLayoutKnown=false, outputLayoutKnown=false;
    std::vector<PdoEntry> pdoEntries;
    std::string pdoIssue, esiFile, esiStatus;
    bool sdoInfo=false;
    // Valid bootstrap mailbox configuration is metadata, not proof that the
    // slave firmware implements FoE or accepts a particular file.
    bool bootstrapMailbox=false;
    // Immutable descriptions are shared by GUI/script snapshots, keeping large
    // dictionaries out of per-cycle deep copies. ESI never overwrites live OD.
    std::shared_ptr<const SdoDictionary> sdoDictionary, esiSdoDictionary;
};
std::vector<SdoObject> mergedSdoObjects(const Slave&);
std::string sdoName(const std::vector<LocalizedText>&, bool chinese);
struct LogEntry { uint64_t sequence=0; std::string time, message; bool error=false; };
struct Result {
    bool ok=false;
    std::string message;
    std::vector<uint8_t> data;
    // Enumeration results do not replace the active connection or its list.
    std::optional<std::vector<Adapter>> adapters{};
};
enum class ScanPhase { Idle, Detecting, PdoMapping, PdoNames, SdoDictionary };
struct ScanProgress {
    int completed=0,total=0,slave=0;
    ScanPhase phase=ScanPhase::Idle;
    uint64_t request=0;
};
struct ScanControl {
    std::function<bool()> canceled;
    std::function<void(const ScanProgress&)> progress;
};
enum class EepromStage { Idle, Preparing, Reading, Writing, Verifying, Complete, Cancelled, Failed };
struct EepromProgress {
    EepromStage stage=EepromStage::Idle;
    size_t completed=0,total=0;
    bool written=false;
    std::string detail;
    // The target scope prevents a completed job or inventory scan from being
    // rendered beside a different selected slave. request is the controller
    // ticket for active operations; zero denotes inventory progress.
    uint64_t request=0;
    int slave=0;
};
// Callbacks execute on the Controller's sole I/O owner. Cancellation is checked
// between bounded register transactions; the GUI never touches a SOEM context.
struct EepromControl {
    std::function<bool()> cancelled;
    std::function<void(const EepromProgress&)> progress;
};
enum class FoeDirection { Upload, Download };
enum class FoeStage { Idle, Preparing, Sending, Receiving, Busy, Finalizing, Complete, Cancelled, Failed };
struct FoeOptions {
    // Paths are UTF-8. Large file contents never enter commands or snapshots.
    std::string remoteName,localPath;
    uint32_t password=0;
    size_t maxBytes=16*1024*1024;
    int responseTimeoutMs=3000,noProgressTimeoutMs=30000,totalTimeoutMs=300000,retries=3;
};
struct FoeProgress {
    FoeStage stage=FoeStage::Idle;
    size_t completed=0,total=0,blocks=0;
    double elapsedSeconds=0,bytesPerSecond=0;
    uint32_t errorCode=0;
    std::string detail;
    uint64_t request=0;
    int slave=0;
    FoeDirection direction=FoeDirection::Download;
};
struct FoeControl {
    std::function<bool()> cancelled;
    std::function<void(const FoeProgress&)> progress;
};
// Raw per-cycle trend samples keyed by slave/direction/bit/width. The worker
// owns the ring buffers; snapshots contain chronological copies for drawing.
using TrendHistory = std::map<std::string,std::vector<float>>;
struct Snapshot {
    bool simulation=false, connected=false, mapped=false, running=false, busy=false;
    Connection connection;
    uint64_t generation=0, completed=0, cycles=0, missed=0, errors=0;
    int wkc=0, expectedWkc=0;
    double actualCycleUs=0, maxJitterUs=0;
    std::string status="Ready", driver;
    std::string esiDirectory, esiStatus;
    size_t esiFiles=0, esiDevices=0;
    uint64_t descriptionRevision=0;
    std::vector<Adapter> adapters;
    std::vector<Slave> slaves;
    std::vector<LogEntry> logs;
    Result result;
    ScanProgress scan;
    EepromProgress eeprom;
    FoeProgress foe;
    // On-demand per-cycle trend samples for the monitored signal keys.
    TrendHistory trends;
};
enum class CommandKind { RefreshAdapters, SetMode, Scan, Disconnect, State, SetCycle, Start, Stop, ReadRegister, WriteRegister, ReadSdo, WriteSdo, ReadSdoDictionary, WriteOutput, ReadEeprom, WriteEeprom, FoeUpload, FoeDownload };
struct Command {
    CommandKind kind=CommandKind::RefreshAdapters;
    uint64_t generation=0;
    Connection connection;
    int slave=0;
    AlState state=AlState::PreOp;
    uint16_t address=0, index=0;
    uint8_t subindex=0;
    int length=1, offset=0;
    std::vector<uint8_t> data;
    FoeOptions foe;
};
// Strict byte and bit conversion is shared by the GUI, CLI and simulation.
bool parseHex(const std::string& text, std::vector<uint8_t>& bytes, std::string& error);
std::string hexBytes(const std::vector<uint8_t>& bytes);
bool writeBits(std::vector<uint8_t>& bytes, unsigned bit, unsigned width, uint64_t value, std::string& error);
uint64_t readBits(const std::vector<uint8_t>& bytes, unsigned bit, unsigned width);
bool encodeValue(const std::string& text, const std::string& type, bool hex, std::vector<uint8_t>& bytes, std::string& error);
std::string decodeValue(const std::vector<uint8_t>& bytes, const std::string& type, bool hex=false);
} // namespace niceecatm
