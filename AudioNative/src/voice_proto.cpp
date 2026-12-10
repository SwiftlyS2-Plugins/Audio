#include "voice_proto.h"

#include <cstring>
#include <google/protobuf/message_lite.h>

namespace audio_ext {

namespace {

inline size_t VarintSize32(uint32_t v) noexcept {
    size_t n = 1;
    while (v >= 0x80u) {
        v >>= 7;
        ++n;
    }
    return n;
}

inline uint8_t* WriteVarint32(uint8_t* p, uint32_t v) noexcept {
    while (v >= 0x80u) {
        *p++ = static_cast<uint8_t>((v & 0x7Fu) | 0x80u);
        v >>= 7;
    }
    *p++ = static_cast<uint8_t>(v);
    return p;
}

inline uint8_t* WriteVarint64(uint8_t* p, uint64_t v) noexcept {
    while (v >= 0x80ull) {
        *p++ = static_cast<uint8_t>((v & 0x7Full) | 0x80ull);
        v >>= 7;
    }
    *p++ = static_cast<uint8_t>(v);
    return p;
}

inline size_t VarintSize64(uint64_t v) noexcept {
    size_t n = 1;
    while (v >= 0x80ull) {
        v >>= 7;
        ++n;
    }
    return n;
}

} // namespace

size_t EncodeVoiceDataWire(
    uint8_t* out_buf,
    size_t out_cap,
    uint32_t section_number,
    const uint8_t* opus_payload,
    size_t opus_len,
    const uint32_t* packet_offsets,
    uint32_t packet_count,
    int32_t entity,
    uint32_t sample_rate,
    int32_t sequence_bytes) noexcept
{
    if (!out_buf || !packet_offsets || packet_count == 0 || packet_count > 16) {
        return 0;
    }
    if (opus_len > 0 && !opus_payload) {
        return 0;
    }

    // Pre-compute packed repeated uint32 packet_offsets byte length.
    size_t packed_offsets_len = 0;
    for (uint32_t i = 0; i < packet_count; ++i) {
        packed_offsets_len += VarintSize32(packet_offsets[i]);
    }

    const uint64_t seq_u64 = static_cast<uint64_t>(static_cast<int64_t>(sequence_bytes));
    const uint64_t ent_u64 = static_cast<uint64_t>(static_cast<int64_t>(entity));

    // Exact byte size of nested CMsgVoiceAudio submessage:
    //   field 1 (format = 2):                 1 + 1 = 2
    //   field 2 (voice_data):                 1 + varint(opus_len) + opus_len
    //   field 3 (sequence_bytes):             1 + varint64(seq_u64)
    //   field 4 (section_number):             1 + varint32(section_number)
    //   field 5 (sample_rate):                1 + varint32(sample_rate)
    //   field 7 (num_packets):                1 + varint32(packet_count)
    //   field 8 (packet_offsets packed=true): 1 + varint32(packed_offsets_len) + packed_offsets_len
    const size_t audio_len =
        2 +
        1 + VarintSize32(static_cast<uint32_t>(opus_len)) + opus_len +
        1 + VarintSize64(seq_u64) +
        1 + VarintSize32(section_number) +
        1 + VarintSize32(sample_rate) +
        1 + VarintSize32(packet_count) +
        1 + VarintSize32(static_cast<uint32_t>(packed_offsets_len)) + packed_offsets_len;

    // Outer CSVCMsg_VoiceData:
    //   field 1 (audio):  1 + varint32(audio_len) + audio_len
    //   field 8 (entity): 1 + varint64(ent_u64)
    const size_t total_len =
        1 + VarintSize32(static_cast<uint32_t>(audio_len)) + audio_len +
        1 + VarintSize64(ent_u64);

    if (total_len > out_cap) {
        return 0;
    }

    uint8_t* p = out_buf;

    // CSVCMsg_VoiceData.audio (field 1, wire type 2 => 0x0A)
    *p++ = 0x0A;
    p = WriteVarint32(p, static_cast<uint32_t>(audio_len));

    // CMsgVoiceAudio.format (field 1, wire type 0 => 0x08)
    *p++ = 0x08;
    *p++ = static_cast<uint8_t>(kVoiceFormatOpus);

    // CMsgVoiceAudio.voice_data (field 2, wire type 2 => 0x12)
    *p++ = 0x12;
    p = WriteVarint32(p, static_cast<uint32_t>(opus_len));
    if (opus_len > 0) {
        std::memcpy(p, opus_payload, opus_len);
        p += opus_len;
    }

    // CMsgVoiceAudio.sequence_bytes (field 3, wire type 0 => 0x18)
    *p++ = 0x18;
    p = WriteVarint64(p, seq_u64);

    // CMsgVoiceAudio.section_number (field 4, wire type 0 => 0x20)
    *p++ = 0x20;
    p = WriteVarint32(p, section_number);

    // CMsgVoiceAudio.sample_rate (field 5, wire type 0 => 0x28)
    *p++ = 0x28;
    p = WriteVarint32(p, sample_rate);

    // CMsgVoiceAudio.num_packets (field 7, wire type 0 => 0x38)
    *p++ = 0x38;
    p = WriteVarint32(p, packet_count);

    // CMsgVoiceAudio.packet_offsets (field 8, packed => wire type 2 => 0x42)
    *p++ = 0x42;
    p = WriteVarint32(p, static_cast<uint32_t>(packed_offsets_len));
    for (uint32_t i = 0; i < packet_count; ++i) {
        p = WriteVarint32(p, packet_offsets[i]);
    }

    // CSVCMsg_VoiceData.entity (field 8, wire type 0 => 0x40)
    *p++ = 0x40;
    p = WriteVarint64(p, ent_u64);

    return static_cast<size_t>(p - out_buf);
}

bool PopulateVoiceDataProto(
    void* proto_msg_lite,
    uint32_t section_number,
    const uint8_t* opus_payload,
    size_t opus_len,
    const uint32_t* packet_offsets,
    uint32_t packet_count) noexcept
{
    if (!proto_msg_lite) {
        return false;
    }

    // Stack buffer: 3 frames * 1275 bytes max + ~64 bytes proto overhead = 3889 bytes.
    alignas(64) uint8_t wire[4096];
    const size_t wire_len = EncodeVoiceDataWire(
        wire, sizeof(wire),
        section_number,
        opus_payload, opus_len,
        packet_offsets, packet_count);
    if (wire_len == 0) {
        return false;
    }

    auto* msg = static_cast<google::protobuf::MessageLite*>(proto_msg_lite);
    return msg->ParsePartialFromArray(wire, static_cast<int>(wire_len));
}

} // namespace audio_ext
