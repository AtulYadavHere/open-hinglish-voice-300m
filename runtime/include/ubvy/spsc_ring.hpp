#ifndef UBVY_SPSC_RING_HPP
#define UBVY_SPSC_RING_HPP

#include <algorithm>
#include <array>
#include <atomic>
#include <cstddef>
#include <cstdint>
#include <cstring>

namespace ubvy {

// Exact pre-allocated ring capacities at 16 kHz s16le (2 bytes/sample):
//   RX ring = 960 KB = 983,040 bytes = 491,520 samples (~30.72 s)
//   TX ring = 256 KB = 262,144 bytes = 131,072 samples (~8.19 s)
inline constexpr size_t kRxRingBytes = 960u * 1024u;
inline constexpr size_t kTxRingBytes = 256u * 1024u;
inline constexpr size_t kRxRingSamples = kRxRingBytes / sizeof(int16_t);
inline constexpr size_t kTxRingSamples = kTxRingBytes / sizeof(int16_t);

// Lock-free Single-Producer Single-Consumer ring buffer.
// Zero dynamic allocation, zero mutexes, cache-line separated indices.
template <typename T, size_t Capacity>
class SPSCRingBuffer {
 public:
  static_assert(Capacity >= 2, "Ring capacity must be >= 2");
  static constexpr size_t kCapacity = Capacity;
  static constexpr size_t kByteSize = Capacity * sizeof(T);

  SPSCRingBuffer() = default;
  SPSCRingBuffer(const SPSCRingBuffer&) = delete;
  SPSCRingBuffer& operator=(const SPSCRingBuffer&) = delete;

  size_t capacity() const noexcept { return Capacity - 1; }

  size_t available_read() const noexcept {
    const size_t w = write_idx_.load(std::memory_order_acquire);
    const size_t r = read_idx_.load(std::memory_order_relaxed);
    return (w >= r) ? (w - r) : (Capacity - r + w);
  }

  size_t available_write() const noexcept {
    return (Capacity - 1) - available_read_producer();
  }

  size_t push(const T* data, size_t count) noexcept {
    const size_t avail = available_write();
    const size_t n = std::min(count, avail);
    if (n == 0) return 0;

    size_t w = write_idx_.load(std::memory_order_relaxed);
    const size_t first = std::min(n, Capacity - w);
    std::memcpy(&buf_[w], data, first * sizeof(T));
    if (n > first) {
      std::memcpy(&buf_[0], data + first, (n - first) * sizeof(T));
    }
    size_t next_w = w + n;
    if (next_w >= Capacity) next_w -= Capacity;
    write_idx_.store(next_w, std::memory_order_release);
    return n;
  }

  size_t pop(T* out, size_t count) noexcept {
    const size_t avail = available_read();
    const size_t n = std::min(count, avail);
    if (n == 0) return 0;

    size_t r = read_idx_.load(std::memory_order_relaxed);
    const size_t first = std::min(n, Capacity - r);
    std::memcpy(out, &buf_[r], first * sizeof(T));
    if (n > first) {
      std::memcpy(out + first, &buf_[0], (n - first) * sizeof(T));
    }
    size_t next_r = r + n;
    if (next_r >= Capacity) next_r -= Capacity;
    read_idx_.store(next_r, std::memory_order_release);
    return n;
  }

  // Consumer-side flush (TX Core 0 on barge-in): retains `keep_fade_samples` with linear ramp to zero
  // and atomically advances read cursor across remaining queued audio.
  size_t barge_in_fade_and_flush(T* fade_out_buf, size_t keep_fade_samples) noexcept {
    const size_t avail = available_read();
    const size_t n_fade = std::min(avail, keep_fade_samples);
    if (n_fade > 0 && fade_out_buf != nullptr) {
      pop(fade_out_buf, n_fade);
      for (size_t i = 0; i < n_fade; ++i) {
        const float gain = 1.0f - (static_cast<float>(i + 1) / static_cast<float>(n_fade));
        fade_out_buf[i] = static_cast<T>(static_cast<float>(fade_out_buf[i]) * gain);
      }
    }
    const size_t w = write_idx_.load(std::memory_order_acquire);
    const size_t r = read_idx_.load(std::memory_order_relaxed);
    const size_t flushed = (w >= r) ? (w - r) : (Capacity - r + w);
    read_idx_.store(w, std::memory_order_release);
    return flushed;
  }

  void clear_consumer() noexcept {
    read_idx_.store(write_idx_.load(std::memory_order_acquire), std::memory_order_release);
  }

 private:
  size_t available_read_producer() const noexcept {
    const size_t w = write_idx_.load(std::memory_order_relaxed);
    const size_t r = read_idx_.load(std::memory_order_acquire);
    return (w >= r) ? (w - r) : (Capacity - r + w);
  }

  alignas(64) std::atomic<size_t> write_idx_{0};
  alignas(64) std::atomic<size_t> read_idx_{0};
  alignas(64) std::array<T, Capacity> buf_{};
};

using RxRingBuffer = SPSCRingBuffer<int16_t, kRxRingSamples>;
using TxRingBuffer = SPSCRingBuffer<int16_t, kTxRingSamples>;

}  // namespace ubvy

#endif  // UBVY_SPSC_RING_HPP
