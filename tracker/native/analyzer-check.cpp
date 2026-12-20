#include "analyzer.h"
#include <cassert>
#include <chrono>
#include <cstdlib>
#include <iostream>
#include <vector>

int main() {
  _set_error_mode(_OUT_TO_STDERR);
  _set_abort_behavior(0, _WRITE_ABORT_MSG | _CALL_REPORTFAULT);
  Analyzer analyzer;
  std::vector<float> samples(Analyzer::size * 2);
  for (float frequency : {80.0f, 1000.0f, 8000.0f}) {
    for (unsigned i = 0; i < Analyzer::size; i++) samples[i * 2] = samples[i * 2 + 1] = std::sin(6.28318530718f * frequency * i / 48000) * .1f;
    const auto original = samples;
    analyzer.push(samples.data(), Analyzer::size);
    assert(analyzer.read(48000));
    assert(samples == original);
    const auto index = std::max_element(analyzer.bands.begin(), analyzer.bands.end()) - analyzer.bands.begin();
    const auto expected = std::log(frequency / 25) / std::log(800) * Analyzer::count;
    assert(std::abs(index - expected) < 5);
    assert(analyzer.bands[index] > .05f);
    assert(std::abs(analyzer.rms - .07071f) < .003f);
    assert(analyzer.peak > .08f);
  }
  for (unsigned i = 0; i < Analyzer::size; i++) samples[i * 2 + 1] = -samples[i * 2];
  analyzer.push(samples.data(), Analyzer::size);
  analyzer.read(48000);
  assert(*std::max_element(analyzer.bands.begin(), analyzer.bands.end()) > .05f);
  for (unsigned i = 0; i < Analyzer::size; i++) samples[i * 2] = 0;
  analyzer.push(samples.data(), Analyzer::size);
  analyzer.read(48000);
  assert(*std::max_element(analyzer.bands.begin(), analyzer.bands.end()) > .035f);
  assert(*std::min_element(analyzer.waveform.begin(), analyzer.waveform.end()) < -.08f);
  assert(*std::max_element(analyzer.waveform.begin(), analyzer.waveform.end()) > .08f);
  std::fill(samples.begin(), samples.end(), 0.0f);
  analyzer.push(samples.data(), Analyzer::size);
  analyzer.read(48000);
  assert(analyzer.rms == 0 && analyzer.peak == 0);
  for (float value : analyzer.bands) assert(value == 0);
  for (float value : analyzer.waveform) assert(value == 0);
  const auto start = std::chrono::steady_clock::now();
  for (unsigned i = 0; i < 1000; i++) { analyzer.push(samples.data(), 480); analyzer.read(48000); }
  const auto duration = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - start).count() / 1000;
  std::cout << "Analyzer passed: stereo tones, opposite phase, right-only audio, waveform, silence, unchanged audio. Analysis time " << duration << " ms/frame.\n";
}
