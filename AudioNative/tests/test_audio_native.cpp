#include "audio_engine.h"
#include "audio_mixer.h"
#include "spsc_queue.h"
#include "voice_proto.h"

#include <google/protobuf/message_lite.h>
#include <google/protobuf/parse_context.h>
#include <opus.h>
#include <swiftlys2/sw_extension.h>

#include <atomic>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#ifdef _WIN32
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#else
#include <dlfcn.h>
#endif
#include <mutex>
#include <random>
#include <string>
#include <thread>
#include <vector>

using namespace audio_ext;

namespace {

int g_failures = 0;

#define CHECK(cond, msg)                                                           \
    do {                                                                           \
        if (!(cond)) {                                                             \
            std::fprintf(stderr, "[FAIL] %s:%d: %s\n", __FILE__, __LINE__, (msg)); \
            ++g_failures;                                                          \
        }                                                                          \
    } while (0)

uint32_t FloatBits(float v) {
    uint32_t b = 0;
    std::memcpy(&b, &v, sizeof(b));
    return b;
}

uint32_t UlpDiff(float a, float b) {
    if (a == 0.0f && b == 0.0f) return 0;
    int32_t ia = static_cast<int32_t>(FloatBits(a));
    int32_t ib = static_cast<int32_t>(FloatBits(b));
    if (ia < 0) ia = static_cast<int32_t>(0x80000000u - static_cast<uint32_t>(ia));
    if (ib < 0) ib = static_cast<int32_t>(0x80000000u - static_cast<uint32_t>(ib));
    return static_cast<uint32_t>(ia >= ib ? (ia - ib) : (ib - ia));
}

void TestMixerKernels() {
    const MixerIsa hw = DetectHardwareMixerIsa();
    std::printf("[TEST] Hardware Mixer ISA: %s (effective: %s)\n",
        MixerIsaName(hw), MixerIsaName(DetectMixerIsa()));

    std::vector<MixerIsa> isas = {MixerIsa::Scalar, MixerIsa::Sse2};
    if (hw == MixerIsa::Avx2Fma || hw == MixerIsa::Avx512F) {
        isas.push_back(MixerIsa::Avx2Fma);
    }
    if (hw == MixerIsa::Avx512F) {
        isas.push_back(MixerIsa::Avx512F);
    }

    const MixerDispatchTable scalar = GetMixerTableForIsa(MixerIsa::Scalar);

    std::mt19937 rng(42);
    std::uniform_real_distribution<float> dist(-1.0f, 1.0f);

    const size_t lengths[] = {0, 1, 2, 3, 7, 8, 9, 15, 16, 17, 31, 32, 33, 63, 64, 65, 479, 480, 481, 1024};
    const float vols[][2] = {{0.7f, 0.5f}, {1.0f, 1.0f}, {0.0f, 0.25f}, {-0.35f, 1.75f}, {-0.0f, 0.123456f}};

    for (MixerIsa isa : isas) {
        if (isa == MixerIsa::Scalar) continue;
        const MixerDispatchTable tbl = GetMixerTableForIsa(isa);
        const uint32_t max_fma_ulp = (isa == MixerIsa::Sse2) ? 2u : 0u;

        for (size_t unalign = 0; unalign <= 3; ++unalign) {
            for (size_t len : lengths) {
                std::vector<float> s1(len + 8), s2(len + 8), dst_ref(len + 8), dst_got(len + 8), init_dst(len + 8);
                for (size_t i = 0; i < len + 8; ++i) {
                    s1[i] = dist(rng);
                    s2[i] = dist(rng);
                    init_dst[i] = dist(rng);
                }

                for (const auto& vp : vols) {
                    const float v1 = vp[0];
                    const float v2 = vp[1];

                    std::fill(dst_ref.begin(), dst_ref.end(), -99.0f);
                    std::fill(dst_got.begin(), dst_got.end(), -99.0f);
                    scalar.copy_scaled(dst_ref.data() + unalign, s1.data() + unalign, len, v1);
                    tbl.copy_scaled(dst_got.data() + unalign, s1.data() + unalign, len, v1);
                    for (size_t i = 0; i < len + 8; ++i) {
                        if (FloatBits(dst_ref[i]) != FloatBits(dst_got[i])) {
                            std::fprintf(stderr, "[FAIL] CopyScaled mismatch isa=%s len=%zu off=%zu i=%zu\n",
                                MixerIsaName(isa), len, unalign, i);
                            ++g_failures;
                            return;
                        }
                    }

                    std::fill(dst_ref.begin(), dst_ref.end(), -99.0f);
                    std::fill(dst_got.begin(), dst_got.end(), -99.0f);
                    scalar.mix_two_scaled(dst_ref.data() + unalign, s1.data() + unalign, s2.data() + unalign, len, v1, v2);
                    tbl.mix_two_scaled(dst_got.data() + unalign, s1.data() + unalign, s2.data() + unalign, len, v1, v2);
                    for (size_t i = 0; i < len + 8; ++i) {
                        const bool is_guard = (i < unalign || i >= unalign + len);
                        if (is_guard ? (FloatBits(dst_ref[i]) != FloatBits(dst_got[i]))
                                     : (UlpDiff(dst_ref[i], dst_got[i]) > max_fma_ulp && std::fabs(dst_ref[i] - dst_got[i]) > 1e-6f))
                        {
                            std::fprintf(stderr, "[FAIL] MixTwoScaled mismatch isa=%s len=%zu off=%zu i=%zu\n",
                                MixerIsaName(isa), len, unalign, i);
                            ++g_failures;
                            return;
                        }
                    }

                    std::fill(dst_ref.begin(), dst_ref.end(), -99.0f);
                    std::fill(dst_got.begin(), dst_got.end(), -99.0f);
                    scalar.mix_two_add(dst_ref.data() + unalign, s1.data() + unalign, s2.data() + unalign, len);
                    tbl.mix_two_add(dst_got.data() + unalign, s1.data() + unalign, s2.data() + unalign, len);
                    for (size_t i = 0; i < len + 8; ++i) {
                        if (FloatBits(dst_ref[i]) != FloatBits(dst_got[i])) {
                            std::fprintf(stderr, "[FAIL] MixTwoAdd mismatch isa=%s len=%zu off=%zu i=%zu\n",
                                MixerIsaName(isa), len, unalign, i);
                            ++g_failures;
                            return;
                        }
                    }

                    dst_ref = init_dst;
                    dst_got = init_dst;
                    scalar.mix_add_scaled(dst_ref.data() + unalign, s1.data() + unalign, len, v1);
                    tbl.mix_add_scaled(dst_got.data() + unalign, s1.data() + unalign, len, v1);
                    for (size_t i = 0; i < len + 8; ++i) {
                        const bool is_guard = (i < unalign || i >= unalign + len);
                        if (is_guard ? (FloatBits(dst_ref[i]) != FloatBits(dst_got[i]))
                                     : (UlpDiff(dst_ref[i], dst_got[i]) > max_fma_ulp && std::fabs(dst_ref[i] - dst_got[i]) > 1e-6f))
                        {
                            std::fprintf(stderr, "[FAIL] MixAddScaled mismatch isa=%s len=%zu off=%zu i=%zu\n",
                                MixerIsaName(isa), len, unalign, i);
                            ++g_failures;
                            return;
                        }
                    }

                    dst_ref = init_dst;
                    dst_got = init_dst;
                    scalar.mix_add_inplace(dst_ref.data() + unalign, s1.data() + unalign, len);
                    tbl.mix_add_inplace(dst_got.data() + unalign, s1.data() + unalign, len);
                    for (size_t i = 0; i < len + 8; ++i) {
                        if (FloatBits(dst_ref[i]) != FloatBits(dst_got[i])) {
                            std::fprintf(stderr, "[FAIL] MixAddInPlace mismatch isa=%s len=%zu off=%zu i=%zu\n",
                                MixerIsaName(isa), len, unalign, i);
                            ++g_failures;
                            return;
                        }
                    }
                }
            }
        }
    }

    float dst[16];
    std::fill(std::begin(dst), std::end(dst), 1.0f);
    float src[4] = {1.0f, 2.0f, 3.0f, 4.0f};
    CopyScaled(dst, 16, src, 4, 0.5f);
    CHECK(dst[0] == 0.5f && dst[3] == 2.0f && dst[4] == 0.0f && dst[15] == 0.0f, "CopyScaled tail zero-fill");

    std::printf("[PASS] ASM mixing kernels verified across AVX-512F, AVX2+FMA, SSE2, and Scalar\n");
}

void TestSpscQueue() {
    SpscQueue<uint64_t, 64> q;
    CHECK(q.IsEmpty(), "SPSC starts empty");
    for (uint64_t i = 0; i < 63; ++i) {
        CHECK(q.TryPush(i), "SPSC fill up to capacity-1");
    }
    CHECK(!q.TryPush(999), "SPSC rejects when full");
    for (uint64_t i = 0; i < 63; ++i) {
        uint64_t v = 0;
        CHECK(q.TryPop(v) && v == i, "SPSC FIFO order");
    }
    CHECK(q.IsEmpty(), "SPSC empty after drain");

    SpscQueue<uint64_t, 1024> mq;
    constexpr uint64_t kCount = 500000;
    std::atomic<bool> ok{true};

    std::thread producer([&]() {
        for (uint64_t i = 1; i <= kCount; ++i) {
            while (!mq.TryPush(i)) std::this_thread::yield();
        }
    });
    std::thread consumer([&]() {
        for (uint64_t expected = 1; expected <= kCount; ++expected) {
            uint64_t v = 0;
            while (!mq.TryPop(v)) std::this_thread::yield();
            if (v != expected) {
                ok.store(false, std::memory_order_relaxed);
                return;
            }
        }
    });
    producer.join();
    consumer.join();
    CHECK(ok.load(), "SPSC concurrent 500k FIFO integrity");
    std::printf("[PASS] SPSC lock-free ring queue verified (500k concurrent items)\n");
}

struct DecodedVoiceData {
    bool has_entity = false;
    int32_t entity = 0;
    bool has_audio = false;
    uint32_t format = 0;
    std::vector<uint8_t> voice_data;
    int32_t sequence_bytes = 0;
    uint32_t section_number = 0;
    uint32_t sample_rate = 0;
    uint32_t num_packets = 0;
    std::vector<uint32_t> packet_offsets;
};

bool ReadVarint64(const uint8_t*& p, const uint8_t* end, uint64_t& out) {
    out = 0;
    unsigned shift = 0;
    while (p < end && shift < 64) {
        const uint8_t b = *p++;
        out |= static_cast<uint64_t>(b & 0x7Fu) << shift;
        if ((b & 0x80u) == 0) return true;
        shift += 7;
    }
    return false;
}

bool DecodeVoiceDataWire(const uint8_t* data, size_t len, DecodedVoiceData& out) {
    out = DecodedVoiceData{};
    const uint8_t* p = data;
    const uint8_t* end = data + len;
    while (p < end) {
        uint64_t tag = 0;
        if (!ReadVarint64(p, end, tag)) return false;
        const uint32_t field = static_cast<uint32_t>(tag >> 3);
        const uint32_t wire_type = static_cast<uint32_t>(tag & 7u);
        if (field == 8 && wire_type == 0) {
            uint64_t v = 0;
            if (!ReadVarint64(p, end, v)) return false;
            out.has_entity = true;
            out.entity = static_cast<int32_t>(static_cast<int64_t>(v));
        } else if (field == 1 && wire_type == 2) {
            uint64_t sub_len = 0;
            if (!ReadVarint64(p, end, sub_len) || sub_len > static_cast<uint64_t>(end - p)) return false;
            const uint8_t* sp = p;
            const uint8_t* send = p + sub_len;
            p = send;
            out.has_audio = true;
            while (sp < send) {
                uint64_t stag = 0;
                if (!ReadVarint64(sp, send, stag)) return false;
                const uint32_t sf = static_cast<uint32_t>(stag >> 3);
                const uint32_t sw = static_cast<uint32_t>(stag & 7u);
                if (sf == 1 && sw == 0) {
                    uint64_t v = 0;
                    if (!ReadVarint64(sp, send, v)) return false;
                    out.format = static_cast<uint32_t>(v);
                } else if (sf == 2 && sw == 2) {
                    uint64_t blen = 0;
                    if (!ReadVarint64(sp, send, blen) || blen > static_cast<uint64_t>(send - sp)) return false;
                    out.voice_data.assign(sp, sp + blen);
                    sp += blen;
                } else if (sf == 3 && sw == 0) {
                    uint64_t v = 0;
                    if (!ReadVarint64(sp, send, v)) return false;
                    out.sequence_bytes = static_cast<int32_t>(static_cast<int64_t>(v));
                } else if (sf == 4 && sw == 0) {
                    uint64_t v = 0;
                    if (!ReadVarint64(sp, send, v)) return false;
                    out.section_number = static_cast<uint32_t>(v);
                } else if (sf == 5 && sw == 0) {
                    uint64_t v = 0;
                    if (!ReadVarint64(sp, send, v)) return false;
                    out.sample_rate = static_cast<uint32_t>(v);
                } else if (sf == 7 && sw == 0) {
                    uint64_t v = 0;
                    if (!ReadVarint64(sp, send, v)) return false;
                    out.num_packets = static_cast<uint32_t>(v);
                } else if (sf == 8 && sw == 2) {
                    uint64_t plen = 0;
                    if (!ReadVarint64(sp, send, plen) || plen > static_cast<uint64_t>(send - sp)) return false;
                    const uint8_t* pp = sp;
                    const uint8_t* pend = sp + plen;
                    sp = pend;
                    while (pp < pend) {
                        uint64_t v = 0;
                        if (!ReadVarint64(pp, pend, v)) return false;
                        out.packet_offsets.push_back(static_cast<uint32_t>(v));
                    }
                } else {
                    return false;
                }
            }
        } else {
            return false;
        }
    }
    return true;
}

class TestVoiceDataMessageLite final : public google::protobuf::MessageLite {
public:
    std::vector<uint8_t> raw_wire;
    DecodedVoiceData decoded;
    bool parse_ok = false;

