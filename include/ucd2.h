#pragma once

#include <stddef.h>
#include <stdint.h>
#include <vector>

namespace ucd2 {
using Bytes = std::vector<uint8_t>;

struct View {
    const uint8_t* data;
    size_t size;
    View(const uint8_t* data = nullptr, size_t size = 0) : data(data), size(size) {}
    explicit View(const Bytes& bytes) : View(bytes.data(), bytes.size()) {}
};

constexpr size_t PlainHeaderSize = 12;
constexpr size_t EncryptedHeaderSize = 43;
constexpr size_t MessageHeaderSize = 9;
constexpr uint32_t MessageIdMask = 0x3FFFFFFF;

struct Message {
    uint16_t code;
    uint32_t id;
    View body;
};

uint32_t checksum(View bytes);
uint32_t readLE32(const uint8_t* bytes);
Bytes makeHeader(uint8_t sequence, size_t payloadSize, bool encrypted = false);
Bytes makeMessage(uint16_t code, uint32_t id, View body);
void appendChecksum(Bytes& frame);
bool decodeMessage(View payload, Message& message);

class Receiver {
public:
    void append(View fragment);
    bool next(Bytes& frame);
    void clear() { buffer_.clear(); }

private:
    Bytes buffer_;
};

namespace proto {
constexpr uint8_t Varint = 0;
constexpr uint8_t Fixed64 = 1;
constexpr uint8_t Delimited = 2;

struct Field {
    uint32_t number;
    uint8_t wire;
    uint64_t numberValue;
    View bytes;
};

class Reader {
public:
    explicit Reader(View bytes) : remaining_(bytes) {}
    bool next(Field& field);
    bool valid() const { return valid_; }

private:
    View remaining_;
    bool valid_ = true;
};

void putVarint(Bytes& out, uint32_t field, uint64_t value);
void putFixed64(Bytes& out, uint32_t field, uint64_t value);
void putBytes(Bytes& out, uint32_t field, View value);
bool getVarint(View body, uint32_t field, uint64_t& value);
bool getFixed64(View body, uint32_t field, uint64_t& value);
bool getBytes(View body, uint32_t field, View& value);
bool containsVarint(View body, uint32_t field, uint64_t value);
}  // namespace proto
}  // namespace ucd2
