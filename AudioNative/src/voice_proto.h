#pragma once

#include <cstddef>
#include <cstdint>

namespace audio_ext {

constexpr int kVoiceDataMsgId = 47;           // svc_VoiceData
constexpr uint32_t kVoiceFormatOpus = 2;      // VOICEDATA_FORMAT_OPUS
constexpr uint32_t kVoiceSampleRate = 48000;
constexpr int32_t kVoiceEntityBroadcast = -1;

// Encodes CSVCMsg_VoiceData wire format into out_buf without any heap allocation.
// Returns encoded byte length, or 0 on buffer overflow / invalid args.
size_t EncodeVoiceDataWire(
    uint8_t* out_buf,
    size_t out_cap,
    uint32_t section_number,
    const uint8_t* opus_payload,
    size_t opus_len,
    const uint32_t* packet_offsets,
    uint32_t packet_count,
    int32_t entity = kVoiceEntityBroadcast,
    uint32_t sample_rate = kVoiceSampleRate,
    int32_t sequence_bytes = 0) noexcept;

// Populates a Valve-allocated google::protobuf::MessageLite* (from CNetMessage::AsProto())
// by calling libengine2.so's own virtual Clear() + _InternalParse() via ParsePartialFromArray.
// Zero reflection lookups, zero cross-DSO vtable pointers, zero managed allocations.
bool PopulateVoiceDataProto(
    void* proto_msg_lite,
    uint32_t section_number,
    const uint8_t* opus_payload,
    size_t opus_len,
    const uint32_t* packet_offsets,
    uint32_t packet_count) noexcept;

} // namespace audio_ext
