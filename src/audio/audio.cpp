#include <miniaudio.h>
#include <extras/miniaudio_libvorbis.h>

#include <wyrm/audio.hpp>

#include <algorithm>
#include <array>
#include <atomic>
#include <cctype>
#include <cmath>
#include <cstddef>
#include <cstring>
#include <limits>
#include <memory>
#include <stdexcept>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include <glm/geometric.hpp>

namespace wyrm::audio {
namespace {

[[nodiscard]] bool isVorbisPath(const char* filePath) {
  const std::string_view value(filePath);
  const auto separator = value.find_last_of("/\\");
  const auto dot = value.find_last_of('.');
  if (dot == std::string_view::npos ||
      (separator != std::string_view::npos && dot < separator)) {
    return false;
  }
  std::string extension(value.substr(dot));
  std::transform(extension.begin(), extension.end(), extension.begin(),
                 [](unsigned char character) {
                   return static_cast<char>(std::tolower(character));
                 });
  return extension == ".ogg" || extension == ".oga";
}

ma_result initVorbisBackend(
    void*, ma_read_proc onRead, ma_seek_proc onSeek, ma_tell_proc onTell,
    void* readSeekTellUserData, const ma_decoding_backend_config* config,
    const ma_allocation_callbacks* allocationCallbacks,
    ma_data_source** backend) {
  if (backend == nullptr) {
    return MA_INVALID_ARGS;
  }
  *backend = nullptr;
  auto* vorbis = static_cast<ma_libvorbis*>(
      ma_malloc(sizeof(ma_libvorbis), allocationCallbacks));
  if (vorbis == nullptr) {
    return MA_OUT_OF_MEMORY;
  }
  const auto result = ma_libvorbis_init(onRead, onSeek, onTell,
                                        readSeekTellUserData, config,
                                        allocationCallbacks, vorbis);
  if (result != MA_SUCCESS) {
    ma_libvorbis_uninit(vorbis, allocationCallbacks);
    ma_free(vorbis, allocationCallbacks);
    return result;
  }
  *backend = static_cast<ma_data_source*>(vorbis);
  return MA_SUCCESS;
}

ma_result initVorbisFileBackend(
    void*, const char* filePath, const ma_decoding_backend_config* config,
    const ma_allocation_callbacks* allocationCallbacks,
    ma_data_source** backend) {
  if (filePath == nullptr || backend == nullptr) {
    return MA_INVALID_ARGS;
  }
  if (!isVorbisPath(filePath)) {
    return MA_NO_BACKEND;
  }
  *backend = nullptr;
  auto* vorbis = static_cast<ma_libvorbis*>(
      ma_malloc(sizeof(ma_libvorbis), allocationCallbacks));
  if (vorbis == nullptr) {
    return MA_OUT_OF_MEMORY;
  }
  const auto result = ma_libvorbis_init_file(
      filePath, config, allocationCallbacks, vorbis);
  if (result != MA_SUCCESS) {
    ma_libvorbis_uninit(vorbis, allocationCallbacks);
    ma_free(vorbis, allocationCallbacks);
    return result;
  }
  *backend = static_cast<ma_data_source*>(vorbis);
  return MA_SUCCESS;
}

void uninitVorbisBackend(void*, ma_data_source* backend,
                         const ma_allocation_callbacks* allocationCallbacks) {
  auto* vorbis = static_cast<ma_libvorbis*>(backend);
  if (vorbis != nullptr) {
    ma_libvorbis_uninit(vorbis, allocationCallbacks);
    ma_free(vorbis, allocationCallbacks);
  }
}

ma_decoding_backend_vtable gVorbisBackend = {
    initVorbisBackend,
    initVorbisFileBackend,
    nullptr,
    nullptr,
    uninitVorbisBackend,
};

ma_decoding_backend_vtable* gCustomDecoders[] = {&gVorbisBackend};

[[nodiscard]] std::string resultMessage(const char* stage,
                                        const std::filesystem::path& path,
                                        ma_result result) {
  const auto pathText = path.u8string();
  return std::string("audio ") + stage + " '" +
         std::string(reinterpret_cast<const char*>(pathText.data()), pathText.size()) + "': " +
         ma_result_description(result) +
         " (supported formats: WAV, OGG Vorbis, MP3, FLAC)";
}

void checkResult(ma_result result, const char* stage) {
  if (result != MA_SUCCESS) {
    throw std::runtime_error(std::string("audio ") + stage + " failed: " +
                             ma_result_description(result));
  }
}

void validateVolume(float volume) {
  if (!std::isfinite(volume) || volume < 0.0f) {
    throw std::invalid_argument("audio volume must be finite and non-negative");
  }
}

void validatePitch(float pitch) {
  if (!std::isfinite(pitch) || pitch <= 0.0f) {
    throw std::invalid_argument("audio pitch must be finite and positive");
  }
}

[[nodiscard]] bool finiteVector(glm::vec3 v) {
  return std::isfinite(v.x) && std::isfinite(v.y) && std::isfinite(v.z);
}

[[nodiscard]] float safeVolume(float volume) {
  return std::clamp(volume, 0.0f, 1.0f);
}

struct StreamDataSource {
  ma_data_source_base base{};
  ma_pcm_rb* ring = nullptr;
  bool initialized = false;
};

static_assert(offsetof(StreamDataSource, base) == 0);

struct BalanceNode {
  ma_node_base base{};
  std::atomic<float> pan{0.0f};
  bool initialized = false;
};

static_assert(offsetof(BalanceNode, base) == 0);
static_assert(std::atomic<float>::is_always_lock_free);

void balanceNodeProcess(ma_node* node, const float** framesIn,
                        ma_uint32*, float** framesOut,
                        ma_uint32* frameCountOut) {
  const auto& balance = *reinterpret_cast<BalanceNode*>(node);
  const auto pan = balance.pan.load(std::memory_order_relaxed);
  const auto leftGain = pan > 0.0f ? 1.0f - pan : 1.0f;
  const auto rightGain = pan < 0.0f ? 1.0f + pan : 1.0f;
  const auto* input = framesIn[0];
  auto* output = framesOut[0];
  for (ma_uint32 frame = 0; frame < *frameCountOut; ++frame) {
    output[frame * 2] = input[frame * 2] * leftGain;
    output[frame * 2 + 1] = input[frame * 2 + 1] * rightGain;
  }
}

const ma_node_vtable gBalanceNodeVtable = {
    balanceNodeProcess, nullptr, 1, 1, 0,
};

void initBalanceNode(ma_sound& sound, ma_sound_group& group,
                     BalanceNode& balance, float pan) {
  static constexpr ma_uint32 channels = 2;
  auto nodeConfig = ma_node_config_init();
  nodeConfig.vtable = &gBalanceNodeVtable;
  nodeConfig.pInputChannels = &channels;
  nodeConfig.pOutputChannels = &channels;
  balance.pan.store(pan, std::memory_order_relaxed);

  auto* soundNode = reinterpret_cast<ma_node*>(&sound);
  auto* balanceNode = reinterpret_cast<ma_node*>(&balance);
  checkResult(ma_node_init(ma_node_get_node_graph(soundNode), &nodeConfig,
                           nullptr, balanceNode),
              "balance node initialization");
  balance.initialized = true;
  checkResult(ma_node_attach_output_bus(soundNode, 0, balanceNode, 0),
              "balance node connection");
  checkResult(ma_node_attach_output_bus(
                  balanceNode, 0, reinterpret_cast<ma_node*>(&group), 0),
              "balance node output connection");
}

void uninitBalanceNode(BalanceNode& balance) noexcept {
  if (balance.initialized) {
    ma_node_uninit(reinterpret_cast<ma_node*>(&balance), nullptr);
    balance.initialized = false;
  }
}

void setBalancePan(BalanceNode& balance, float pan) noexcept {
  balance.pan.store(pan, std::memory_order_relaxed);
}

[[nodiscard]] StreamDataSource* streamSource(ma_data_source* dataSource) {
  return reinterpret_cast<StreamDataSource*>(dataSource);
}

ma_result streamRead(ma_data_source* dataSource, void* framesOut,
                     ma_uint64 frameCount, ma_uint64* framesRead) {
  auto& stream = *streamSource(dataSource);
  if (framesRead != nullptr) {
    *framesRead = 0;
  }
  if (stream.ring == nullptr) {
    return MA_INVALID_ARGS;
  }
  if (framesOut == nullptr) {
    return MA_NOT_IMPLEMENTED;
  }

  const auto bytesPerFrame = ma_get_bytes_per_frame(
      ma_pcm_rb_get_format(stream.ring),
      ma_pcm_rb_get_channels(stream.ring));
  if (bytesPerFrame == 0 ||
      frameCount >
          std::numeric_limits<std::size_t>::max() / bytesPerFrame) {
    return MA_INVALID_ARGS;
  }

  ma_uint64 framesFromRing = 0;
  while (framesFromRing < frameCount) {
    auto contiguousFrames = static_cast<ma_uint32>(std::min<ma_uint64>(
        frameCount - framesFromRing,
        std::numeric_limits<ma_uint32>::max()));
    void* readBuffer = nullptr;
    const auto acquireResult =
        ma_pcm_rb_acquire_read(stream.ring, &contiguousFrames, &readBuffer);
    if (acquireResult != MA_SUCCESS) {
      return acquireResult;
    }
    if (contiguousFrames == 0) {
      break;
    }

    const auto byteOffset =
        static_cast<std::size_t>(framesFromRing) * bytesPerFrame;
    const auto bytesToCopy =
        static_cast<std::size_t>(contiguousFrames) * bytesPerFrame;
    std::memcpy(static_cast<unsigned char*>(framesOut) + byteOffset,
                readBuffer, bytesToCopy);
    const auto commitResult =
        ma_pcm_rb_commit_read(stream.ring, contiguousFrames);
    framesFromRing += contiguousFrames;
    if (commitResult == MA_AT_END) {
      break;
    }
    if (commitResult != MA_SUCCESS) {
      return commitResult;
    }
  }
  if (framesFromRing < frameCount) {
    auto* silence = static_cast<unsigned char*>(framesOut) +
                    static_cast<std::size_t>(framesFromRing) * bytesPerFrame;
    const auto silenceBytes =
        static_cast<std::size_t>(frameCount - framesFromRing) * bytesPerFrame;
    std::memset(silence, 0, silenceBytes);
  }
  // Keep the node playing across an underrun; subsequent writes resume it.
  if (framesRead != nullptr) {
    *framesRead = frameCount;
  }
  return MA_SUCCESS;
}

ma_result streamGetDataFormat(ma_data_source* dataSource, ma_format* format,
                              ma_uint32* channels, ma_uint32* sampleRate,
                              ma_channel* channelMap, size_t channelMapCap) {
  auto* ring = streamSource(dataSource)->ring;
  if (ring == nullptr) {
    return MA_INVALID_ARGS;
  }
  return ma_data_source_get_data_format(
      reinterpret_cast<ma_data_source*>(&ring->ds), format, channels,
      sampleRate, channelMap, channelMapCap);
}

const ma_data_source_vtable gStreamDataSourceVtable = {
    streamRead, nullptr, streamGetDataFormat, nullptr, nullptr, nullptr, 0,
};

}  // namespace

struct AudioDevice::Impl {
  struct Voice {
    VoiceId id = 0;
    ma_sound sound{};
    bool initialized = false;
    BalanceNode balance{};
  };