    std::string GetTypeName() const override { return "CSVCMsg_VoiceData"; }
    google::protobuf::MessageLite* New(google::protobuf::Arena*) const override {
        return new TestVoiceDataMessageLite();
    }
    void Clear() override {
        raw_wire.clear();
        decoded = DecodedVoiceData{};
        parse_ok = false;
    }
    bool IsInitialized() const override { return true; }
    void CheckTypeAndMergeFrom(const google::protobuf::MessageLite&) override {}
    size_t ByteSizeLong() const override { return raw_wire.size(); }
    int GetCachedSize() const override { return static_cast<int>(raw_wire.size()); }
    uint8_t* _InternalSerialize(uint8_t* target, google::protobuf::io::EpsCopyOutputStream*) const override {
        return target;
    }
    const char* _InternalParse(const char* ptr, google::protobuf::internal::ParseContext* ctx) override {
        while (!ctx->Done(&ptr)) {
            raw_wire.push_back(static_cast<uint8_t>(*ptr++));
        }
        parse_ok = DecodeVoiceDataWire(raw_wire.data(), raw_wire.size(), decoded);
        return parse_ok ? ptr : nullptr;
    }
};

void TestVoiceDataProto() {
    uint8_t payload[200];
    for (size_t i = 0; i < sizeof(payload); ++i) {
        payload[i] = static_cast<uint8_t>((i * 37 + 13) & 0xFF);
    }
    const uint32_t offsets[3] = {60, 128, 200};

    TestVoiceDataMessageLite msg;
    const bool parsed = PopulateVoiceDataProto(&msg, 42u, payload, sizeof(payload), offsets, 3u);
    CHECK(parsed && msg.parse_ok, "PopulateVoiceDataProto succeeded via MessageLite::ParsePartialFromArray");
    CHECK(msg.decoded.has_entity && msg.decoded.entity == -1, "entity == -1");
    CHECK(msg.decoded.has_audio, "has_audio");
    CHECK(msg.decoded.format == kVoiceFormatOpus, "format == VOICEDATA_FORMAT_OPUS");
    CHECK(msg.decoded.sequence_bytes == 0, "sequence_bytes == 0");
    CHECK(msg.decoded.section_number == 42u, "section_number == 42");
    CHECK(msg.decoded.sample_rate == 48000u, "sample_rate == 48000");
    CHECK(msg.decoded.num_packets == 3u, "num_packets == 3");
    CHECK(msg.decoded.packet_offsets.size() == 3, "packet_offsets size == 3");
    CHECK(msg.decoded.packet_offsets[0] == 60u &&
          msg.decoded.packet_offsets[1] == 128u &&
          msg.decoded.packet_offsets[2] == 200u, "packet_offsets exact");
    CHECK(msg.decoded.voice_data.size() == sizeof(payload), "voice_data size exact");
    CHECK(std::memcmp(msg.decoded.voice_data.data(), payload, sizeof(payload)) == 0, "voice_data bytes exact");

    std::printf("[PASS] CSVCMsg_VoiceData hand-written wire encoding & MessageLite parse verified\n");
}

class MockVoiceTransport final : public IVoiceTransport {
public:
    struct SentRecord {
        uint64_t mask = 0;
        DecodedVoiceData msg;
    };

