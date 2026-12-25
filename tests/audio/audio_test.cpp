#include <wyrm/audio.hpp>

#include <algorithm>
#include <array>
#include <atomic>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <limits>
#include <stdexcept>
#include <string>
#include <string_view>
#include <thread>
#include <utility>
#include <vector>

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

std::filesystem::path writeWaveFixture(
    const std::filesystem::path& path,
    std::uint32_t frameCount = 4'410) {
  constexpr std::uint32_t sampleRate = 22'050;
  constexpr std::uint16_t channels = 1;
  constexpr std::uint16_t bitsPerSample = 16;
  const std::uint32_t dataSize =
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

std::string pathToUtf8(const std::filesystem::path& path) {
  const auto value = path.u8string();
  return {reinterpret_cast<const char*>(value.data()), value.size()};
}

void testLoopControls(const std::filesystem::path& fixture) {
  using namespace wyrm::audio;
  AudioDevice device({.headless = true, .maxVoices = 1});
  device.setMusicVolume(0);
  const auto stale = device.play(Sound(device, fixture), {.loop = true});
  const auto loop = device.play(Sound(device, fixture), {.loop = true});
  device.setVolume(stale, 0);
  device.setPitch(stale, 2);
  device.update(5.0);
  expect(!device.isPlaying(stale) && device.isPlaying(loop),
         "loop did not survive prototype destruction and repeated wraps");

  // Count rising zero crossings in 100 ms of the 440 Hz fixture.
  const auto measure = [&] {
    device.update(0.01);
    std::array<float, 4'800 * 2> samples{};
    device.render(samples);
    float peak = 0;
    int cycles = 0;
    for (std::size_t i = 2; i < samples.size(); i += 2) {
      peak = std::max(peak, std::abs(samples[i]));
      if (samples[i - 2] <= 0 && samples[i] > 0) ++cycles;
    }
    return std::pair{peak, cycles};
  };
  const auto [peak, cycles] = measure();
  expect(peak > 0.1f && std::abs(cycles - 44) <= 1,
         "music bus or stale controls affected an SFX loop");
  device.setVolume(loop, 0.5f);
  device.setPitch(loop, 2);
  const auto [reduced, faster] = measure();
  expect(std::abs(reduced / peak - 0.5f) < 0.02f && std::abs(faster - 88) <= 1,
         "live volume or pitch did not change loop PCM");
  device.setSfxVolume(0);
  expect(measure().first < 1e-6f && device.isPlaying(loop),
         "SFX mute should silence but not stop loops");
  device.setSfxVolume(1);
  device.setVolume(loop, 2);
  expect(std::abs(measure().first - peak) < 0.01f, "voice gain was not clamped");

  const auto rejects = [](auto call) {
    try {
      call();
    } catch (const std::invalid_argument&) {
      return true;
    }
    return false;
  };
  for (float value : {-1.f, std::numeric_limits<float>::infinity(),
                      std::numeric_limits<float>::quiet_NaN()}) {
    expect(rejects([&] { device.setVolume(loop, value); }) &&
               rejects([&] { device.setPitch(loop, value); }),
           "invalid voice control was accepted");
  }
  expect(rejects([&] { device.setPitch(loop, 0); }), "zero pitch was accepted");
  device.stopAll();
  expect(!device.isPlaying(loop) && measure().first < 1e-6f,
         "stopAll left looping audio");
  const auto shot = device.play(Sound(device, fixture));
  expect(measure().first > 0.1f, "new voice was silent after stopAll");
  device.update(0.2);
  expect(!device.isPlaying(shot), "one-shot inherited looping");
}

void testHeadlessPlayback() {
  using namespace wyrm::audio;

  const auto uniquePart =
      std::chrono::steady_clock::now().time_since_epoch().count();
  auto fixtureName =
      std::filesystem::path("wyrm-audio-" + std::to_string(uniquePart));
  fixtureName += std::filesystem::path(u8"-音频.wav");
  auto longFixtureName =
      std::filesystem::path("wyrm-audio-stream-" + std::to_string(uniquePart));
  longFixtureName += std::filesystem::path(u8"-音频.wav");
  const auto fixturePath = std::filesystem::temp_directory_path() / fixtureName;
  const auto longFixturePath =
      std::filesystem::temp_directory_path() / longFixtureName;
  writeWaveFixture(fixturePath);
  writeWaveFixture(longFixturePath, 8 * 22'050);

  try {
    testLoopControls(fixturePath);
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
    device.setPosition(third, {3.0f, 0.0f, 0.0f});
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

    auto streamedMusic = Music::load(device, longFixturePath);
    expect(streamedMusic.duration() > 7.9 && streamedMusic.duration() < 8.1,
           "headless music stream duration was incorrect");
    streamedMusic.setLooping(true);
    streamedMusic.play();
    device.update(4.25);
    streamedMusic.seek(5.0);
    streamedMusic.play();
    device.update(0.25);
    expect(streamedMusic.isPlaying() &&
               std::abs(streamedMusic.position() - 5.25) < 0.05,
           "stream seek/play did not use the source sample rate");
    device.update(7.0);
    expect(streamedMusic.isPlaying() &&
               streamedMusic.position() > 4.0 &&
               streamedMusic.position() < 4.5,
           "headless streaming music starved while null-stepping across pages");

    device.stopAll();
    expect(!device.isPlaying(right), "stopAll left a sound voice playing");

    const auto staleVoice = device.play(sound);
    const auto retainedVoice = device.play(sound);
    const auto currentVoice = device.play(sound);
    expect(staleVoice != currentVoice && !device.isPlaying(staleVoice) &&
               device.isPlaying(retainedVoice) &&
               device.isPlaying(currentVoice),
           "voice stealing reused an earlier voice identifier");
    device.setPosition(staleVoice, {1.0f, 0.0f, 0.0f});
    device.setPosition(currentVoice, {2.0f, 0.0f, 0.0f});
    expect(device.isPlaying(currentVoice),
           "moving a stale voice identifier affected a current voice");

    AudioStream stream(device, 48'000, 2, 4);
    expect(stream.isPlaying(), "PCM stream did not start");
    stream.setPosition({1.0f, 0.0f, 0.0f});
    const std::array<float, 10> pcm = {
        0.1f, -0.1f, 0.2f, -0.2f, 0.3f,
        -0.3f, 0.4f, -0.4f, 0.5f, -0.5f};
    expect(stream.write(pcm) == 4 && stream.write(pcm) == 0,
           "PCM stream did not enforce its bounded frame capacity");
    bool partialFrameWasRejected = false;
    try {
      const std::array<float, 3> partialFrame = {0.1f, -0.1f, 0.2f};
      (void)stream.write(partialFrame);
    } catch (const std::invalid_argument&) {
      partialFrameWasRejected = true;
    }
    expect(partialFrameWasRejected,
           "PCM stream accepted an incomplete interleaved frame");

    device.update(0.002);
    expect(stream.isPlaying(),
           "PCM stream stopped when its input buffer underflowed");
    expect(stream.write(pcm) == 4,
           "PCM stream did not accept samples after an underflow");
    stream.setPosition({2.0f, 0.0f, 0.0f});
    device.update(0.002);
    stream.pause();
    expect(!stream.isPlaying(), "PCM stream pause did not stop playback");
    stream.play();
    expect(stream.isPlaying(), "PCM stream could not resume playback");

    AudioStream survivingStream = [&] {
      AudioDevice temporaryDevice({.headless = true});
      return AudioStream(temporaryDevice, 48'000, 1, 8);
    }();
    survivingStream.setPosition({0.0f, 1.0f, 0.0f});
    expect(survivingStream.isPlaying(),
           "PCM stream did not retain its audio device owner");
    survivingStream.pause();
    survivingStream.play();

    bool missingPathWasReported = false;
    auto missingPath = fixturePath;
    missingPath += ".missing";
    const auto missingPathText = pathToUtf8(missingPath);
    try {
      const Sound missing(device, missingPath);
      (void)missing;
    } catch (const std::runtime_error& error) {
      missingPathWasReported =
          std::string_view(error.what()).find(missingPathText) !=
          std::string_view::npos;
    }
    expect(missingPathWasReported,
           "failed sound loading did not report the offending file path");
  } catch (...) {
    std::filesystem::remove(fixturePath);
    std::filesystem::remove(longFixturePath);
    throw;
  }
  std::filesystem::remove(fixturePath);
  std::filesystem::remove(longFixturePath);
}

void testHeadlessRenderingAndStreamControls() {
  using namespace wyrm::audio;

  AudioDevice device({.headless = true});
  std::array<float, 3> incompleteOutput{};
  bool incompleteOutputWasRejected = false;
  try {
    device.render(incompleteOutput);
  } catch (const std::invalid_argument&) {
    incompleteOutputWasRejected = true;
  }
  expect(incompleteOutputWasRejected,
         "audio rendering accepted an incomplete stereo frame");

  constexpr std::size_t settledFrames = 2'048;
  AudioStream stereo(device, 48'000, 2, settledFrames);
  std::vector<float> stereoInput(settledFrames * 2);
  for (std::size_t frame = 0; frame < settledFrames; ++frame) {
    const auto leftMagnitude = static_cast<float>(frame % 31 + 1) * 0.002f;
    const auto rightMagnitude = static_cast<float>(frame % 23 + 1) * 0.003f;
    const auto sign = frame / 31 % 2 == 0 ? 1.0f : -1.0f;
    stereoInput[frame * 2] = sign * leftMagnitude;
    stereoInput[frame * 2 + 1] = -sign * rightMagnitude;
  }
  expect(stereo.write(stereoInput) == settledFrames,
         "stereo stream did not accept its PCM input");
  constexpr std::size_t renderPaddingFrames = 16;
  std::vector<float> directOutput((settledFrames + renderPaddingFrames) * 2);
  device.render(directOutput);
  std::size_t firstAudibleFrame = 0;
  while (firstAudibleFrame < settledFrames + renderPaddingFrames &&
         std::abs(directOutput[firstAudibleFrame * 2]) < 1.0e-6f &&
         std::abs(directOutput[firstAudibleFrame * 2 + 1]) < 1.0e-6f) {
    ++firstAudibleFrame;
  }
  expect(firstAudibleFrame < 16,
         "new stream did not produce PCM after a short startup delay");
  for (std::size_t frame = 0; frame < settledFrames; ++frame) {
    const auto outputFrame = firstAudibleFrame + frame;
    const auto leftGain =
        directOutput[outputFrame * 2] / stereoInput[frame * 2];
    const auto rightGain =
        directOutput[outputFrame * 2 + 1] / stereoInput[frame * 2 + 1];
    expect(leftGain > 0.9f && leftGain < 1.1f &&
               rightGain > 0.9f && rightGain < 1.1f &&
               std::abs(leftGain - rightGain) < 0.02f,
           "default nonspatial stereo PCM was not preserved in order");
  }

  stereo.pause();
  device.setSfxVolume(0.5f);
  AudioStream gained(device, 48'000, 2, settledFrames);
  gained.setVolume(0.5f);
  std::vector<float> gainInput(settledFrames * 2);
  for (std::size_t frame = 0; frame < settledFrames; ++frame) {
    gainInput[frame * 2] = 0.2f;
    gainInput[frame * 2 + 1] = -0.3f;
  }
  expect(gained.write(gainInput) == settledFrames,
         "gain test stream rejected PCM");
  std::vector<float> gainOutput((settledFrames + renderPaddingFrames) * 2);
  device.render(gainOutput);
  std::size_t settledGainFrames = 0;
  for (std::size_t frame = 0; frame < settledFrames + renderPaddingFrames;
       ++frame) {
    if (std::abs(gainOutput[frame * 2] - 0.05f) < 1.0e-4f &&
        std::abs(gainOutput[frame * 2 + 1] + 0.075f) < 1.0e-4f) {
      ++settledGainFrames;
    }
  }
  expect(settledGainFrames >= settledFrames * 95 / 100,
         "stream and SFX bus gain did not affect rendered PCM");
  gained.pause();
  device.setSfxVolume(1.0f);

  const auto renderMonoTail = [&device](AudioStream& stream, float sample) {
    constexpr std::size_t frameCount = 1'024;
    const std::vector<float> input(frameCount, sample);
    if (stream.write(input) != frameCount) {
      throw std::runtime_error("mono stream did not accept its PCM input");
    }
    std::vector<float> output(frameCount * 2);
    device.render(output);
    return std::array<float, 2>{output[output.size() - 2], output.back()};
  };

  AudioStream panned(device, 48'000, 1, settledFrames);
  panned.setPan(1.0f);
  const auto pannedOutput = renderMonoTail(panned, 0.1f);
  expect(std::abs(pannedOutput[0]) < 1.0e-4f && pannedOutput[1] > 0.09f,
         "nonspatial stream pan did not affect rendered PCM");

  panned.setPosition({0.0f, 0.0f, -1.0f});
  expect(panned.isSpatialized(),
         "setting a stream position did not enable spatialization");
  const auto spatialOutput = renderMonoTail(panned, 0.1f);
  expect(spatialOutput[0] > 0.04f && spatialOutput[1] > 0.04f &&
             std::abs(spatialOutput[0] - spatialOutput[1]) < 1.0e-4f,
         "spatialization was still double-panned by the stream pan setting");
  panned.setSpatialized(false);
  expect(!panned.isSpatialized(),
         "stream spatialization did not disable on request");
  const auto restoredPanOutput = renderMonoTail(panned, 0.1f);
  expect(std::abs(restoredPanOutput[0]) < 1.0e-4f &&
             restoredPanOutput[1] > 0.09f,
         "disabling spatialization did not restore the stream pan");
  panned.pause();

  AudioStream attenuated(device, 48'000, 1, settledFrames);
  attenuated.setDistanceRange(2.0f, 4.0f);
  attenuated.setRolloff(1.0f);
  attenuated.setPosition({0.0f, 0.0f, -2.0f});
  const auto nearOutput = renderMonoTail(attenuated, 0.1f);
  attenuated.setPosition({0.0f, 0.0f, -4.0f});
  const auto farOutput = renderMonoTail(attenuated, 0.1f);
  attenuated.setPosition({0.0f, 0.0f, -8.0f});
  const auto beyondMaxOutput = renderMonoTail(attenuated, 0.1f);
  const auto amplitude = [](const auto& samples) {
    return std::abs(samples[0]) + std::abs(samples[1]);
  };
  expect(amplitude(farOutput) < amplitude(nearOutput) * 0.6f,
         "spatial distance did not attenuate rendered PCM");
  expect(std::abs(amplitude(beyondMaxOutput) - amplitude(farOutput)) <
             amplitude(farOutput) * 0.1f,
         "non-default maximum distance did not clamp attenuation");
  attenuated.setRolloff(0.0f);
  const auto noRolloffOutput = renderMonoTail(attenuated, 0.1f);
  expect(std::abs(amplitude(noRolloffOutput) - amplitude(nearOutput)) <
             amplitude(nearOutput) * 0.1f,
         "stream rolloff did not control rendered distance attenuation");
  attenuated.pause();

  AudioStream underrun(device, 48'000, 1, 4);
  const std::array<float, 4> buffered = {0.25f, 0.25f, 0.25f, 0.25f};
  expect(underrun.write(buffered) == buffered.size(),
         "underrun test stream did not accept its initial PCM");
  std::array<float, 2'048> bufferedOutput{};
  device.render(bufferedOutput);
  const auto hasSignal = [](const auto& samples) {
    return std::any_of(samples.begin(), samples.end(),
                       [](float sample) { return std::abs(sample) > 0.1f; });
  };
  expect(hasSignal(bufferedOutput),
         "headless renderer did not output buffered stream PCM");
  std::array<float, 2'048> silence{};
  device.render(silence);
  expect(std::all_of(silence.begin(), silence.end(),
                     [](float sample) { return std::abs(sample) < 1.0e-6f; }) &&
             underrun.isPlaying(),
         "stream underrun was not silent while playback remained active");
  expect(underrun.write(buffered) == buffered.size(),
         "stream did not accept PCM after an underrun");
  std::array<float, 2'048> resumedOutput{};
  device.render(resumedOutput);
  expect(hasSignal(resumedOutput),
         "stream did not resume audible output after an underrun");
}

void testVoiceSpatializationSwitch() {
  using namespace wyrm::audio;

  const auto uniquePart =
      std::chrono::steady_clock::now().time_since_epoch().count();
  const auto fixturePath = std::filesystem::temp_directory_path() /
                           ("wyrm-audio-spatial-switch-" +
                            std::to_string(uniquePart) + ".wav");
  writeWaveFixture(fixturePath);
  try {
    AudioDevice device({.headless = true});
    const auto sound = Sound::load(device, fixturePath);
    constexpr std::size_t frameCount = 4'096;
    constexpr std::size_t ignoredStartupFrames = 128;
    const auto renderLevels = [&device](VoiceId voice) {
      std::array<float, frameCount * 2> output{};
      device.render(output);
      std::array<double, 2> levels{};
      for (std::size_t frame = ignoredStartupFrames; frame < frameCount;
           ++frame) {
        levels[0] += std::abs(output[frame * 2]);
        levels[1] += std::abs(output[frame * 2 + 1]);
      }
      const auto measuredFrames = frameCount - ignoredStartupFrames;
      levels[0] /= measuredFrames;
      levels[1] /= measuredFrames;
      expect(device.isPlaying(voice), "voice ended before spatial switch check");
      return levels;
    };
    const SoundParams spatialParams{
        .spatial = true,
        .position = {0.0f, 0.0f, -8.0f},
        .minDistance = 2.0f,
        .maxDistance = 4.0f,
        .rolloff = 1.0f,
    };
    const auto spatialVoice = device.play(sound, spatialParams);
    const auto spatialLevels = renderLevels(spatialVoice);
    device.stop(spatialVoice);

    const auto switchedVoice = device.play(
        sound, {.pan = -0.75f,
                .minDistance = 2.0f,
                .maxDistance = 4.0f,
                .rolloff = 1.0f});
    device.setPosition(switchedVoice, {0.0f, 0.0f, -8.0f});
    const auto switchedLevels = renderLevels(switchedVoice);
    expect(spatialLevels[0] > 1.0e-4 && spatialLevels[1] > 1.0e-4 &&
               std::abs(switchedLevels[0] - spatialLevels[0]) <
                   spatialLevels[0] * 0.02 &&
               std::abs(switchedLevels[1] - spatialLevels[1]) <
                   spatialLevels[1] * 0.02,
           "voice spatialization switch retained pan or lost distance settings");
  } catch (...) {
    std::filesystem::remove(fixturePath);
    throw;
  }
  std::filesystem::remove(fixturePath);
}

void testConcurrentStreamPanControls() {
  using namespace wyrm::audio;

  AudioDevice device({.headless = true});
  AudioStream stream(device, 48'000, 1, 8'192);
  const std::vector<float> input(8'192, 0.1f);
  expect(stream.write(input) == input.size(),
         "concurrent control stream rejected its PCM");
  std::array<float, 512> warmup{};
  device.render(warmup);

  std::atomic<bool> mixerStarted{false};
  std::atomic<bool> stopMixer{false};
  std::thread mixer([&] {
    std::array<float, 512> output{};
    mixerStarted.store(true, std::memory_order_release);
    do {
      device.render(output);
    } while (!stopMixer.load(std::memory_order_acquire));
  });
  while (!mixerStarted.load(std::memory_order_acquire)) {
    std::this_thread::yield();
  }
  for (int update = 0; update < 20'000; ++update) {
    const auto pan = static_cast<float>(update % 201 - 100) / 100.0f;
    stream.setPan(pan);
    stream.setSpatialized(update % 2 == 0);
  }
  stopMixer.store(true, std::memory_order_release);
  mixer.join();
  stream.pause();
}

void testNoBackendFallback() {
  using namespace wyrm::audio;

  // Invoke only from an isolated build with all real miniaudio backends disabled.
  bool fallbackWasRejected = false;
  try {
    AudioDevice device({.allowHeadlessFallback = false});
    (void)device;
  } catch (const std::runtime_error&) {
    fallbackWasRejected = true;
  }
  expect(fallbackWasRejected,
         "audio initialization did not fail when headless fallback was disabled");

  const auto uniquePart =
      std::chrono::steady_clock::now().time_since_epoch().count();
  const auto fixturePath = std::filesystem::temp_directory_path() /
                           ("wyrm-audio-fallback-" +
                            std::to_string(uniquePart) + ".wav");
  writeWaveFixture(fixturePath);
  try {
    AudioDevice device({.allowHeadlessFallback = true});
    expect(device.isHeadless() && !device.isUsingDevice(),
           "device failure did not produce an explicit headless fallback");
    auto music = Music::load(device, fixturePath);
    music.play();
    device.update(0.05);
    expect(music.position() > 0.03,
           "automatic headless fallback did not simulate playback time");
  } catch (...) {
    std::filesystem::remove(fixturePath);
    throw;
  }
  std::filesystem::remove(fixturePath);
}

}  // namespace

int main(int argc, char** argv) {
  try {
    if (argc == 1) {
      testHeadlessPlayback();
      testHeadlessRenderingAndStreamControls();
      testVoiceSpatializationSwitch();
      testConcurrentStreamPanControls();
    } else if (argc == 2 &&
               std::string_view(argv[1]) == "--no-backend-fallback") {
      testNoBackendFallback();
    } else {
      throw std::invalid_argument(
          "usage: wyrm_audio_test [--no-backend-fallback]");
    }
    std::cout << "audio tests passed\n";
    return 0;
  } catch (const std::exception& error) {
    std::cerr << "audio tests failed: " << error.what() << '\n';
    return 1;
  }
}