  AudioDeviceConfig config;
  ma_resource_manager resourceManager{};
  ma_engine engine{};
  ma_sound_group sfxGroup{};
  ma_sound_group musicGroup{};
  bool resourceManagerInitialized = false;
  bool engineInitialized = false;
  bool sfxGroupInitialized = false;
  bool musicGroupInitialized = false;
  bool headless = false;
  float masterVolume = 1.0f;
  float sfxVolume = 1.0f;
  float musicVolume = 1.0f;
  VoiceId nextVoiceId = 1;
  std::vector<std::unique_ptr<Voice>> voices;

  explicit Impl(AudioDeviceConfig requested) : config(requested) {
    try {
      if (config.sampleRate == 0) {
        throw std::invalid_argument(
            "audio sample rate must be greater than zero");
      }

      const auto initResourceManager = [this](bool noThreading) {
        auto resourceConfig = ma_resource_manager_config_init();
        resourceConfig.decodedFormat = ma_format_f32;
        resourceConfig.decodedChannels = 0;
        resourceConfig.decodedSampleRate = config.sampleRate;
        resourceConfig.ppCustomDecodingBackendVTables = gCustomDecoders;
        resourceConfig.customDecodingBackendCount = 1;
        if (noThreading) {
          resourceConfig.flags |= MA_RESOURCE_MANAGER_FLAG_NO_THREADING;
          resourceConfig.jobThreadCount = 0;
        }
        const auto result =
            ma_resource_manager_init(&resourceConfig, &resourceManager);
        if (result != MA_SUCCESS) {
          throw std::runtime_error(
              std::string(noThreading
                              ? "headless audio resource manager initialization failed: "
                              : "audio resource manager initialization failed: ") +
              ma_result_description(result));
        }
        resourceManagerInitialized = true;
      };
      initResourceManager(config.headless);

      auto engineConfig = ma_engine_config_init();
      engineConfig.pResourceManager = &resourceManager;
      engineConfig.channels = 2;
      engineConfig.sampleRate = config.sampleRate;
      engineConfig.noDevice = config.headless ? MA_TRUE : MA_FALSE;

      auto engineResult = ma_engine_init(&engineConfig, &engine);
      if (engineResult != MA_SUCCESS && !config.headless &&
          config.allowHeadlessFallback) {
        ma_resource_manager_uninit(&resourceManager);
        resourceManagerInitialized = false;
        initResourceManager(true);
        engineConfig.noDevice = MA_TRUE;
        engineResult = ma_engine_init(&engineConfig, &engine);
        headless = engineResult == MA_SUCCESS;
      } else {
        headless = config.headless;
      }
      if (engineResult != MA_SUCCESS) {
        throw std::runtime_error(
            std::string("audio engine initialization failed") +
            (config.headless ? " in headless mode: " : ": ") +
            ma_result_description(engineResult));
      }
      engineInitialized = true;

      auto groupResult =
          ma_sound_group_init(&engine, 0, nullptr, &sfxGroup);
      if (groupResult != MA_SUCCESS) {
        throw std::runtime_error(
            std::string("audio SFX bus initialization failed: ") +
            ma_result_description(groupResult));
      }
      sfxGroupInitialized = true;

      groupResult = ma_sound_group_init(&engine, 0, nullptr, &musicGroup);
      if (groupResult != MA_SUCCESS) {
        throw std::runtime_error(
            std::string("audio music bus initialization failed: ") +
            ma_result_description(groupResult));
      }
      musicGroupInitialized = true;
    } catch (...) {
      cleanup();
      throw;
    }
  }

