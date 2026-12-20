#pragma once
#include <algorithm>
#include <cmath>
#include <cstddef>
#include <vector>

struct AudioBuffer {
  std::vector<float> samples;
  size_t head = 0, tail = 0;
  unsigned rate, target;
  double fraction = 0, average;
  float gain = 0;
  bool primed = false;
  unsigned long long dropped = 0, underruns = 0;

  AudioBuffer(unsigned sampleRate, unsigned renderFrames) : samples(sampleRate * 4, 0), rate(sampleRate), target(renderFrames + sampleRate * 3 / 100), average(target) {}

  size_t queued() const { return tail - head; }

  void push(const float* input, unsigned frames) {
    const size_t capacity = samples.size() / 2;
    for (unsigned i = 0; i < frames; i++) {
      if (queued() >= capacity - 1) { head++; dropped++; }
      for (unsigned channel = 0; channel < 2; channel++) {
        const float value = input[i * 2 + channel];
        samples[(tail % capacity) * 2 + channel] = std::isfinite(value) ? std::clamp(value, -1.0f, 1.0f) : 0;
      }
      tail++;
    }
    if (queued() > std::max<size_t>(rate / 8, target * 2)) {
      const size_t skip = queued() - target;
      head += skip;
      dropped += skip;
      fraction = 0;
      gain = 0;
      primed = false;
      average = target;
    }
  }

  void read(float* output, unsigned frames, unsigned padding) {
    const size_t capacity = samples.size() / 2;
    if (!primed && queued() + padding >= target && queued() > frames + 1) primed = true;
    average += (static_cast<double>(queued() + padding) - average) * .03;
    const double step = std::clamp(1.0 + (average - target) / rate * .15, .995, 1.005);
    const float ramp = 200.0f / rate;
    for (unsigned i = 0; i < frames; i++) {
      const bool ready = primed && queued() > 1;
      const float desired = ready && queued() > rate / 200 + 1 ? 1.0f : 0.0f;
      gain += std::clamp(desired - gain, -ramp, ramp);
      for (unsigned channel = 0; channel < 2; channel++) {
        output[i * 2 + channel] = ready ? static_cast<float>((samples[(head % capacity) * 2 + channel] * (1.0 - fraction) + samples[((head + 1) % capacity) * 2 + channel] * fraction) * gain) : 0;
      }
      if (ready) {
        fraction += step;
        const size_t consumed = static_cast<size_t>(fraction);
        head += std::min(consumed, queued() - 1);
        fraction -= consumed;
      } else if (primed) {
        underruns++;
        primed = false;
        fraction = 0;
        gain = 0;
        average = target;
      }
    }
  }
};
