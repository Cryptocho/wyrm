#include <wyrm/audio.hpp>

#include <chrono>
#include <cmath>
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <stdexcept>
#include <string>
#include <string_view>

namespace {

void expect(bool condition, const char* message) {
  if (!condition) {
    throw std::runtime_error(message);
  }
}

void writeU16(std::ostream& output, std::uint16_t value) {
  output.put(static_cast<char>(value & 0xff));
  output.put(static_cast<char>((value >> 8) & 0xff));
}

void writeU32(std::ostream& output, std::uint32_t value) {
  output.put(static_cast<char>(value & 0xff));
  output.put(static_cast<char>((value >> 8) & 0xff));
  output.put(static_cast<char>((value >> 16) & 0xff));
  output.put(static_cast<char>((value >> 24) & 0xff));
}

std::filesystem::path writeWaveFixture(const std::filesystem::path& path) {
  constexpr std::uint32_t sampleRate = 22'050;
  constexpr std::uint16_t channels = 1;
  constexpr std::uint16_t bitsPerSample = 16;
  constexpr std::uint32_t frameCount = 4'410;
  constexpr std::uint32_t dataSize =
      frameCount * channels * (bitsPerSample / 8);

  std::ofstream output(path, std::ios::binary);
  if (!output) {
    throw std::runtime_error("could not create the audio WAV fixture");
  }
  output.write("RIFF", 4);
  writeU32(output, 36 + dataSize);
  output.write("WAVE", 4);
  output.write("fmt ", 4);
  writeU32(output, 16);
  writeU16(output, 1);
  writeU16(output, channels);
  writeU32(output, sampleRate);
  writeU32(output, sampleRate * channels * (bitsPerSample / 8));
  writeU16(output, channels * (bitsPerSample / 8));
  writeU16(output, bitsPerSample);
  output.write("data", 4);
  writeU32(output, dataSize);
  for (std::uint32_t frame = 0; frame < frameCount; ++frame) {
    const auto time = static_cast<double>(frame) / sampleRate;
    const auto sample = static_cast<std::int16_t>(
        std::sin(time * 2.0 * 3.14159265358979323846 * 440.0) * 8'000.0);
    writeU16(output, static_cast<std::uint16_t>(sample));
  }
  if (!output) {
    throw std::runtime_error("could not write the audio WAV fixture");
  }
  return path;
}

void testHeadlessPlayback() {
  using namespace wyrm::audio;

  const auto uniquePart =
      std::chrono::steady_clock::now().time_since_epoch().count();
  const auto fixturePath = std::filesystem::temp_directory_path() /
                           ("wyrm-audio-" + std::to_string(uniquePart) +
                            ".wav");
  writeWaveFixture(fixturePath);

  try {
    AudioDevice device({.headless = true, .maxVoices = 2});
    expect(device.isHeadless(),
           "explicit headless audio did not use no-device mode");
    expect(!device.isUsingDevice(),
           "headless audio unexpectedly opened a device");

    const auto sound = Sound::load(device, fixturePath);
    expect(sound.path() == fixturePath, "sound did not retain its source path");
    expect(sound.duration() > 0.19 && sound.duration() < 0.21,
           "preloaded WAV duration was incorrect");

    device.setMasterVolume(0.8f);
    device.setSfxVolume(0.6f);
    device.setMusicVolume(0.4f);
    expect(std::abs(device.busVolume(AudioBus::Master) - 0.8f) < 1.0e-5f &&
               std::abs(device.busVolume(AudioBus::Sfx) - 0.6f) < 1.0e-5f &&
               std::abs(device.busVolume(AudioBus::Music) - 0.4f) < 1.0e-5f,
           "audio gain buses did not retain their configured volumes");

    const auto left = device.play(
        sound, {.volume = 0.7f, .pitch = 1.0f, .pan = -0.75f});
    const auto right = device.play(
        sound, {.volume = 0.7f, .pitch = 1.25f, .pan = 0.75f});
    expect(left != right && device.isPlaying(left) && device.isPlaying(right),
           "multiple simultaneous sound voices were not created");

    const auto third = device.play(
        sound, {.volume = 1.0f,
                .pitch = 1.0f,
                .pan = 0.0f,
                .spatial = true,
                .position = {2.0f, 0.0f, 0.0f},
                .minDistance = 0.5f,
                .maxDistance = 20.0f,
                .rolloff = 1.0f});
    expect(!device.isPlaying(left) && device.isPlaying(right) &&
               device.isPlaying(third),
           "voice limit did not steal the oldest voice");
    device.setListener({0.0f, 0.0f, 0.0f});
    device.update(0.02);
    expect(device.isPlaying(third),
           "headless simulation advanced an active sound too early");
    device.stop(third);
    expect(!device.isPlaying(third), "stopping a sound voice did not work");

    auto music = Music::load(device, fixturePath);
    music.setLooping(true);
    music.setVolume(0.5f);
    music.play();
    expect(music.isPlaying(), "music did not start");
    device.update(0.03);
    expect(music.position() > 0.01,
           "explicit headless update did not advance music playback");
    music.seek(0.05);
    expect(std::abs(music.position() - 0.05) < 0.02,
           "music seek did not reach its requested position");
    music.pause();
    expect(!music.isPlaying(), "music pause did not stop playback");
    music.play();
    expect(music.isPlaying(), "paused music did not resume");
    music.stop();
    expect(!music.isPlaying() && music.position() < 0.02,
           "music stop did not stop and rewind the stream");

    music.setLooping(true);
    music.play();
    device.update(2.5);
    const auto loopPosition = music.position();
    expect(music.isPlaying() && loopPosition > 0.07 && loopPosition < 0.13,
           "headless music did not advance through multiple loops");

    music.setLooping(false);
    music.stop();
    music.play();
    device.update(2.5);
    expect(!music.isPlaying(),
           "headless non-looping music did not finish after elapsed simulation time");

    device.stopAll();
    expect(!device.isPlaying(right), "stopAll left a sound voice playing");

    bool missingPathWasReported = false;
    const auto missingPath = fixturePath.string() + ".missing";
    try {
      const Sound missing(device, missingPath);
      (void)missing;
    } catch (const std::runtime_error& error) {
      missingPathWasReported =
          std::string_view(error.what()).find(missingPath) !=
          std::string_view::npos;
    }
    expect(missingPathWasReported,
           "failed sound loading did not report the offending file path");
  } catch (...) {
    std::filesystem::remove(fixturePath);
    throw;
  }
  std::filesystem::remove(fixturePath);
}

}  // namespace

int main() {
  try {
    testHeadlessPlayback();
    std::cout << "audio tests passed\n";
    return 0;
  } catch (const std::exception& error) {
    std::cerr << "audio tests failed: " << error.what() << '\n';
    return 1;
  }
}