  ~Impl() { cleanup(); }

  void cleanup() noexcept {
    for (auto& voice : voices) {
      if (voice && voice->initialized) {
        ma_sound_stop(&voice->sound);
        ma_sound_uninit(&voice->sound);
        voice->initialized = false;
      }
      if (voice) {
        uninitBalanceNode(voice->balance);
      }
    }
    voices.clear();
    if (musicGroupInitialized) {
      ma_sound_group_uninit(&musicGroup);
    }
    if (sfxGroupInitialized) {
      ma_sound_group_uninit(&sfxGroup);
    }
    if (engineInitialized) {
      ma_engine_uninit(&engine);
    }
    if (resourceManagerInitialized) {
      ma_resource_manager_uninit(&resourceManager);
      resourceManagerInitialized = false;
    }
  }

  Voice* findVoice(VoiceId id) {
    for (const auto& voice : voices) {
      if (voice->id == id) {
        return voice.get();
      }
    }
    return nullptr;
  }

  void removeVoice(std::size_t index) {
    auto& voice = voices[index];
    if (voice && voice->initialized) {
      ma_sound_stop(&voice->sound);
      ma_sound_uninit(&voice->sound);
      voice->initialized = false;
    }
    if (voice) {
      uninitBalanceNode(voice->balance);
    }
    voices.erase(voices.begin() + static_cast<std::ptrdiff_t>(index));
  }

  void removeFinishedVoices() {
    for (std::size_t i = 0; i < voices.size();) {
      if (!ma_sound_is_playing(&voices[i]->sound)) {
        removeVoice(i);
      } else {
        ++i;
      }
    }
  }

  void processHeadlessJobs() {
    if (!headless) {
      return;
    }
    for (;;) {
      const auto result =
          ma_resource_manager_process_next_job(&resourceManager);
      if (result == MA_NO_DATA_AVAILABLE || result == MA_CANCELLED) {
        return;
      }
      checkResult(result, "headless streaming job");
    }
  }

