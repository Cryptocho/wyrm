#pragma once

#include <cstdint>
#include <filesystem>
#include <memory>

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
};

using VoiceId = std::uint64_t;

class Sound;
class Music;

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

 private:
  struct Impl;
  std::shared_ptr<Impl> impl_;

  friend class Sound;
  friend class Music;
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

}  // namespace wyrm::audio
