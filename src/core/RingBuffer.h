#pragma once

#include <algorithm>
#include <atomic>
#include <cstddef>
#include <cstring>
#include <vector>

namespace oopz {

// Lock-free Single-Producer Single-Consumer ring buffer for float audio samples.
class SpscFloatRingBuffer {
public:
    explicit SpscFloatRingBuffer(size_t capacitySamples = 48000 * 2 * 2) {
        size_t cap = 1;
        while (cap < capacitySamples) {
            cap <<= 1;
        }
        buffer_.assign(cap, 0.0f);
        mask_ = cap - 1;
    }

    void Clear() {
        readIdx_.store(0, std::memory_order_relaxed);
        writeIdx_.store(0, std::memory_order_relaxed);
    }

    size_t Capacity() const { return buffer_.size(); }

    size_t AvailableRead() const {
        const size_t w = writeIdx_.load(std::memory_order_acquire);
        const size_t r = readIdx_.load(std::memory_order_relaxed);
        return w - r;
    }

    size_t AvailableWrite() const {
        return buffer_.size() - AvailableRead();
    }

    size_t Write(const float* data, size_t count) {
        const size_t avail = AvailableWrite();
        const size_t toWrite = std::min(count, avail);
        if (toWrite == 0) return 0;

        const size_t w = writeIdx_.load(std::memory_order_relaxed);
        const size_t firstPos = w & mask_;
        const size_t firstPart = std::min(toWrite, buffer_.size() - firstPos);
        std::memcpy(&buffer_[firstPos], data, firstPart * sizeof(float));
        if (toWrite > firstPart) {
            std::memcpy(&buffer_[0], data + firstPart, (toWrite - firstPart) * sizeof(float));
        }
        writeIdx_.store(w + toWrite, std::memory_order_release);
        return toWrite;
    }

    // Overwrites oldest samples if full (preferring latest real-time audio).
    void WriteDropOldest(const float* data, size_t count) {
        if (count >= buffer_.size()) {
            data += (count - buffer_.size());
            count = buffer_.size();
        }
        const size_t avail = AvailableWrite();
        if (count > avail) {
            const size_t drop = count - avail;
            const size_t r = readIdx_.load(std::memory_order_acquire);
            readIdx_.store(r + drop, std::memory_order_release);
        }
        Write(data, count);
    }

    size_t Read(float* out, size_t count) {
        const size_t avail = AvailableRead();
        const size_t toRead = std::min(count, avail);
        if (toRead == 0) return 0;

        const size_t r = readIdx_.load(std::memory_order_relaxed);
        const size_t firstPos = r & mask_;
        const size_t firstPart = std::min(toRead, buffer_.size() - firstPos);
        std::memcpy(out, &buffer_[firstPos], firstPart * sizeof(float));
        if (toRead > firstPart) {
            std::memcpy(out + firstPart, &buffer_[0], (toRead - firstPart) * sizeof(float));
        }
        readIdx_.store(r + toRead, std::memory_order_release);
        return toRead;
    }

private:
    std::vector<float> buffer_;
    size_t mask_ = 0;
    alignas(64) std::atomic<size_t> readIdx_{0};
    alignas(64) std::atomic<size_t> writeIdx_{0};
};

} // namespace oopz
