#include "config_loader.h"

#include <algorithm>
#include <cctype>
#include <cstdlib>
#include <fstream>
#include <sstream>

namespace audio_ext {

namespace {

std::string ToLower(std::string s) {
    for (char& c : s) {
        c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
    }
    return s;
}

bool ExtractRawValue(const std::string& content, const char* key, std::string& out_val) {
    const std::string quoted = std::string("\"") + key + "\"";
    size_t pos = content.find(quoted);
    if (pos == std::string::npos) {
        return false;
    }
    pos = content.find(':', pos + quoted.size());
    if (pos == std::string::npos) {
        return false;
    }
    ++pos;
    while (pos < content.size() && std::isspace(static_cast<unsigned char>(content[pos]))) {
        ++pos;
    }
    if (pos >= content.size()) {
        return false;
    }
    if (content[pos] == '"') {
        ++pos;
        const size_t end = content.find('"', pos);
        if (end == std::string::npos) return false;
        out_val = content.substr(pos, end - pos);
        return true;
    }
    size_t end = pos;
    while (end < content.size() &&
           (std::isalnum(static_cast<unsigned char>(content[end])) ||
            content[end] == '-' || content[end] == '_' || content[end] == '+'))
    {
        ++end;
    }
    if (end == pos) {
        return false;
    }
    out_val = content.substr(pos, end - pos);
    return true;
}

bool ParseIntVal(const std::string& raw, int32_t& out) {
    if (raw == "null" || raw.empty()) return false;
    char* endp = nullptr;
    const long v = std::strtol(raw.c_str(), &endp, 10);
    if (endp == raw.c_str()) return false;
    out = static_cast<int32_t>(v);
    return true;
}

} // namespace

bool LoadNativeAudioConfig(const char* path, NativeAudioConfig& out) {
    if (!path || path[0] == '\0') {
        return false;
    }
    std::ifstream f(path);
    if (!f.is_open()) {
        return false;
    }
    std::ostringstream ss;
    ss << f.rdbuf();
    const std::string content = ss.str();

    std::string val;
    int32_t iv = 0;
    if (ExtractRawValue(content, "opus_complexity", val) && ParseIntVal(val, iv)) {
        out.opus_complexity = std::clamp(iv, 0, 10);
    }
    if (ExtractRawValue(content, "opus_low_delay", val)) {
        const std::string lo = ToLower(val);
        if (lo == "true" || lo == "1") out.opus_low_delay = true;
        else if (lo == "false" || lo == "0") out.opus_low_delay = false;
    }
    if (ExtractRawValue(content, "opus_backend", val) && !val.empty()) {
        out.opus_backend = ToLower(val);
    }
    if (ExtractRawValue(content, "native_isa", val) && !val.empty()) {
        out.native_isa = ToLower(val);
    }

    return true;
}

} // namespace audio_ext
