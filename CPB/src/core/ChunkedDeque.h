// Copy-on-write chunked deque used for the per-AU / per-SEI tables of StreamModel.
//
// The model is snapshotted twice a second while a stream is analysed. With hours of media a plain
// std::deque copy is tens of MB per snapshot (and blocks the reader thread while it runs). Here the
// elements live in fixed-size chunks held by shared_ptr: copying the container copies only the chunk
// pointers, and a chunk is duplicated only when it is written while another copy still shares it
// (in practice just the newest chunk, once per snapshot).
//
// Interface: the subset of std::deque used by the analyser. Iteration is read-only (const_iterator
// also for non-const containers, so that range-for never triggers a copy); modify through
// operator[] / front() / back().
#pragma once

#include <cassert>
#include <cstddef>
#include <iterator>
#include <memory>
#include <vector>

namespace cpb {

template <typename T, unsigned ChunkBits = 12>
class ChunkedDeque {
    static constexpr size_t kChunk = size_t(1) << ChunkBits;
    static constexpr size_t kMask = kChunk - 1;
    using Chunk = std::vector<T>;

public:
    class const_iterator {
    public:
        using iterator_category = std::random_access_iterator_tag;
        using value_type = T;
        using difference_type = std::ptrdiff_t;
        using pointer = const T*;
        using reference = const T&;
        const_iterator() = default;
        const_iterator(const ChunkedDeque* d, size_t i) : m_d(d), m_i(i) {}
        reference operator*() const { return (*m_d)[m_i]; }
        pointer operator->() const { return &(*m_d)[m_i]; }
        reference operator[](difference_type k) const { return (*m_d)[size_t(difference_type(m_i) + k)]; }
        const_iterator& operator++() { ++m_i; return *this; }
        const_iterator operator++(int) { auto t = *this; ++m_i; return t; }
        const_iterator& operator--() { --m_i; return *this; }
        const_iterator operator--(int) { auto t = *this; --m_i; return t; }
        const_iterator& operator+=(difference_type k) { m_i = size_t(difference_type(m_i) + k); return *this; }
        const_iterator& operator-=(difference_type k) { m_i = size_t(difference_type(m_i) - k); return *this; }
        friend const_iterator operator+(const_iterator a, difference_type k) { return a += k; }
        friend const_iterator operator+(difference_type k, const_iterator a) { return a += k; }
        friend const_iterator operator-(const_iterator a, difference_type k) { return a -= k; }
        friend difference_type operator-(const const_iterator& a, const const_iterator& b) {
            return difference_type(a.m_i) - difference_type(b.m_i);
        }
        friend bool operator==(const const_iterator& a, const const_iterator& b) { return a.m_i == b.m_i; }
        friend bool operator!=(const const_iterator& a, const const_iterator& b) { return a.m_i != b.m_i; }
        friend bool operator<(const const_iterator& a, const const_iterator& b) { return a.m_i < b.m_i; }
        friend bool operator>(const const_iterator& a, const const_iterator& b) { return a.m_i > b.m_i; }
        friend bool operator<=(const const_iterator& a, const const_iterator& b) { return a.m_i <= b.m_i; }
        friend bool operator>=(const const_iterator& a, const const_iterator& b) { return a.m_i >= b.m_i; }

    private:
        const ChunkedDeque* m_d = nullptr;
        size_t m_i = 0;
    };
    using iterator = const_iterator;

    size_t size() const { return m_size; }
    bool empty() const { return m_size == 0; }

    const T& operator[](size_t i) const {
        assert(i < m_size);
        const size_t g = m_head + i;
        return (*m_chunks[g >> ChunkBits])[g & kMask];
    }
    T& operator[](size_t i) {
        assert(i < m_size);
        const size_t g = m_head + i;
        return (*writable(g >> ChunkBits))[g & kMask];
    }
    const T& front() const { return (*this)[0]; }
    const T& back() const { return (*this)[m_size - 1]; }
    T& front() { return (*this)[0]; }
    T& back() { return (*this)[m_size - 1]; }

    const_iterator begin() const { return const_iterator(this, 0); }
    const_iterator end() const { return const_iterator(this, m_size); }
    const_iterator cbegin() const { return begin(); }
    const_iterator cend() const { return end(); }

    void push_back(T v) {
        const size_t g = m_head + m_size;
        if ((g >> ChunkBits) >= m_chunks.size()) {
            auto c = std::make_shared<Chunk>();
            c->reserve(kChunk);
            m_chunks.push_back(std::move(c));
        }
        writable(g >> ChunkBits)->push_back(std::move(v));
        ++m_size;
    }
    void pop_front() {
        assert(m_size > 0);
        ++m_head;
        --m_size;
        if (m_head == kChunk) { // first chunk fully consumed
            m_chunks.erase(m_chunks.begin());
            m_head = 0;
        }
        if (m_size == 0) clear();
    }
    void clear() {
        m_chunks.clear();
        m_head = m_size = 0;
    }

private:
    // Chunk that may be modified: duplicated first if another copy of the container shares it.
    // Safe across threads as long as copies are made from this container under the owner's lock:
    // use_count() == 1 then guarantees no other owner exists.
    Chunk* writable(size_t ci) {
        std::shared_ptr<Chunk>& c = m_chunks[ci];
        if (c.use_count() > 1) {
            auto n = std::make_shared<Chunk>();
            n->reserve(kChunk);
            *n = *c;
            c = std::move(n);
        }
        return c.get();
    }

    std::vector<std::shared_ptr<Chunk>> m_chunks;
    size_t m_head = 0; // index of the first element inside m_chunks[0]
    size_t m_size = 0;
};

} // namespace cpb
