#include "audioBuffer.h"
#include <cassert>
#include <iostream>
#include <limits>

int main() {
  for (double drift : {-.0015, 0.0, .0015}) {
    AudioBuffer buffer(48000, 2400);
    std::vector<float> input(960), output(4800);
    double produced = 0, nextPacket = 10;
    unsigned padding = 0, maximum = 0, packet = 0, renderUnderruns = 0;
    bool signal = false;
    for (unsigned time = 0; time < 180000; time++) {
      if (padding < 48 && buffer.primed) renderUnderruns++;
      padding -= std::min(padding, 48u);
      while (time >= nextPacket) {
        for (unsigned i = 0; i < 480; i++) input[i * 2] = input[i * 2 + 1] = static_cast<float>(std::sin((produced + i) * .03) * .3);
        produced += 480;
        buffer.push(input.data(), 480);
        packet++;
        const double nominal = (packet + 1) * 10 / (1 + drift);
        nextPacket = std::max(nextPacket, nominal + (packet % 199 == 0 ? 15 : 0));
      }
      if (time % 5 != 0 || time % 2000 < 25) continue;
      const unsigned frames = 2400 - std::min(padding, 2400u);
      if (frames) {
        buffer.read(output.data(), frames, padding);
        padding += frames;
        for (unsigned i = 0; i < frames * 2; i++) { assert(std::isfinite(output[i])); assert(std::abs(output[i]) <= 1); signal |= std::abs(output[i]) > .01; }
      }
      maximum = std::max(maximum, static_cast<unsigned>(buffer.queued() + padding));
    }
    std::cout << "drift=" << drift << " underruns=" << buffer.underruns << " dropped=" << buffer.dropped << " maxBufferedMs=" << maximum / 48 << '\n';
    assert(signal);
    assert(buffer.underruns == 0);
    assert(buffer.dropped == 0);
    assert(renderUnderruns == 0);
    assert(maximum <= 5760);
  }
  AudioBuffer buffer(48000, 1440);
  std::vector<float> backlog(96000, .2f), output(2880);
  buffer.push(backlog.data(), 48000);
  assert(buffer.dropped > 0);
  assert(buffer.queued() == buffer.target);
  backlog[0] = std::numeric_limits<float>::quiet_NaN();
  backlog[1] = std::numeric_limits<float>::infinity();
  buffer.push(backlog.data(), 480);
  buffer.read(output.data(), 1440, 0);
  for (float value : output) assert(std::isfinite(value) && std::abs(value) <= 1);
  std::cout << "Audio buffer checks passed: clock drift, scheduling jitter, bounded latency, finite output.\n";
}
