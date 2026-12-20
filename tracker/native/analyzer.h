#pragma once
#include <algorithm>
#include <array>
#include <atomic>
#include <cmath>
#include <complex>
#include <cstdint>

struct Analyzer {
  static constexpr unsigned size = 2048, capacity = 8192, count = 64;
  std::array<std::atomic<float>, capacity * 2> samples{};
  std::atomic<uint64_t> written{0};
  std::array<std::complex<float>, size> left{}, right{};
  std::array<float, size> window{};
  std::array<float, count> bands{};
  std::array<float, 256> waveform{};
  uint64_t previous = 0;
  float rms = 0, peak = 0, windowSum = 0;

  Analyzer() {
    for (unsigned i = 0; i < size; i++) {
      window[i] = .5f - .5f * std::cos(6.28318530718f * i / (size - 1));
      windowSum += window[i];
    }
  }

  void push(const float* input, unsigned frames) {
    const auto head = written.load(std::memory_order_relaxed);
    for (unsigned i = 0; i < frames; i++) {
      const auto index = ((head + i) % capacity) * 2;
      samples[index].store(input[i * 2], std::memory_order_relaxed);
      samples[index + 1].store(input[i * 2 + 1], std::memory_order_relaxed);
    }
    written.store(head + frames, std::memory_order_release);
  }

  static void fft(std::array<std::complex<float>, size>& values) {
    for (unsigned i = 1, j = 0; i < size; i++) {
      unsigned bit = size >> 1;
      for (; j & bit; bit >>= 1) j ^= bit;
      j ^= bit;
      if (i < j) std::swap(values[i], values[j]);
    }
    for (unsigned length = 2; length <= size; length <<= 1) {
      const auto rotation = std::polar(1.0f, -6.28318530718f / length);
      for (unsigned start = 0; start < size; start += length) {
        std::complex<float> phase(1, 0);
        for (unsigned i = 0; i < length / 2; i++) {
          const auto a = values[start + i];
          const auto b = values[start + i + length / 2] * phase;
          values[start + i] = a + b;
          values[start + i + length / 2] = a - b;
          phase *= rotation;
        }
      }
    }
  }

  bool read(unsigned rate) {
    const auto head = written.load(std::memory_order_acquire);
    if (head == previous) return false;
    const unsigned valid = static_cast<unsigned>(std::min<uint64_t>(head, size));
    double leftSum = 0, rightSum = 0;
    peak = 0;
    for (unsigned i = 0; i < size; i++) {
      const auto index = ((head - size + i) % capacity) * 2;
      const float l = i < size - valid ? 0 : samples[index].load(std::memory_order_relaxed);
      const float r = i < size - valid ? 0 : samples[index + 1].load(std::memory_order_relaxed);
      left[i] = l; right[i] = r;
      leftSum += l * l; rightSum += r * r;
      peak = std::max(peak, std::max(std::abs(l), std::abs(r)));
    }
    if (written.load(std::memory_order_acquire) - head > capacity - size) return false;
    previous = head;
    rms = static_cast<float>(std::sqrt((leftSum + rightSum) / (size * 2)));
    const auto& channel = leftSum >= rightSum ? left : right;
    for (unsigned i = 0; i < waveform.size() / 2; i++) {
      float low = 0, high = 0;
      for (unsigned j = 0; j < 8; j++) {
        const float value = channel[size - 1024 + i * 8 + j].real();
        low = std::min(low, value); high = std::max(high, value);
      }
      waveform[i * 2] = low; waveform[i * 2 + 1] = high;
    }
    for (unsigned i = 0; i < size; i++) { left[i] *= window[i]; right[i] *= window[i]; }
    fft(left); fft(right);
    for (unsigned i = 0; i < count; i++) {
      const float low = 25 * std::pow(800.0f, static_cast<float>(i) / count);
      const float high = 25 * std::pow(800.0f, static_cast<float>(i + 1) / count);
      const unsigned first = std::max(1u, static_cast<unsigned>(std::ceil(low * size / rate)));
      const unsigned last = std::min(size / 2, static_cast<unsigned>(std::floor(high * size / rate)));
      float power = 0;
      for (unsigned bin = first; bin <= last; bin++) power = std::max(power, (std::norm(left[bin]) + std::norm(right[bin])) * .5f);
      if (first > last) {
        const float position = std::clamp(std::sqrt(low * high) * size / rate, 1.0f, static_cast<float>(size / 2 - 1));
        const auto bin = static_cast<unsigned>(position);
        const float a = (std::norm(left[bin]) + std::norm(right[bin])) * .5f;
        const float b = (std::norm(left[bin + 1]) + std::norm(right[bin + 1])) * .5f;
        power = a + (b - a) * (position - bin);
      }
      bands[i] = std::clamp(std::sqrt(power) * 2 / windowSum, 0.0f, 1.0f);
    }
    return true;
  }
};