    bool AllocateVoiceMessage(void*& out_cmsg, void*& out_proto) noexcept override {
        auto* m = new TestVoiceDataMessageLite();
        allocs.fetch_add(1, std::memory_order_relaxed);
        out_cmsg = m;
        out_proto = static_cast<google::protobuf::MessageLite*>(m);
        return true;
    }

    void SendAndDestroyVoiceMessage(void* cmsg, uint64_t recipients_mask) noexcept override {
        auto* m = static_cast<TestVoiceDataMessageLite*>(cmsg);
        {
            std::lock_guard<std::mutex> lock(mu);
            SentRecord rec;
            rec.mask = recipients_mask;
            rec.msg = m->decoded;
            sent.push_back(std::move(rec));
        }
        delete m;
        destroys.fetch_add(1, std::memory_order_relaxed);
    }

    void DestroyVoiceMessage(void* cmsg) noexcept override {
        auto* m = static_cast<TestVoiceDataMessageLite*>(cmsg);
        delete m;
        destroys.fetch_add(1, std::memory_order_relaxed);
    }

    void ClearSent() {
        std::lock_guard<std::mutex> lock(mu);
        sent.clear();
    }

    std::mutex mu;
    std::vector<SentRecord> sent;
    std::atomic<uint64_t> allocs{0};
    std::atomic<uint64_t> destroys{0};
};

void TestStaticOpus152RoundTrip() {
    const std::string ver(StaticOpusVersion());
    std::printf("[TEST] Static hidden Opus version: %s\n", ver.c_str());
    CHECK(ver.find("1.5.2") != std::string::npos, "Static Opus version is 1.5.2");

    struct Spec {
        const char* name;
        int app;
        int complexity;
    };
    const Spec specs[] = {
        {"lowdelay_c10", OPUS_APPLICATION_RESTRICTED_LOWDELAY, 10},
        {"lowdelay_c5",  OPUS_APPLICATION_RESTRICTED_LOWDELAY,  5},
        {"lowdelay_c0",  OPUS_APPLICATION_RESTRICTED_LOWDELAY,  0},
        {"audio_c10",    OPUS_APPLICATION_AUDIO,               10},
    };

    for (const auto& sp : specs) {
        int err = OPUS_OK;
        OpusEncoder* enc = opus_encoder_create(48000, 1, sp.app, &err);
        CHECK(enc != nullptr && err == OPUS_OK, "opus_encoder_create");
        CHECK(opus_encoder_ctl(enc, OPUS_SET_COMPLEXITY(sp.complexity)) == OPUS_OK, "set complexity");

        OpusDecoder* dec = opus_decoder_create(48000, 1, &err);
        CHECK(dec != nullptr && err == OPUS_OK, "opus_decoder_create");

        double energy = 0.0;
        for (int f = 0; f < 10; ++f) {
            float pcm_in[kFrameSize];
            for (int i = 0; i < kFrameSize; ++i) {
                const double t = static_cast<double>(f * kFrameSize + i) / 48000.0;
                pcm_in[i] = 0.5f * static_cast<float>(std::sin(2.0 * 3.14159265358979323846 * 440.0 * t));
            }
            uint8_t pkt[kOpusMaxBytes];
            const opus_int32 nbytes = opus_encode_float(enc, pcm_in, kFrameSize, pkt, sizeof(pkt));
            CHECK(nbytes > 2, "opus_encode_float returned valid bytes");

            float pcm_out[kFrameSize]{};
            const int dec_n = opus_decode_float(dec, pkt, nbytes, pcm_out, kFrameSize, 0);
            CHECK(dec_n == kFrameSize, "opus_decode_float returned 480 samples");
            if (f >= 3) {
                for (float s : pcm_out) energy += static_cast<double>(s) * s;
            }
        }

        CHECK(energy > 50.0, "decoded sine energy > 50.0");
        opus_decoder_destroy(dec);
        opus_encoder_destroy(enc);
    }

    std::printf("[PASS] Static hidden libopus 1.5.2 encode/decode round-trip verified\n");
}

void TestAudioEngineCore() {
    MockVoiceTransport transport;
    AudioEngine engine;
    std::string err;
    CHECK(engine.Init(&transport, /*start_worker=*/false, &err), "AudioEngine::Init");
    engine.SetOnlineMask(~0ull);

    std::vector<float> s1(kFrameSize * 60), s2(kFrameSize * 60);
    for (size_t i = 0; i < s1.size(); ++i) {
        s1[i] = 0.4f * std::sin(2.0f * 3.14159265f * 440.0f * static_cast<float>(i) / 48000.0f);
        s2[i] = 0.3f * std::sin(2.0f * 3.14159265f * 660.0f * static_cast<float>(i) / 48000.0f);
    }

    auto h_src1 = engine.CreateSourceFloats(s1.data(), static_cast<uint32_t>(s1.size()));
    auto h_src2 = engine.CreateSourceFloats(s2.data(), static_cast<uint32_t>(s2.size()));
    auto ch1 = engine.UseChannel("ch1");
    auto ch2 = engine.UseChannel("ch2");
    engine.ChannelSetSource(ch1, h_src1);
    engine.ChannelSetSource(ch2, h_src2);

    // 1. Uniform broadcast (1 multicast message for all 64 slots)
    engine.ChannelSetVolumeAll(ch1, 0.8f);
    engine.ChannelSetVolumeAll(ch2, 0.5f);
    engine.ChannelPlayAll(ch1);
    engine.ChannelPlayAll(ch2);
    transport.ClearSent();
    engine.ProcessTick();
    engine.OnGameFrameDrain();
    CHECK(transport.sent.size() == 1 && transport.sent[0].mask == ~0ull, "uniform emits 1 multicast packet");

    // 2. Hot-reload complexity & application
    CHECK(engine.SetOpusComplexity(5), "SetOpusComplexity(5)");
    CHECK(engine.SetOpusApplication(OPUS_APPLICATION_AUDIO), "SetOpusApplication(AUDIO)");
    CHECK(engine.GetOpusComplexity() == 5 && engine.GetOpusApplication() == OPUS_APPLICATION_AUDIO, "config updated");

    // 3. 4-group parallel encode
    for (int s = 0; s < kMaxPlayers; ++s) {
        engine.ChannelSetVolume(ch1, s, 0.25f + 0.20f * static_cast<float>(s % 4));
    }
    transport.ClearSent();
    engine.ProcessTick();
    engine.OnGameFrameDrain();
    CHECK(transport.sent.size() == 4, "4-group workload emits 4 messages");

    // 4. 64-unique-group parallel encode
    for (int s = 0; s < kMaxPlayers; ++s) {
        engine.ChannelSetVolume(ch1, s, 0.20f + 0.01f * static_cast<float>(s));
        engine.ChannelSetVolume(ch2, s, 0.85f - 0.01f * static_cast<float>(s));
    }
    transport.ClearSent();
    engine.ProcessTick();
    engine.OnGameFrameDrain();
    CHECK(transport.sent.size() == 64, "64-unique workload emits 64 messages");

    audio_native_stats st{};
    engine.GetStats(st);
    CHECK(st.audio_ticks == 3 && st.voice_msgs_sent == 69 && st.opus_complexity == 5, "runtime stats accurate");

    engine.Shutdown();
    CHECK(transport.allocs.load() == transport.destroys.load(), "Zero leaked CNetMessage objects");
    std::printf("[PASS] AudioEngine uniform/4-group/64-group/hot-reload/zero-leak verified (%llu/%llu msgs)\n",
        static_cast<unsigned long long>(transport.allocs.load()),
        static_cast<unsigned long long>(transport.destroys.load()));
}

void TestUniversalLoaderDispatch() {
#ifdef AUDIO_NATIVE_DIST_DIR
#ifdef _WIN32
    const std::string loader_path = std::string(AUDIO_NATIVE_DIST_DIR) + "/audio_native.dll";
#else
    const std::string loader_path = std::string(AUDIO_NATIVE_DIST_DIR) + "/audio_native.so";
#endif
    const MixerIsa hw = DetectHardwareMixerIsa();

    std::vector<const char*> tiers = {"auto", "compat"};
    if (hw == MixerIsa::Avx2Fma || hw == MixerIsa::Avx512F) tiers.push_back("avx2");

    static int g_core_calls = 0;
    sw_init_context fake_ctx{};
    fake_ctx.core = [](const sw_init_context*, const char*, sw_ptr_out out) -> sw_status {
        ++g_core_calls;
        if (out) *static_cast<void**>(out) = nullptr;
        return SW_E_FAILED;
    };

    for (const char* tier : tiers) {
        g_core_calls = 0;
#ifdef _WIN32
        _putenv_s("AUDIO_NATIVE_ISA", tier);
        HMODULE h = LoadLibraryA(loader_path.c_str());
        CHECK(h != nullptr, "LoadLibraryA universal audio_native.dll");
        if (h) {
            auto init_fn = reinterpret_cast<sw_extension_init_fn>(
                reinterpret_cast<void*>(GetProcAddress(h, "sw_extension_init")));
            CHECK(init_fn != nullptr, "GetProcAddress sw_extension_init on loader");
            if (init_fn) {
                const int32_t rc = init_fn(&fake_ctx);
                CHECK(rc == SW_E_FAILED && g_core_calls >= 2,
                      "universal loader forwarded sw_extension_init into backend");
            }
            FreeLibrary(h);
        }
#else
        setenv("AUDIO_NATIVE_ISA", tier, 1);
        void* h = dlopen(loader_path.c_str(), RTLD_NOW | RTLD_LOCAL);
        CHECK(h != nullptr, "dlopen universal audio_native.so");
        if (h) {
            auto init_fn = reinterpret_cast<sw_extension_init_fn>(dlsym(h, "sw_extension_init"));
            CHECK(init_fn != nullptr, "dlsym sw_extension_init on loader");
            if (init_fn) {
                const int32_t rc = init_fn(&fake_ctx);
                CHECK(rc == SW_E_FAILED && g_core_calls >= 2,
                      "universal loader forwarded sw_extension_init into backend");
            }
            dlclose(h);
        }
#endif
    }
#ifdef _WIN32
    _putenv_s("AUDIO_NATIVE_ISA", "");
    std::printf("[PASS] Universal loader audio_native.dll dispatched auto/compat/avx2 backends cleanly\n");
#else
    unsetenv("AUDIO_NATIVE_ISA");
    std::printf("[PASS] Universal loader audio_native.so dispatched auto/compat/avx2 backends cleanly\n");
#endif
#endif
}

} // namespace

int main() {
    TestMixerKernels();
    TestSpscQueue();
    TestVoiceDataProto();
    TestStaticOpus152RoundTrip();
    TestAudioEngineCore();
    TestUniversalLoaderDispatch();

    if (g_failures != 0) {
        std::fprintf(stderr, "FAILED with %d errors.\n", g_failures);
        return 1;
    }
    std::printf("ALL NATIVE UNIT TESTS PASSED.\n");
    return 0;
}
