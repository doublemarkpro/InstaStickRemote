#include "ucd2.h"

#include <algorithm>
#include <iterator>

namespace ucd2 {
namespace {
constexpr uint8_t Magic[] = {'U', 'C', 'D', '2'};
constexpr size_t MaxFrameSize = 4096;
constexpr size_t MaxBufferedSize = MaxFrameSize + 517;

void appendLE(Bytes& out, uint64_t value, size_t bytes) {
    for (size_t i = 0; i < bytes; ++i) {
        out.push_back(static_cast<uint8_t>(value));
        value >>= 8;
    }
}

void appendVarint(Bytes& out, uint64_t value) {
    while (value >= 128) {
        out.push_back(static_cast<uint8_t>(value) | 0x80);
        value >>= 7;
    }
    out.push_back(static_cast<uint8_t>(value));
}

bool readVarint(View& input, uint64_t& value) {
    value = 0;
    for (unsigned shift = 0; shift < 64 && input.size; shift += 7) {
        const uint8_t byte = *input.data++;
        --input.size;
        if (shift == 63 && byte > 1) return false;
        value |= static_cast<uint64_t>(byte & 0x7F) << shift;
        if (!(byte & 0x80)) return true;
    }
    return false;
}

size_t frameSize(const uint8_t* header) {
    const uint8_t headerSize = header[5];
    if (header[4] != 1 || (headerSize != PlainHeaderSize && headerSize != EncryptedHeaderSize)) return 0;
    const uint32_t payloadSize = readLE32(header + 8);
    if (payloadSize > MaxFrameSize - headerSize - 4) return 0;
    return headerSize + payloadSize + 4;
}

bool verified(const uint8_t* frame, size_t size) {
    return checksum({frame, size - 4}) == readLE32(frame + size - 4);
}
}  // namespace

uint32_t readLE32(const uint8_t* bytes) {
    return uint32_t(bytes[0]) | (uint32_t(bytes[1]) << 8) |
           (uint32_t(bytes[2]) << 16) | (uint32_t(bytes[3]) << 24);
}

uint32_t checksum(View bytes) {
    struct Table {
        uint32_t values[256];
        Table() {
            for (uint32_t i = 0; i < 256; ++i) {
                uint32_t word = i << 24;
                for (unsigned bit = 0; bit < 8; ++bit) {
                    word = (word << 1) ^ (word & 0x80000000u ? 0x04C11DB7u : 0);
                }
                values[i] = word;
            }
        }
    };
    static const Table table;
    uint32_t word = 0xFFFFFFFFu;
    for (size_t i = 0; i < bytes.size; ++i) {
        word ^= bytes.data[i];
        for (unsigned pass = 0; pass < 4; ++pass) {
            word = (word << 8) ^ table.values[word >> 24];
        }
    }
    return word;
}

Bytes makeHeader(uint8_t sequence, size_t payloadSize, bool encrypted) {
    Bytes header(std::begin(Magic), std::end(Magic));
    header.push_back(1);
    header.push_back(encrypted ? EncryptedHeaderSize : PlainHeaderSize);
    header.push_back(4);
    header.push_back(sequence);
    appendLE(header, payloadSize, 4);
    return header;
}

Bytes makeMessage(uint16_t code, uint32_t id, View body) {
    Bytes message;
    message.reserve(MessageHeaderSize + body.size);
    appendLE(message, code, 2);
    message.push_back(2);
    appendLE(message, (id & MessageIdMask) | 0x80000000u, 4);
    appendLE(message, 0, 2);
    if (body.size) message.insert(message.end(), body.data, body.data + body.size);
    return message;
}

void appendChecksum(Bytes& frame) {
    appendLE(frame, checksum(View(frame)), 4);
}

bool decodeMessage(View payload, Message& message) {
    if (payload.size < MessageHeaderSize || payload.data[2] != 2) return false;
    message.code = uint16_t(payload.data[0]) | (uint16_t(payload.data[1]) << 8);
    message.id = readLE32(payload.data + 3) & MessageIdMask;
    message.body = {payload.data + MessageHeaderSize, payload.size - MessageHeaderSize};
    return true;
}

void Receiver::append(View fragment) {
    if (fragment.size > MaxBufferedSize - buffer_.size()) clear();
    if (fragment.size && fragment.size <= MaxBufferedSize) {
        buffer_.insert(buffer_.end(), fragment.data, fragment.data + fragment.size);
    }
}

bool Receiver::next(Bytes& frame) {
    for (;;) {
        auto magic = std::search(buffer_.begin(), buffer_.end(), std::begin(Magic), std::end(Magic));
        if (magic == buffer_.end()) {
            // Retain a possible prefix split over two notifications.
            if (buffer_.size() >= sizeof(Magic)) buffer_.erase(buffer_.begin(), buffer_.end() - 3);
            return false;
        }
        buffer_.erase(buffer_.begin(), magic);
        if (buffer_.size() < PlainHeaderSize) return false;
        const size_t size = frameSize(buffer_.data());
        if (!size || (size <= buffer_.size() && !verified(buffer_.data(), size))) {
            buffer_.erase(buffer_.begin());
            continue;
        }
        if (size > buffer_.size()) {
            // A dropped notification can leave a plausible length in front of a fresh frame.
            auto candidate = buffer_.begin() + 1;
            while ((candidate = std::search(candidate, buffer_.end(), std::begin(Magic), std::end(Magic))) != buffer_.end()) {
                const size_t available = buffer_.end() - candidate;
                if (available < PlainHeaderSize) break;
                const size_t candidateSize = frameSize(&*candidate);
                if (candidateSize && candidateSize <= available && verified(&*candidate, candidateSize)) break;
                ++candidate;
            }
            if (candidate == buffer_.end() || size_t(buffer_.end() - candidate) < PlainHeaderSize) return false;
            buffer_.erase(buffer_.begin(), candidate);
            continue;
        }
        frame.assign(buffer_.begin(), buffer_.begin() + size);
        buffer_.erase(buffer_.begin(), buffer_.begin() + size);
        return true;
    }
}

namespace proto {
bool Reader::next(Field& field) {
    if (!valid_ || !remaining_.size) return false;
    uint64_t tag;
    if (!readVarint(remaining_, tag) || tag < 8 || tag > UINT32_MAX) return (valid_ = false);
    field = {static_cast<uint32_t>(tag >> 3), static_cast<uint8_t>(tag & 7), 0, {}};
    if (field.wire == Varint) return (valid_ = readVarint(remaining_, field.numberValue));

    uint64_t size;
    switch (field.wire) {
        case Fixed64: size = 8; break;
        case 5: size = 4; break;
        case Delimited:
            if (!readVarint(remaining_, size)) return (valid_ = false);
            break;
        default: return (valid_ = false);
    }
    if (size > remaining_.size) return (valid_ = false);
    field.bytes = {remaining_.data, static_cast<size_t>(size)};
    if (field.wire == Fixed64) {
        field.numberValue = readLE32(remaining_.data) | (uint64_t(readLE32(remaining_.data + 4)) << 32);
    }
    remaining_.data += size;
    remaining_.size -= size;
    return true;
}

void putVarint(Bytes& out, uint32_t field, uint64_t value) {
    appendVarint(out, (uint64_t(field) << 3) | Varint);
    appendVarint(out, value);
}

void putFixed64(Bytes& out, uint32_t field, uint64_t value) {
    appendVarint(out, (uint64_t(field) << 3) | Fixed64);
    appendLE(out, value, 8);
}

void putBytes(Bytes& out, uint32_t field, View value) {
    appendVarint(out, (uint64_t(field) << 3) | Delimited);
    appendVarint(out, value.size);
    if (value.size) out.insert(out.end(), value.data, value.data + value.size);
}

bool getNumber(View body, uint32_t number, uint8_t wire, uint64_t& value) {
    Reader reader(body);
    Field field;
    while (reader.next(field)) {
        if (field.number == number && field.wire == wire) {
            value = field.numberValue;
            return true;
        }
    }
    return false;
}

bool getVarint(View body, uint32_t field, uint64_t& value) { return getNumber(body, field, Varint, value); }
bool getFixed64(View body, uint32_t field, uint64_t& value) { return getNumber(body, field, Fixed64, value); }

bool getBytes(View body, uint32_t number, View& value) {
    Reader reader(body);
    Field field;
    while (reader.next(field)) {
        if (field.number == number && field.wire == Delimited) {
            value = field.bytes;
            return true;
        }
    }
    return false;
}

bool containsVarint(View body, uint32_t number, uint64_t value) {
    Reader reader(body);
    Field field;
    while (reader.next(field)) {
        if (field.number != number) continue;
        if (field.wire == Varint && field.numberValue == value) return true;
        if (field.wire != Delimited) continue;
        uint64_t item;
        while (readVarint(field.bytes, item)) {
            if (item == value) return true;
        }
    }
    return false;
}
}  // namespace proto
}  // namespace ucd2
