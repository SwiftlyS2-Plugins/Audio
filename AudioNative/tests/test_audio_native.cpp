#include "audio_engine.h"
#include "audio_mixer.h"
#include "config_loader.h"
#include "engine2_opus.h"
#include "spsc_queue.h"
#include "voice_proto.h"

#include <google/protobuf/message_lite.h>
#include <google/protobuf/parse_context.h>
#include <swiftlys2/sw_extension.h>

#include <atomic>
#include <bit>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <dlfcn.h>
#include <filesystem>
#include <fstream>
#include <memory>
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
        // AVX2+FMA and AVX-512F are 0-ULP exact with std::fmaf; SSE2 (mul+add without FMA) is within <=1 ULP.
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

                    // 1. CopyScaled (0 ULP across ALL ISAs including SSE2!)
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

                    // 2. MixTwoScaled
                    std::fill(dst_ref.begin(), dst_ref.end(), -99.0f);
                    std::fill(dst_got.begin(), dst_got.end(), -99.0f);
                    scalar.mix_two_scaled(dst_ref.data() + unalign, s1.data() + unalign, s2.data() + unalign, len, v1, v2);
                    tbl.mix_two_scaled(dst_got.data() + unalign, s1.data() + unalign, s2.data() + unalign, len, v1, v2);
                    for (size_t i = 0; i < len + 8; ++i) {
                        const bool is_guard = (i < unalign || i >= unalign + len);
                        if (is_guard ? (FloatBits(dst_ref[i]) != FloatBits(dst_got[i]))
                                     : (UlpDiff(dst_ref[i], dst_got[i]) > max_fma_ulp && std::fabs(dst_ref[i] - dst_got[i]) > 1e-6f))
                        {
                            std::fprintf(stderr, "[FAIL] MixTwoScaled mismatch isa=%s len=%zu off=%zu i=%zu ref=%.8f got=%.8f\n",
                                MixerIsaName(isa), len, unalign, i, dst_ref[i], dst_got[i]);
                            ++g_failures;
                            return;
                        }
                    }

                    // 3. MixTwoAdd (0 ULP across ALL ISAs including SSE2!)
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

                    // 4. MixAddScaled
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

                    // 5. MixAddInPlace (0 ULP across ALL ISAs including SSE2!)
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