  void renderHeadlessFrames(ma_uint64 frameCount, float* output) {
    constexpr ma_uint64 chunkFrames = 1024;
    std::array<float, static_cast<std::size_t>(chunkFrames) * 2> discard{};
    ma_uint64 framesRendered = 0;
    processHeadlessJobs();
    while (framesRendered < frameCount) {
      const auto frames =
          std::min(frameCount - framesRendered, chunkFrames);
      auto* target = discard.data();
      if (output != nullptr) {
        target = output + static_cast<std::size_t>(framesRendered) * 2;
      }
      const auto result =
          ma_engine_read_pcm_frames(&engine, target, frames, nullptr);
      if (result != MA_SUCCESS) {
        checkResult(result, "headless playback rendering");
      }
      framesRendered += frames;
      processHeadlessJobs();
    }
  }
};

struct Sound::Impl {
  std::shared_ptr<AudioDevice::Impl> owner;
  ma_sound prototype{};
  bool initialized = false;
  std::filesystem::path sourcePath;
  double lengthSeconds = 0.0;

  ~Impl() {
    if (initialized) {
      ma_sound_uninit(&prototype);
    }
  }
};

struct Music::Impl {
  std::shared_ptr<AudioDevice::Impl> owner;
  ma_sound sound{};
  bool initialized = false;
  ma_decoder decoder{};
  bool decoderInitialized = false;
  std::filesystem::path sourcePath;

  ~Impl() {
    if (initialized) {
      ma_sound_stop(&sound);
      ma_sound_uninit(&sound);
    }
    if (decoderInitialized) {
      ma_decoder_uninit(&decoder);
    }
  }
};

struct AudioStream::Impl {
  std::shared_ptr<AudioDevice::Impl> owner;
  ma_pcm_rb ring{};
  bool ringInitialized = false;
  StreamDataSource source{};
  ma_sound sound{};
  bool soundInitialized = false;
  BalanceNode balance{};
  float pan = 0.0f;

  ~Impl() { cleanup(); }

