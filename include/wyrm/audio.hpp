#pragma once

#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <memory>
#include <span>

#include <glm/vec3.hpp>

namespace wyrm::audio {

struct AudioDeviceConfig {
  bool headless = false;
  bool allowHeadlessFallback = true;
  std::uint32_t sampleRate = 48'000;
  std::uint32_t maxVoices = 128;
};

enum class AudioBus {
  Master,
  Sfx,
  Music,
};

struct SoundParams {
  float volume = 1.0f;
  float pitch = 1.0f;
  float pan = 0.0f;
  bool spatial = false;
  glm::vec3 position{0.0f};
  float minDistance = 1.0f;
  float maxDistance = 100.0f;
  float rolloff = 1.0f;
  bool loop = false;
};

using VoiceId = std::uint64_t;

class Sound;
class Music;
class AudioStream;

class AudioDevice final {
 public:
  explicit AudioDevice(AudioDeviceConfig config = {});
  ~AudioDevice();

  AudioDevice(AudioDevice&&) noexcept;
  AudioDevice& operator=(AudioDevice&&) noexcept;
  AudioDevice(const AudioDevice&) = delete;
  AudioDevice& operator=(const AudioDevice&) = delete;

  [[nodiscard]] bool isHeadless() const noexcept;
  [[nodiscard]] bool isUsingDevice() const noexcept;

  // Advances audio in no-device mode. Live devices progress on their audio thread.
  void update(double deltaSeconds);
  // Mixes interleaved stereo float PCM without a live device and advances
  // exactly the requested frames. The output must contain complete frames.
  void render(std::span<float> output);

  void setBusVolume(AudioBus bus, float volume);
  [[nodiscard]] float busVolume(AudioBus bus) const;
  void setMasterVolume(float volume) { setBusVolume(AudioBus::Master, volume); }
  void setSfxVolume(float volume) { setBusVolume(AudioBus::Sfx, volume); }
  void setMusicVolume(float volume) { setBusVolume(AudioBus::Music, volume); }

  void setListener(glm::vec3 position,
                   glm::vec3 forward = {0.0f, 0.0f, -1.0f},
                   glm::vec3 up = {0.0f, 1.0f, 0.0f});

  [[nodiscard]] VoiceId play(const Sound& sound, SoundParams params = {});
  void stop(VoiceId voice);
  void stopAll();
  [[nodiscard]] bool isPlaying(VoiceId voice) const;
  // Live controls ignore unknown IDs and use the same ranges as play().
  void setVolume(VoiceId voice, float volume);
  void setPitch(VoiceId voice, float pitch);
  // Moving a voice enables spatialization.
  void setPosition(VoiceId voice, glm::vec3 position);

 private:
  struct Impl;
  std::shared_ptr<Impl> impl_;

  friend class Sound;
  friend class Music;
  friend class AudioStream;
};

class Sound final {
 public:
  Sound(AudioDevice& device, const std::filesystem::path& path);
  ~Sound();

  Sound(Sound&&) noexcept;
  Sound& operator=(Sound&&) noexcept;
  Sound(const Sound&) = delete;
  Sound& operator=(const Sound&) = delete;

  [[nodiscard]] static Sound load(AudioDevice& device,
                                  const std::filesystem::path& path);

  [[nodiscard]] double duration() const noexcept;
  [[nodiscard]] const std::filesystem::path& path() const noexcept;

 private:
  struct Impl;
  std::unique_ptr<Impl> impl_;

  friend class AudioDevice;
};

class Music final {
 public:
  Music(AudioDevice& device, const std::filesystem::path& path);
  ~Music();

  Music(Music&&) noexcept;
  Music& operator=(Music&&) noexcept;
  Music(const Music&) = delete;
  Music& operator=(const Music&) = delete;

  [[nodiscard]] static Music load(AudioDevice& device,
                                  const std::filesystem::path& path);

  void play();
  void pause();
  void stop();
  void seek(double seconds);
  void setLooping(bool looping);
  void setVolume(float volume);

  [[nodiscard]] bool isPlaying() const;
  [[nodiscard]] double position() const;
  [[nodiscard]] double duration() const;
  [[nodiscard]] const std::filesystem::path& path() const noexcept;

 private:
  struct Impl;
  std::unique_ptr<Impl> impl_;
};

class AudioStream final {
 public:
  // Starts immediately, mixing interleaved float32 PCM with the declared
  // channel count and sample rate. The bounded ring holds capacityFrames.
  AudioStream(AudioDevice& device, std::uint32_t sampleRate,
              std::uint32_t channels, std::uint32_t capacityFrames = 8'192);
  ~AudioStream();

  AudioStream(AudioStream&&) noexcept;
  AudioStream& operator=(AudioStream&&) noexcept;
  AudioStream(const AudioStream&) = delete;
  AudioStream& operator=(const AudioStream&) = delete;

  // Single-producer writes return the number of complete frames accepted.
  [[nodiscard]] std::size_t write(std::span<const float> samples);

  void play();
  void pause();
  [[nodiscard]] bool isPlaying() const;
  void setVolume(float volume);
  // Used while nonspatial; restored when spatialization is disabled.
  void setPan(float pan);
  void setSpatialized(bool spatialized);
  [[nodiscard]] bool isSpatialized() const;
  void setDistanceRange(float minDistance, float maxDistance);
  void setRolloff(float rolloff);
  // Sets the position and enables spatialization.
  void setPosition(glm::vec3 position);

 private:
  struct Impl;
  std::unique_ptr<Impl> impl_;
};

}  // namespace wyrm::audio