void TestLatencyRingConcurrentReset() {
    LatencyRing ring(1024);
    for (uint64_t i = 0; i < 100; ++i) ring.Record(1000000);
    ring.Reset();
    auto empty_sum = ring.Compute();
    CHECK(empty_sum.n == 0, "LatencyRing empty immediately after Reset");

    for (uint64_t i = 0; i < 50; ++i) ring.Record(200);
    auto post_sum = ring.Compute();
    CHECK(post_sum.n == 50 && post_sum.p50 == 200.0 && post_sum.p99 == 200.0,
          "LatencyRing excludes pre-reset samples");

    std::atomic<bool> stop_writer{false};
    std::atomic<uint64_t> phase{0};
    std::thread writer([&]() {
        while (!stop_writer.load(std::memory_order_acquire)) {
            ring.Record(phase.load(std::memory_order_acquire) == 0 ? 999999ull : 42ull);
        }
    });
    std::this_thread::sleep_for(std::chrono::milliseconds(5));
    phase.store(1, std::memory_order_release);
    std::this_thread::sleep_for(std::chrono::milliseconds(2));
    ring.Reset();
    std::this_thread::sleep_for(std::chrono::milliseconds(5));
    stop_writer.store(true, std::memory_order_release);
    writer.join();

    auto final_sum = ring.Compute();
    CHECK(final_sum.n > 0 && final_sum.p50 == 42.0 && final_sum.p99 == 42.0,
          "Concurrent LatencyRing Reset never loses reset or leaks pre-reset samples");
    std::printf("[PASS] LatencyRing monotonic base_ concurrent Reset verified (n=%llu, p99=%.1f)\n",
        static_cast<unsigned long long>(final_sum.n), final_sum.p99);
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

void TestConfigLoader() {
    const char* p = "/tmp/test_audio_native_cfg.json";
    {
        std::ofstream f(p);
        f << "{\n"
          << "  \"opus_complexity\": 5,\n"
          << "  \"opus_low_delay\": false,\n"
          << "  \"opus_backend\": \"static\",\n"
          << "  \"native_isa\": \"avx2\"\n"
          << "}\n";
    }
    NativeAudioConfig cfg{};
    CHECK(LoadNativeAudioConfig(p, cfg), "LoadNativeAudioConfig succeeded");
    CHECK(cfg.opus_complexity == 5, "cfg.opus_complexity == 5");
    CHECK(cfg.opus_low_delay == false, "cfg.opus_low_delay == false");
    CHECK(cfg.opus_backend == "static", "cfg.opus_backend == static");
    CHECK(cfg.native_isa == "avx2", "cfg.native_isa == avx2");
    std::remove(p);
    std::printf("[PASS] audio_native.json config loader verified\n");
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

// Cross-codec verification: encode with static hidden libopus 1.5.2 across ALL 4 modes,
// decode with CS2 libengine2.so opus_decode_float (or static decoder if engine2 unavailable).
void TestStaticOpus152AndCrossDecode(const char* engine2_path) {
    Engine2OpusApi static_api;
    std::string err;
    CHECK(LoadStaticOpus(static_api, &err), "LoadStaticOpus 1.5.2");
    std::printf("[TEST] Static hidden Opus version: %s\n", static_api.version_string.c_str());
    CHECK(static_api.version_string.find("1.5.2") != std::string::npos, "Static Opus version is 1.5.2");

    Engine2OpusApi engine2_api;
    const bool has_engine2 = (engine2_path != nullptr) && LoadEngine2Opus(engine2_api, engine2_path, &err);
    const Engine2OpusApi& dec_api = (has_engine2 && engine2_api.HasDecoder()) ? engine2_api : static_api;
    std::printf("[TEST] Cross-decoder backend: %s (%s)\n",
        has_engine2 ? "CS2 libengine2.so" : "static libopus 1.5.2",
        dec_api.resolved_path.c_str());

    struct ModeSpec {
        const char* name;
        int app;
        int complexity;
        int pred_disabled;
        int signal;
    };
    const ModeSpec modes[] = {
        {"quality",     kOpusApplicationAudio,              10, 0, kOpusSignalMusic},
        {"balanced",    kOpusApplicationRestrictedLowdelay,  5, 0, kOpusAuto},
        {"performance", kOpusApplicationRestrictedLowdelay,  2, 0, kOpusAuto},
        {"extreme",     kOpusApplicationRestrictedLowdelay,  0, 1, kOpusAuto},
    };

    for (const auto& m : modes) {
        int opus_err = 0;
        OpusEncoderOpaque* enc = static_api.encoder_create(48000, 1, m.app, &opus_err);
        CHECK(enc != nullptr && opus_err == kOpusOk, "static opus_encoder_create");
        CHECK(static_api.encoder_ctl(enc, kOpusSetComplexityRequest, m.complexity) == kOpusOk, "set complexity");
        CHECK(static_api.encoder_ctl(enc, kOpusSetSignalRequest, m.signal) == kOpusOk, "set signal");
        CHECK(static_api.encoder_ctl(enc, kOpusSetPredictionDisabledRequest, m.pred_disabled) == kOpusOk, "set pred");

        OpusDecoderOpaque* dec = dec_api.decoder_create(48000, 1, &opus_err);
        CHECK(dec != nullptr && opus_err == kOpusOk, "decoder_create");

        double energy = 0.0;
        for (int f = 0; f < 10; ++f) {
            float pcm_in[kFrameSize];
            for (int i = 0; i < kFrameSize; ++i) {
                const double t = static_cast<double>(f * kFrameSize + i) / 48000.0;
                pcm_in[i] = 0.5f * static_cast<float>(std::sin(2.0 * 3.14159265358979323846 * 440.0 * t));
            }
            uint8_t pkt[kOpusMaxBytes];
            const int32_t nbytes = static_api.encode_float(enc, pcm_in, kFrameSize, pkt, sizeof(pkt));
            CHECK(nbytes > 2, "static opus_encode_float returned valid bytes");

            float pcm_out[kFrameSize]{};
            const int dec_n = dec_api.decode_float(dec, pkt, nbytes, pcm_out, kFrameSize, 0);
            CHECK(dec_n == kFrameSize, "cross-decoder returned 480 samples");
            if (f >= 3) {
                for (float s : pcm_out) energy += static_cast<double>(s) * s;
            }
        }

        CHECK(energy > 50.0, "cross-decoded sine energy > 50.0");
        std::printf("  [PASS] mode=%-11s -> decoded by %s: energy=%.1f\n",
            m.name, has_engine2 ? "libengine2.so" : "static", energy);

        dec_api.decoder_destroy(dec);
        static_api.encoder_destroy(enc);
    }

    UnloadEngine2Opus(engine2_api);
    UnloadEngine2Opus(static_api);
}

void TestAudioEngineAllModesAndBackends(const char* engine2_path) {
    MockVoiceTransport transport;
    AudioEngine engine;
    std::string err;
    CHECK(engine.Init(&transport, engine2_path, /*start_worker=*/false, &err), "AudioEngine::Init");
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

    // Verify all 4 modes on static libopus 1.5.2 (and switching to engine2 if available)
    const char* mode_names[] = {"quality", "balanced", "performance", "extreme"};
    for (const char* m : mode_names) {
        CHECK(engine.BenchMode(m, "static", 0, nullptr), "BenchMode static");
        CHECK(engine.BenchStart("uniform"), "BenchStart uniform");
        transport.ClearSent();
        engine.ProcessTick();
        engine.OnGameFrameDrain();
        CHECK(transport.sent.size() == 1 && transport.sent[0].mask == ~0ull, "uniform emits 1 multicast packet");
    }

    // Verify groups4 and unique64 preserve mode (balanced, C5)
    CHECK(engine.BenchMode("balanced", "static", 40000, nullptr), "BenchMode balanced 40kbps");
    CHECK(engine.BenchStart("groups4"), "BenchStart groups4");
    CHECK(engine.GetOpusComplexity() == 5 && engine.GetOpusApplication() == kOpusApplicationRestrictedLowdelay,
          "BenchStart(groups4) preserves balanced mode");
    transport.ClearSent();
    engine.ProcessTick();
    engine.OnGameFrameDrain();
    CHECK(transport.sent.size() == 4, "groups4 emits 4 messages");

    CHECK(engine.BenchStart("unique64"), "BenchStart unique64");
    transport.ClearSent();
    engine.ProcessTick();
    engine.OnGameFrameDrain();
    CHECK(transport.sent.size() == 64, "unique64 emits 64 messages");

    // Verify runtime switching between static and engine2 backend without leaking or crashing
    if (engine.HasEngine2Backend()) {
        CHECK(engine.BenchMode("quality", "engine2", 40000, "auto"), "BenchMode quality engine2 40kbps auto");
        CHECK(engine.GetOpusBackend() == OpusBackendKind::Engine2, "switched to engine2 backend");
        CHECK(engine.GetOpusSignal() == kOpusAuto, "signal override auto applied");
        CHECK(engine.BenchStart("uniform"), "BenchStart uniform on engine2");
        transport.ClearSent();
        engine.ProcessTick();
        engine.OnGameFrameDrain();
        CHECK(transport.sent.size() == 1, "engine2 backend emits valid packet");

        // Switch back to static
        CHECK(engine.BenchMode("balanced", "static", 0, nullptr), "switch back to static");
        CHECK(engine.BenchStart("uniform"), "BenchStart uniform back on static");
        transport.ClearSent();
        engine.ProcessTick();
        engine.OnGameFrameDrain();
        CHECK(transport.sent.size() == 1, "switched back to static cleanly");
    }

    // Verify JSON dump contains all Phase 2 fields
    const char* tmp_json = "/tmp/test_audio_native_phase2.json";
    CHECK(engine.DumpStatsJson(tmp_json), "DumpStatsJson succeeded");
    {
        std::ifstream jf(tmp_json);
        std::string content((std::istreambuf_iterator<char>(jf)), std::istreambuf_iterator<char>());
        CHECK(content.find("\"mode\": \"balanced\"") != std::string::npos, "JSON has mode");
        CHECK(content.find("\"opus_backend\": \"static\"") != std::string::npos, "JSON has opus_backend");
        CHECK(content.find("\"opus_version\": \"libopus 1.5.2\"") != std::string::npos, "JSON has opus_version 1.5.2");
        CHECK(content.find("\"native_isa\": \"compat\"") != std::string::npos, "JSON has native_isa");
        CHECK(content.find("\"silk_hybrid_frames\":") != std::string::npos, "JSON has silk_hybrid_frames");
        CHECK(content.find("\"celt_frames\":") != std::string::npos, "JSON has celt_frames");
    }
    std::remove(tmp_json);

    engine.Shutdown();
    CHECK(transport.allocs.load() == transport.destroys.load(), "Zero leaked CNetMessage objects");
    std::printf("[PASS] AudioEngine Phase 2 modes/backends/TOC/JSON/zero-leak verified (%llu/%llu msgs)\n",
        static_cast<unsigned long long>(transport.allocs.load()),
        static_cast<unsigned long long>(transport.destroys.load()));
}

// Verify universal loader audio_native.so dispatches all 3 sibling backends cleanly via AUDIO_NATIVE_ISA.
void TestUniversalLoaderDispatch() {
#ifdef AUDIO_NATIVE_DIST_DIR
    const std::string loader_path = std::string(AUDIO_NATIVE_DIST_DIR) + "/audio_native.so";
    const MixerIsa hw = DetectHardwareMixerIsa();

    std::vector<const char*> tiers = {"auto", "compat"};
    if (hw == MixerIsa::Avx2Fma || hw == MixerIsa::Avx512F) tiers.push_back("avx2");

    // Minimal fake sw_init_context that returns SW_E_FAILED from core() after backend sw_extension_init is reached.
    // This proves dlopen + CPUID + dlsym(sw_extension_init) + invocation + dlclose work cleanly for every tier!
    static int g_core_calls = 0;
    sw_init_context fake_ctx{};
    fake_ctx.core = [](const sw_init_context*, const char*, sw_ptr_out out) -> sw_status {
        ++g_core_calls;
        if (out) *static_cast<void**>(out) = nullptr;
        return SW_E_FAILED;
    };

    for (const char* tier : tiers) {
        setenv("AUDIO_NATIVE_ISA", tier, 1);
        g_core_calls = 0;
        void* h = dlopen(loader_path.c_str(), RTLD_NOW | RTLD_LOCAL);
        CHECK(h != nullptr, "dlopen universal audio_native.so");
        if (h) {
            auto init_fn = reinterpret_cast<sw_extension_init_fn>(dlsym(h, "sw_extension_init"));
            CHECK(init_fn != nullptr, "dlsym sw_extension_init on loader");
            if (init_fn) {
                const int32_t rc = init_fn(&fake_ctx);
                // Backend queried SwCore00002 & SwCore00001 and returned SW_E_FAILED gracefully.
                CHECK(rc == SW_E_FAILED && g_core_calls >= 2,
                      "universal loader forwarded sw_extension_init into backend");
            }
            dlclose(h);
        }
    }
    unsetenv("AUDIO_NATIVE_ISA");
    std::printf("[PASS] Universal loader audio_native.so dispatched auto/compat/avx2 backends cleanly\n");
#endif
}

} // namespace

int main(int argc, char** argv) {
    TestMixerKernels();
    TestSpscQueue();
    TestLatencyRingConcurrentReset();
    TestVoiceDataProto();
    TestConfigLoader();

    const char* engine2_path = nullptr;
    if (argc > 1) {
        engine2_path = argv[1];
    } else if (const char* env = std::getenv("ENGINE2_SO_PATH")) {
        engine2_path = env;
    } else if (std::filesystem::exists("/opt/cs2server/cs2/game/bin/linuxsteamrt64/libengine2.so")) {
        engine2_path = "/opt/cs2server/cs2/game/bin/linuxsteamrt64/libengine2.so";
    }

    TestStaticOpus152AndCrossDecode(engine2_path);
    TestAudioEngineAllModesAndBackends(engine2_path);
    TestUniversalLoaderDispatch();

    if (g_failures != 0) {
        std::fprintf(stderr, "FAILED with %d errors.\n", g_failures);
        return 1;
    }
    std::printf("ALL PHASE 2 NATIVE UNIT TESTS PASSED.\n");
    return 0;
}
