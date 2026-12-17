// Bit-level RBSP reader with optional syntax-element recording.
#pragma once

#include <cstdint>
#include <stdexcept>
#include <string>
#include <vector>

namespace cpb {

// Generic tree of decoded syntax elements used by the UI (HRD / SEI views).
struct SyntaxNode {
    std::string name;
    std::string value;
    std::vector<SyntaxNode> children;

    SyntaxNode() = default;
    SyntaxNode(std::string n, std::string v = {}) : name(std::move(n)), value(std::move(v)) {}
    SyntaxNode& add(std::string n, std::string v = {}) {
        children.emplace_back(std::move(n), std::move(v));
        return children.back();
    }
    const SyntaxNode* find(const std::string& n) const {
        if (name == n) return this;
        for (const auto& c : children)
            if (const SyntaxNode* f = c.find(n)) return f;
        return nullptr;
    }
};

struct BitstreamError : std::runtime_error {
    using std::runtime_error::runtime_error;
};

// Remove emulation prevention bytes (0x000003 -> 0x0000).
inline std::vector<uint8_t> ebspToRbsp(const uint8_t* data, size_t size) {
    std::vector<uint8_t> out;
    out.reserve(size);
    int zeros = 0;
    for (size_t i = 0; i < size; ++i) {
        uint8_t b = data[i];
        if (zeros >= 2 && b == 0x03) {
            zeros = 0;
            continue;
        }
        out.push_back(b);
        zeros = (b == 0) ? zeros + 1 : 0;
    }
    return out;
}

class BitReader {
public:
    BitReader(const uint8_t* data, size_t size) : m_data(data), m_size(size) {}
    explicit BitReader(const std::vector<uint8_t>& v) : m_data(v.data()), m_size(v.size()) {}

    // ---- recording -------------------------------------------------------
    void setRecorder(SyntaxNode* root) {
        m_stack.clear();
        if (root) m_stack.push_back(root);
    }
    bool recording() const { return !m_stack.empty(); }
    void pushNode(const std::string& name) {
        if (m_stack.empty()) return;
        SyntaxNode& n = m_stack.back()->add(name);
        m_stack.push_back(&n);
    }
    void popNode() {
        if (m_stack.size() > 1) m_stack.pop_back();
    }
    void note(const std::string& name, const std::string& value) {
        if (!m_stack.empty()) m_stack.back()->add(name, value);
    }

    // ---- raw access -------------------------------------------------------
    size_t bitPos() const { return m_pos; }
    size_t bitsLeft() const { return m_size * 8 > m_pos ? m_size * 8 - m_pos : 0; }
    bool byteAligned() const { return (m_pos & 7) == 0; }

    uint32_t bits(int n) {
        if (n == 0) return 0;
        if (n > 32) throw BitstreamError("read > 32 bits");
        if (m_pos + n > m_size * 8) throw BitstreamError("bitstream overrun");
        uint32_t v = 0;
        for (int i = 0; i < n; ++i) {
            size_t byte = m_pos >> 3;
            int shift = 7 - int(m_pos & 7);
            v = (v << 1) | ((m_data[byte] >> shift) & 1u);
            ++m_pos;
        }
        return v;
    }
    uint64_t bits64(int n) {
        if (n <= 32) return bits(n);
        uint64_t hi = bits(n - 32);
        return (hi << 32) | bits(32);
    }
    void skip(size_t n) {
        if (m_pos + n > m_size * 8) throw BitstreamError("bitstream overrun");
        m_pos += n;
    }
    void alignToByte() { m_pos = (m_pos + 7) & ~size_t(7); }

    uint32_t ueRaw() {
        int lz = 0;
        while (bits(1) == 0) {
            if (++lz > 31) throw BitstreamError("invalid exp-golomb code");
        }
        if (lz == 0) return 0;
        uint64_t v = (uint64_t(1) << lz) - 1 + bits(lz);
        return uint32_t(v);
    }
    int32_t seRaw() {
        uint32_t k = ueRaw();
        return (k & 1) ? int32_t((k + 1) / 2) : -int32_t(k / 2);
    }

    // ---- recorded syntax elements ----------------------------------------
    uint32_t u(int n, const char* name) {
        uint32_t v = bits(n);
        record(name, std::to_string(v));
        return v;
    }
    uint64_t u64(int n, const char* name) {
        uint64_t v = bits64(n);
        record(name, std::to_string(v));
        return v;
    }
    bool flag(const char* name) { return u(1, name) != 0; }
    uint32_t ue(const char* name) {
        uint32_t v = ueRaw();
        record(name, std::to_string(v));
        return v;
    }
    int32_t se(const char* name) {
        int32_t v = seRaw();
        record(name, std::to_string(v));
        return v;
    }

    // Detect rbsp trailing bits / more_rbsp_data()
    bool moreRbspData() const {
        if (m_pos >= m_size * 8) return false;
        // find last 1 bit in buffer
        size_t last = m_size;
        while (last > 0 && m_data[last - 1] == 0) --last;
        if (last == 0) return false;
        uint8_t b = m_data[last - 1];
        int tz = 0;
        while (((b >> tz) & 1) == 0) ++tz;
        size_t stopBit = (last - 1) * 8 + (7 - tz);
        return m_pos < stopBit;
    }

private:
    void record(const char* name, const std::string& v) {
        if (!m_stack.empty()) m_stack.back()->add(name, v);
    }

    const uint8_t* m_data;
    size_t m_size;
    size_t m_pos = 0;
    std::vector<SyntaxNode*> m_stack;
};

// RAII helper to create a nested syntax node while parsing.
class SyntaxScope {
public:
    SyntaxScope(BitReader& r, const std::string& name) : m_r(r) { m_r.pushNode(name); }
    ~SyntaxScope() { m_r.popNode(); }
    SyntaxScope(const SyntaxScope&) = delete;
    SyntaxScope& operator=(const SyntaxScope&) = delete;

private:
    BitReader& m_r;
};

} // namespace cpb