  void cleanup() noexcept {
    if (soundInitialized) {
      ma_sound_stop(&sound);
      ma_sound_uninit(&sound);
      soundInitialized = false;
    }
    uninitBalanceNode(balance);
    if (source.initialized) {
      ma_data_source_uninit(&source.base);
      source.initialized = false;
    }
    if (ringInitialized) {
      ma_pcm_rb_uninit(&ring);
      ringInitialized = false;
    }
  }
};

AudioDevice::AudioDevice(AudioDeviceConfig config)
    : impl_(std::make_shared<Impl>(config)) {}

AudioDevice::~AudioDevice() = default;
AudioDevice::AudioDevice(AudioDevice&&) noexcept = default;
AudioDevice& AudioDevice::operator=(AudioDevice&&) noexcept = default;

bool AudioDevice::isHeadless() const noexcept {
  return !impl_ || impl_->headless;
}

bool AudioDevice::isUsingDevice() const noexcept {
  return impl_ && !impl_->headless;
}

void AudioDevice::update(double deltaSeconds) {
  if (!impl_) {
    throw std::logic_error("audio device has been moved from");
  }
  if (!std::isfinite(deltaSeconds) || deltaSeconds < 0.0) {
    throw std::invalid_argument("audio update delta must be finite and non-negative");
  }

  if (impl_->headless && deltaSeconds > 0.0) {
    const auto sampleRate = static_cast<double>(
        ma_engine_get_sample_rate(&impl_->engine));
    const auto framesAsDouble = std::ceil(deltaSeconds * sampleRate);
    if (framesAsDouble >
        static_cast<double>(std::numeric_limits<ma_uint64>::max())) {
      throw std::invalid_argument("audio update delta is too large");
    }
    auto framesRemaining = static_cast<ma_uint64>(framesAsDouble);
    impl_->renderHeadlessFrames(framesRemaining, nullptr);
  }

  impl_->removeFinishedVoices();
}

void AudioDevice::render(std::span<float> output) {
  if (!impl_) {
    throw std::logic_error("audio device has been moved from");
  }
  if (!impl_->headless) {
    throw std::logic_error("audio rendering is only available without a device");
  }
  if (output.size() % 2 != 0) {
    throw std::invalid_argument(
        "audio render output must contain complete interleaved stereo frames");
  }

  const auto frameCount = output.size() / 2;
  if (frameCount == 0) {
    return;
  }
  impl_->renderHeadlessFrames(static_cast<ma_uint64>(frameCount),
                              output.data());
  impl_->removeFinishedVoices();
}

void AudioDevice::setBusVolume(AudioBus bus, float volume) {
  if (!impl_) {
    throw std::logic_error("audio device has been moved from");
  }
  validateVolume(volume);
  volume = safeVolume(volume);

  switch (bus) {
    case AudioBus::Master:
      checkResult(ma_engine_set_volume(&impl_->engine, volume),
                  "master bus volume update");
      impl_->masterVolume = volume;
      break;
    case AudioBus::Sfx:
      ma_sound_group_set_volume(&impl_->sfxGroup, volume);
      impl_->sfxVolume = volume;
      break;
    case AudioBus::Music:
      ma_sound_group_set_volume(&impl_->musicGroup, volume);
      impl_->musicVolume = volume;
      break;
  }
}

float AudioDevice::busVolume(AudioBus bus) const {
  if (!impl_) {
    throw std::logic_error("audio device has been moved from");
  }
  switch (bus) {
    case AudioBus::Master:
      return impl_->masterVolume;
    case AudioBus::Sfx:
      return impl_->sfxVolume;
    case AudioBus::Music:
      return impl_->musicVolume;
  }
  return 1.0f;
}

void AudioDevice::setListener(glm::vec3 position, glm::vec3 forward,
                              glm::vec3 up) {
  if (!impl_) {
    throw std::logic_error("audio device has been moved from");
  }
  if (!finiteVector(position) || !finiteVector(forward) || !finiteVector(up) ||
      glm::length(forward) < 1.0e-6f || glm::length(up) < 1.0e-6f ||
      glm::length(glm::cross(forward, up)) < 1.0e-6f) {
    throw std::invalid_argument(
        "audio listener position and orientation must be finite and non-degenerate");
  }
  forward = glm::normalize(forward);
  up = glm::normalize(up);
  ma_engine_listener_set_position(&impl_->engine, 0, position.x, position.y,
                                  position.z);
  ma_engine_listener_set_direction(&impl_->engine, 0, forward.x, forward.y,
                                   forward.z);
  ma_engine_listener_set_world_up(&impl_->engine, 0, up.x, up.y, up.z);
}

VoiceId AudioDevice::play(const Sound& sound, SoundParams params) {
  if (!impl_) {
    throw std::logic_error("audio device has been moved from");
  }
  if (!sound.impl_ || !sound.impl_->initialized) {
    throw std::invalid_argument("cannot play an empty sound");
  }
  if (sound.impl_->owner.get() != impl_.get()) {
    throw std::invalid_argument("sound was loaded by a different audio device");
  }
  validateVolume(params.volume);
  validatePitch(params.pitch);
  if (!std::isfinite(params.pan) || !finiteVector(params.position) ||
      !std::isfinite(params.minDistance) ||
      !std::isfinite(params.maxDistance) || !std::isfinite(params.rolloff) ||
      params.minDistance < 0.0f || params.maxDistance <= params.minDistance ||
      params.rolloff < 0.0f) {
    throw std::invalid_argument("invalid audio playback parameters");
  }

  impl_->removeFinishedVoices();
  if (impl_->config.maxVoices > 0 &&
      impl_->voices.size() >= impl_->config.maxVoices) {
    impl_->removeVoice(0);
  }

  auto voice = std::make_unique<Impl::Voice>();
  voice->id = impl_->nextVoiceId++;
  if (impl_->nextVoiceId == 0) {
    impl_->nextVoiceId = 1;
  }
  const auto result = ma_sound_init_copy(
      &impl_->engine, &sound.impl_->prototype, 0, &impl_->sfxGroup,
      &voice->sound);
  if (result != MA_SUCCESS) {
    throw std::runtime_error(resultMessage("voice creation failed",
                                          sound.impl_->sourcePath, result));
  }
  voice->initialized = true;
  try {
    ma_sound_set_volume(&voice->sound, safeVolume(params.volume));
    ma_sound_set_pitch(&voice->sound, params.pitch);
    ma_sound_set_looping(&voice->sound, params.loop ? MA_TRUE : MA_FALSE);
    ma_sound_set_spatialization_enabled(&voice->sound,
                                        params.spatial ? MA_TRUE : MA_FALSE);
    if (params.spatial) {
      ma_sound_set_position(&voice->sound, params.position.x, params.position.y,
                            params.position.z);
    }
    ma_sound_set_min_distance(&voice->sound, params.minDistance);
    ma_sound_set_max_distance(&voice->sound, params.maxDistance);
    ma_sound_set_rolloff(&voice->sound, params.rolloff);
    ma_sound_set_attenuation_model(&voice->sound,
                                   ma_attenuation_model_inverse);
    const auto pan =
        params.spatial ? 0.0f : std::clamp(params.pan, -1.0f, 1.0f);
    if (pan != 0.0f) {
      initBalanceNode(voice->sound, impl_->sfxGroup, voice->balance, pan);
    }
    checkResult(ma_sound_start(&voice->sound), "voice playback start");
  } catch (...) {
    ma_sound_uninit(&voice->sound);
    voice->initialized = false;
    uninitBalanceNode(voice->balance);
    throw;
  }
  const auto id = voice->id;
  impl_->voices.push_back(std::move(voice));
  return id;
}

void AudioDevice::stop(VoiceId voice) {
  if (!impl_) {
    throw std::logic_error("audio device has been moved from");
  }
  for (std::size_t i = 0; i < impl_->voices.size(); ++i) {
    if (impl_->voices[i]->id == voice) {
      impl_->removeVoice(i);
      return;
    }
  }
}

void AudioDevice::stopAll() {
  if (!impl_) {
    throw std::logic_error("audio device has been moved from");
  }
  while (!impl_->voices.empty()) {
    impl_->removeVoice(impl_->voices.size() - 1);
  }
}

bool AudioDevice::isPlaying(VoiceId voice) const {
  auto* active = impl_ ? impl_->findVoice(voice) : nullptr;
  return active && ma_sound_is_playing(&active->sound) == MA_TRUE;
}

void AudioDevice::setVolume(VoiceId voice, float volume) {
  if (!impl_) {
    throw std::logic_error("audio device has been moved from");
  }
  validateVolume(volume);
  if (auto* active = impl_->findVoice(voice)) {
    ma_sound_set_volume(&active->sound, safeVolume(volume));
  }
}

void AudioDevice::setPitch(VoiceId voice, float pitch) {
  if (!impl_) {
    throw std::logic_error("audio device has been moved from");
  }
  validatePitch(pitch);
  if (auto* active = impl_->findVoice(voice)) {
    ma_sound_set_pitch(&active->sound, pitch);
  }
}

void AudioDevice::setPosition(VoiceId voice, glm::vec3 position) {
  if (!impl_) {
    throw std::logic_error("audio device has been moved from");
  }
  if (!finiteVector(position)) {
    throw std::invalid_argument("audio source position must be finite");
  }
  if (auto* active = impl_->findVoice(voice)) {
    ma_sound_set_position(&active->sound, position.x, position.y, position.z);
    if (active->balance.initialized) {
      setBalancePan(active->balance, 0.0f);
    }
    ma_sound_set_spatialization_enabled(&active->sound, MA_TRUE);
  }
}

Sound::Sound(AudioDevice& device, const std::filesystem::path& path)
    : impl_(std::make_unique<Impl>()) {
  if (!device.impl_) {
    throw std::logic_error("cannot load a sound from a moved-from audio device");
  }
  impl_->owner = device.impl_;
  impl_->sourcePath = path;

  const auto flags =
      MA_SOUND_FLAG_DECODE | MA_SOUND_FLAG_WAIT_INIT |
      MA_SOUND_FLAG_NO_SPATIALIZATION;
#ifdef _WIN32
  const auto result = ma_sound_init_from_file_w(
      &impl_->owner->engine, path.c_str(), flags, &impl_->owner->sfxGroup,
      nullptr, &impl_->prototype);
#else
  const auto nativePath = path.string();
  const auto result = ma_sound_init_from_file(
      &impl_->owner->engine, nativePath.c_str(), flags, &impl_->owner->sfxGroup,
      nullptr, &impl_->prototype);
#endif
  if (result != MA_SUCCESS) {
    throw std::runtime_error(resultMessage("sound load failed", path, result));
  }
  impl_->initialized = true;
  float lengthSeconds = 0.0f;
  if (ma_sound_get_length_in_seconds(&impl_->prototype, &lengthSeconds) ==
          MA_SUCCESS &&
      std::isfinite(lengthSeconds) && lengthSeconds >= 0.0f) {
    impl_->lengthSeconds = lengthSeconds;
  }
}

Sound::~Sound() = default;
Sound::Sound(Sound&&) noexcept = default;
Sound& Sound::operator=(Sound&&) noexcept = default;

Sound Sound::load(AudioDevice& device, const std::filesystem::path& path) {
  return Sound(device, path);
}

double Sound::duration() const noexcept {
  return impl_ ? impl_->lengthSeconds : 0.0;
}

const std::filesystem::path& Sound::path() const noexcept {
  static const std::filesystem::path emptyPath;
  return impl_ ? impl_->sourcePath : emptyPath;
}

Music::Music(AudioDevice& device, const std::filesystem::path& path)
    : impl_(std::make_unique<Impl>()) {
  if (!device.impl_) {
    throw std::logic_error("cannot load music from a moved-from audio device");
  }
  impl_->owner = device.impl_;
  impl_->sourcePath = path;
  const auto loadFlags =
      MA_SOUND_FLAG_WAIT_INIT | MA_SOUND_FLAG_NO_SPATIALIZATION |
      MA_SOUND_FLAG_STREAM;
#ifdef _WIN32
  auto result = ma_sound_init_from_file_w(
      &impl_->owner->engine, impl_->sourcePath.c_str(), loadFlags,
      &impl_->owner->musicGroup, nullptr, &impl_->sound);
#else
  const auto nativePath = impl_->sourcePath.string();
  auto result = ma_sound_init_from_file(
      &impl_->owner->engine, nativePath.c_str(), loadFlags,
      &impl_->owner->musicGroup, nullptr, &impl_->sound);
#endif
  if (result != MA_SUCCESS) {
    throw std::runtime_error(resultMessage("music load failed", path, result));
  }
  impl_->initialized = true;

  if (impl_->owner->headless) {
    ma_uint64 sourceLength = 0;
    ma_uint32 sourceSampleRate = 0;
    const auto lengthResult =
        ma_sound_get_length_in_pcm_frames(&impl_->sound, &sourceLength);
    const auto formatResult =
        ma_sound_get_data_format(&impl_->sound, nullptr, nullptr,
                                 &sourceSampleRate, nullptr, 0);
    if (lengthResult == MA_SUCCESS && sourceLength > 0 &&
        formatResult == MA_SUCCESS && sourceSampleRate > 0 &&
        sourceLength <= sourceSampleRate) {
      // Miniaudio prefetches one second before looping is configured; short
      // headless streams can stall during rapid null stepping without a worker.
      // The direct file decoder still streams on demand.
      ma_sound_stop(&impl_->sound);
      ma_sound_uninit(&impl_->sound);
      impl_->initialized = false;

      auto decoderConfig = ma_decoder_config_init_default();
      decoderConfig.ppCustomBackendVTables = gCustomDecoders;
      decoderConfig.customBackendCount = 1;
#ifdef _WIN32
      result = ma_decoder_init_file_w(impl_->sourcePath.c_str(), &decoderConfig,
                                      &impl_->decoder);
#else
      result = ma_decoder_init_file(nativePath.c_str(), &decoderConfig,
                                    &impl_->decoder);
#endif
      if (result != MA_SUCCESS) {
        throw std::runtime_error(
            resultMessage("music load failed", path, result));
      }
      impl_->decoderInitialized = true;
      result = ma_sound_init_from_data_source(
          &impl_->owner->engine, &impl_->decoder,
          MA_SOUND_FLAG_NO_SPATIALIZATION, &impl_->owner->musicGroup,
          &impl_->sound);
      if (result != MA_SUCCESS) {
        throw std::runtime_error(
            resultMessage("music load failed", path, result));
      }
      impl_->initialized = true;
    }
  }
}

Music::~Music() = default;
Music::Music(Music&&) noexcept = default;
Music& Music::operator=(Music&&) noexcept = default;

Music Music::load(AudioDevice& device, const std::filesystem::path& path) {
  return Music(device, path);
}

void Music::play() {
  if (!impl_ || !impl_->initialized) {
    throw std::logic_error("cannot play an empty music stream");
  }
  checkResult(ma_sound_start(&impl_->sound), "music playback start");
}

void Music::pause() {
  if (!impl_ || !impl_->initialized) {
    return;
  }
  checkResult(ma_sound_stop(&impl_->sound), "music pause");
}

void Music::stop() {
  if (!impl_ || !impl_->initialized) {
    return;
  }
  checkResult(ma_sound_stop(&impl_->sound), "music stop");
  checkResult(ma_sound_seek_to_pcm_frame(&impl_->sound, 0), "music rewind");
}

void Music::seek(double seconds) {
  if (!impl_ || !impl_->initialized) {
    throw std::logic_error("cannot seek an empty music stream");
  }
  if (!std::isfinite(seconds) || seconds < 0.0) {
    throw std::invalid_argument("music seek position must be finite and non-negative");
  }
  ma_uint32 sampleRate = 0;
  checkResult(ma_sound_get_data_format(&impl_->sound, nullptr, nullptr,
                                      &sampleRate, nullptr, 0),
              "music source format query");
  if (sampleRate == 0) {
    throw std::runtime_error("music source has an invalid sample rate");
  }
  const auto frameAsDouble =
      std::floor(seconds * static_cast<double>(sampleRate));
  if (frameAsDouble >
      static_cast<double>(std::numeric_limits<ma_uint64>::max())) {
    throw std::invalid_argument("music seek position is too large");
  }
  checkResult(ma_sound_seek_to_pcm_frame(
                  &impl_->sound, static_cast<ma_uint64>(frameAsDouble)),
              "music seek");
}

void Music::setLooping(bool looping) {
  if (!impl_ || !impl_->initialized) {
    throw std::logic_error("cannot configure an empty music stream");
  }
  ma_sound_set_looping(&impl_->sound, looping ? MA_TRUE : MA_FALSE);
}

void Music::setVolume(float volume) {
  if (!impl_ || !impl_->initialized) {
    throw std::logic_error("cannot set the volume of an empty music stream");
  }
  validateVolume(volume);
  ma_sound_set_volume(&impl_->sound, safeVolume(volume));
}

bool Music::isPlaying() const {
  return impl_ && impl_->initialized &&
         ma_sound_is_playing(&impl_->sound) == MA_TRUE;
}

double Music::position() const {
  if (!impl_ || !impl_->initialized) {
    return 0.0;
  }
  float cursor = 0.0f;
  if (ma_sound_get_cursor_in_seconds(&impl_->sound, &cursor) != MA_SUCCESS ||
      !std::isfinite(cursor)) {
    return 0.0;
  }
  return cursor;
}

double Music::duration() const {
  if (!impl_ || !impl_->initialized) {
    return 0.0;
  }
  float lengthSeconds = 0.0f;
  if (ma_sound_get_length_in_seconds(&impl_->sound, &lengthSeconds) !=
          MA_SUCCESS ||
      !std::isfinite(lengthSeconds) || lengthSeconds < 0.0f) {
    return 0.0;
  }
  return lengthSeconds;
}

const std::filesystem::path& Music::path() const noexcept {
  static const std::filesystem::path emptyPath;
  return impl_ ? impl_->sourcePath : emptyPath;
}

AudioStream::AudioStream(AudioDevice& device, std::uint32_t sampleRate,
                         std::uint32_t channels,
                         std::uint32_t capacityFrames)
    : impl_(std::make_unique<Impl>()) {
  if (!device.impl_) {
    throw std::logic_error("cannot create a stream on a moved-from audio device");
  }
  if (sampleRate == 0 || channels == 0 || channels > MA_MAX_CHANNELS ||
      capacityFrames == 0) {
    throw std::invalid_argument(
        "audio stream sample rate, channels, and capacity must be positive");
  }
  const auto bytesPerFrame = ma_get_bytes_per_frame(ma_format_f32, channels);
  if (bytesPerFrame == 0) {
    throw std::invalid_argument("audio stream has an invalid channel format");
  }
  const auto capacityBytes =
      static_cast<std::uint64_t>(capacityFrames) * bytesPerFrame;
  constexpr auto maxRingBytes =
      0x7FFF'FFFFu - (MA_SIMD_ALIGNMENT - 1u);
  if (capacityBytes > maxRingBytes) {
    throw std::invalid_argument("audio stream capacity is too large");
  }

  impl_->owner = device.impl_;
  checkResult(ma_pcm_rb_init(ma_format_f32, channels, capacityFrames, nullptr,
                             nullptr, &impl_->ring),
              "stream ring buffer initialization");
  impl_->ringInitialized = true;
  ma_pcm_rb_set_sample_rate(&impl_->ring, sampleRate);

  impl_->source.ring = &impl_->ring;
  auto dataSourceConfig = ma_data_source_config_init();
  dataSourceConfig.vtable = &gStreamDataSourceVtable;
  checkResult(ma_data_source_init(&dataSourceConfig, &impl_->source.base),
              "stream data source initialization");
  impl_->source.initialized = true;

  checkResult(ma_sound_init_from_data_source(
                  &impl_->owner->engine,
                  reinterpret_cast<ma_data_source*>(&impl_->source.base),
                  MA_SOUND_FLAG_NO_SPATIALIZATION, &impl_->owner->sfxGroup,
                  &impl_->sound),
              "stream initialization");
  impl_->soundInitialized = true;
  initBalanceNode(impl_->sound, impl_->owner->sfxGroup, impl_->balance, 0.0f);
  const SoundParams defaults{};
  ma_sound_set_min_distance(&impl_->sound, defaults.minDistance);
  ma_sound_set_max_distance(&impl_->sound, defaults.maxDistance);
  ma_sound_set_rolloff(&impl_->sound, defaults.rolloff);
  ma_sound_set_attenuation_model(&impl_->sound, ma_attenuation_model_inverse);
  checkResult(ma_sound_start(&impl_->sound), "stream playback start");
}

AudioStream::~AudioStream() = default;
AudioStream::AudioStream(AudioStream&&) noexcept = default;
AudioStream& AudioStream::operator=(AudioStream&&) noexcept = default;

std::size_t AudioStream::write(std::span<const float> samples) {
  if (!impl_ || !impl_->ringInitialized) {
    throw std::logic_error("cannot write to an empty audio stream");
  }
  auto& ring = impl_->ring;
  const auto channels = ma_pcm_rb_get_channels(&ring);
  if (samples.size() % channels != 0) {
    throw std::invalid_argument(
        "audio stream writes must contain complete interleaved frames");
  }
  const auto inputFrames = samples.size() / channels;
  const auto requestedFrames = static_cast<ma_uint32>(
      std::min<std::size_t>(inputFrames, ma_pcm_rb_available_write(&ring)));

  std::size_t acceptedFrames = 0;
  while (acceptedFrames < requestedFrames) {
    auto contiguousFrames =
        static_cast<ma_uint32>(requestedFrames - acceptedFrames);
    void* writeBuffer = nullptr;
    checkResult(ma_pcm_rb_acquire_write(&ring, &contiguousFrames, &writeBuffer),
                "stream write buffer acquisition");
    if (contiguousFrames == 0) {
      break;
    }
    const auto sampleCount =
        static_cast<std::size_t>(contiguousFrames) * channels;
    std::copy_n(samples.data() + acceptedFrames * channels, sampleCount,
                static_cast<float*>(writeBuffer));
    checkResult(ma_pcm_rb_commit_write(&ring, contiguousFrames),
                "stream write commit");
    acceptedFrames += contiguousFrames;
  }
  return acceptedFrames;
}

void AudioStream::play() {
  if (!impl_ || !impl_->soundInitialized) {
    throw std::logic_error("cannot play an empty audio stream");
  }
  checkResult(ma_sound_start(&impl_->sound), "stream playback start");
}

void AudioStream::pause() {
  if (!impl_ || !impl_->soundInitialized) {
    throw std::logic_error("cannot pause an empty audio stream");
  }
  checkResult(ma_sound_stop(&impl_->sound), "stream pause");
}

bool AudioStream::isPlaying() const {
  return impl_ && impl_->soundInitialized &&
         ma_sound_is_playing(&impl_->sound) == MA_TRUE;
}

void AudioStream::setVolume(float volume) {
  if (!impl_ || !impl_->soundInitialized) {
    throw std::logic_error("cannot set the volume of an empty audio stream");
  }
  validateVolume(volume);
  ma_sound_set_volume(&impl_->sound, safeVolume(volume));
}

void AudioStream::setPan(float pan) {
  if (!impl_ || !impl_->soundInitialized) {
    throw std::logic_error("cannot set the pan of an empty audio stream");
  }
  if (!std::isfinite(pan)) {
    throw std::invalid_argument("audio stream pan must be finite");
  }
  const auto clampedPan = std::clamp(pan, -1.0f, 1.0f);
  impl_->pan = clampedPan;
  if (!isSpatialized()) {
    setBalancePan(impl_->balance, clampedPan);
  }
}

void AudioStream::setSpatialized(bool spatialized) {
  if (!impl_ || !impl_->soundInitialized) {
    throw std::logic_error(
        "cannot configure spatialization on an empty audio stream");
  }
  if (isSpatialized() == spatialized) {
    return;
  }
  if (spatialized) {
    setBalancePan(impl_->balance, 0.0f);
    ma_sound_set_spatialization_enabled(&impl_->sound, MA_TRUE);
  } else {
    ma_sound_set_spatialization_enabled(&impl_->sound, MA_FALSE);
    setBalancePan(impl_->balance, impl_->pan);
  }
}

bool AudioStream::isSpatialized() const {
  return impl_ && impl_->soundInitialized &&
         ma_sound_is_spatialization_enabled(&impl_->sound) == MA_TRUE;
}

void AudioStream::setDistanceRange(float minDistance, float maxDistance) {
  if (!impl_ || !impl_->soundInitialized) {
    throw std::logic_error(
        "cannot set the distance range of an empty audio stream");
  }
  if (!std::isfinite(minDistance) || !std::isfinite(maxDistance) ||
      minDistance < 0.0f || maxDistance <= minDistance) {
    throw std::invalid_argument("invalid audio stream distance range");
  }
  ma_sound_set_min_distance(&impl_->sound, minDistance);
  ma_sound_set_max_distance(&impl_->sound, maxDistance);
}

void AudioStream::setRolloff(float rolloff) {
  if (!impl_ || !impl_->soundInitialized) {
    throw std::logic_error(
        "cannot set the rolloff of an empty audio stream");
  }
  if (!std::isfinite(rolloff) || rolloff < 0.0f) {
    throw std::invalid_argument(
        "audio stream rolloff must be finite and non-negative");
  }
  ma_sound_set_rolloff(&impl_->sound, rolloff);
}

void AudioStream::setPosition(glm::vec3 position) {
  if (!impl_ || !impl_->soundInitialized) {
    throw std::logic_error("cannot position an empty audio stream");
  }
  if (!finiteVector(position)) {
    throw std::invalid_argument("audio source position must be finite");
  }
  ma_sound_set_position(&impl_->sound, position.x, position.y, position.z);
  setSpatialized(true);
}

}  // namespace wyrm::audio
