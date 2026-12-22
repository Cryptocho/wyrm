#include <wyrm/render2d/sprite_animation.hpp>

#include <algorithm>
#include <cmath>
#include <limits>
#include <stdexcept>
#include <utility>
#include <vector>

namespace wyrm::render2d {
namespace {

std::vector<double> repeatedDurations(std::size_t count, double duration) {
  return std::vector<double>(count, duration);
}

void validateFrame(const Rect& frame) {
  if (!std::isfinite(frame.x) || !std::isfinite(frame.y) || !std::isfinite(frame.width) ||
      !std::isfinite(frame.height) || frame.x < 0.0f || frame.y < 0.0f || frame.width <= 0.0f ||
      frame.height <= 0.0f) {
    throw std::invalid_argument("sprite frame must have finite non-negative coordinates and positive dimensions");
  }
}

std::vector<Rect> makeGridFrames(core::Extent2D sheetExtent, core::Extent2D frameExtent,
                                 std::span<const std::uint32_t> indices, bool allFrames) {
  if (sheetExtent.empty() || frameExtent.empty()) {
    throw std::invalid_argument("sprite sheet and frame extents must be positive");
  }

  const auto columns = sheetExtent.width / frameExtent.width;
  const auto rows = sheetExtent.height / frameExtent.height;
  if (columns == 0 || rows == 0) {
    throw std::invalid_argument("sprite frame must fit within the sheet");
  }
  const auto cellCount = static_cast<std::uint64_t>(columns) * rows;
  if (!allFrames && indices.empty()) {
    throw std::invalid_argument("sprite grid index sequence must not be empty");
  }
  if (allFrames &&
      cellCount > static_cast<std::uint64_t>(std::vector<Rect>().max_size())) {
    throw std::length_error("sprite grid contains too many frames");
  }

  std::vector<Rect> frames;
  if (allFrames) {
    frames.reserve(static_cast<std::size_t>(cellCount));
    for (std::uint32_t row = 0; row < rows; ++row) {
      for (std::uint32_t column = 0; column < columns; ++column) {
        frames.push_back({static_cast<float>(column * frameExtent.width),
                          static_cast<float>(row * frameExtent.height),
                          static_cast<float>(frameExtent.width),
                          static_cast<float>(frameExtent.height)});
      }
    }
    return frames;
  }

  frames.reserve(indices.size());
  for (const std::uint32_t index : indices) {
    if (index >= cellCount) {
      throw std::invalid_argument("sprite grid frame index lies outside the sheet");
    }
    const auto column = index % columns;
    const auto row = index / columns;
    frames.push_back({static_cast<float>(column * frameExtent.width),
                      static_cast<float>(row * frameExtent.height),
                      static_cast<float>(frameExtent.width),
                      static_cast<float>(frameExtent.height)});
  }
  return frames;
}

std::size_t frameAt(const std::vector<long double>& cumulative, long double time) {
  const auto next = std::upper_bound(cumulative.begin() + 1, cumulative.end(), time);
  return static_cast<std::size_t>(next - cumulative.begin() - 1);
}

}  // namespace

SpriteClip::SpriteClip(std::span<const Rect> frames, double frameDuration)
    : SpriteClip(frames, repeatedDurations(frames.size(), frameDuration)) {}

SpriteClip::SpriteClip(std::span<const Rect> frames, std::span<const double> frameDurations)
    : frames_(frames.begin(), frames.end()),
      frameDurations_(frameDurations.begin(), frameDurations.end()) {
  if (frames_.empty()) {
    throw std::invalid_argument("sprite clip must contain at least one frame");
  }
  if (frames_.size() != frameDurations_.size()) {
    throw std::invalid_argument("sprite clip must have one duration per frame");
  }

  cumulativeDurations_.reserve(frames_.size() + 1);
  cumulativeDurations_.push_back(0.0);
  for (std::size_t index = 0; index < frames_.size(); ++index) {
    validateFrame(frames_[index]);
    const double duration = frameDurations_[index];
    if (!std::isfinite(duration) || duration <= 0.0) {
      throw std::invalid_argument("sprite frame durations must be finite and positive");
    }
    const long double cumulative =
        cumulativeDurations_.back() + static_cast<long double>(duration);
    if (!std::isfinite(cumulative)) {
      throw std::invalid_argument("sprite clip duration is too large");
    }
    cumulativeDurations_.push_back(cumulative);
  }
  duration_ = cumulativeDurations_.back();
}

SpriteClip SpriteClip::grid(core::Extent2D sheetExtent, core::Extent2D frameExtent,
                            double frameDuration) {
  auto frames = makeGridFrames(sheetExtent, frameExtent, {}, true);
  return SpriteClip(frames, frameDuration);
}

SpriteClip SpriteClip::grid(core::Extent2D sheetExtent, core::Extent2D frameExtent,
                            std::span<const std::uint32_t> rowMajorIndices, double frameDuration) {
  auto frames = makeGridFrames(sheetExtent, frameExtent, rowMajorIndices, false);
  return SpriteClip(frames, frameDuration);
}

std::span<const Rect> SpriteClip::frames() const noexcept { return frames_; }

std::span<const double> SpriteClip::frameDurations() const noexcept { return frameDurations_; }

SpriteAnimation::SpriteAnimation(SpriteClip clip, PlaybackMode mode)
    : clip_(std::move(clip)), mode_(mode) {
  if (mode_ != PlaybackMode::Once && mode_ != PlaybackMode::Loop &&
      mode_ != PlaybackMode::PingPong) {
    throw std::invalid_argument("unknown sprite playback mode");
  }
  if (mode_ == PlaybackMode::PingPong && clip_.frames_.size() > 1) {
    const auto frameCount = clip_.frames_.size();
    if (frameCount > (std::numeric_limits<std::size_t>::max() / 2) + 1) {
      throw std::length_error("sprite clip is too large for ping-pong playback");
    }
    pingPongFrames_.reserve(frameCount * 2 - 2);
    pingPongCumulativeDurations_.reserve(frameCount * 2 - 1);
    pingPongCumulativeDurations_.push_back(0.0);
    for (std::size_t index = 0; index < frameCount; ++index) {
      pingPongFrames_.push_back(index);
      pingPongCumulativeDurations_.push_back(pingPongCumulativeDurations_.back() +
                                             clip_.frameDurations_[index]);
    }
    for (std::size_t index = frameCount - 1; index > 1; --index) {
      const std::size_t frame = index - 1;
      pingPongFrames_.push_back(frame);
      pingPongCumulativeDurations_.push_back(pingPongCumulativeDurations_.back() +
                                             clip_.frameDurations_[frame]);
    }
    if (!std::isfinite(pingPongCumulativeDurations_.back())) {
      throw std::invalid_argument("sprite ping-pong duration is too large");
    }
  }
}

void SpriteAnimation::update(double elapsedSeconds) {
  if (!std::isfinite(elapsedSeconds) || elapsedSeconds < 0.0) {
    throw std::invalid_argument("sprite animation update must be finite and non-negative");
  }
  if (!playing_ || finished_ || elapsedSeconds == 0.0) {
    return;
  }

  if (mode_ == PlaybackMode::Once) {
    const long double elapsed = elapsedSeconds;
    const long double remaining = clip_.duration_ - time_;
    if (elapsed >= remaining) {
      time_ = clip_.duration_;
      frameIndex_ = clip_.frames_.size() - 1;
      finished_ = true;
      playing_ = false;
      return;
    }
    time_ += elapsed;
    frameIndex_ = frameAt(clip_.cumulativeDurations_, time_);
    return;
  }

  if (clip_.frames_.size() == 1) {
    return;
  }
  const auto& cumulative = mode_ == PlaybackMode::Loop
                               ? clip_.cumulativeDurations_
                               : pingPongCumulativeDurations_;
  const long double cycleDuration = cumulative.back();
  const long double remainder = std::fmod(static_cast<long double>(elapsedSeconds), cycleDuration);
  if (remainder == 0.0L) {
    return;
  }
  if (cycleDuration <= std::numeric_limits<long double>::max() * 0.5L) {
    time_ = std::fmod(time_ + remainder, cycleDuration);
  } else if (time_ >= cycleDuration - remainder) {
    time_ -= cycleDuration - remainder;
  } else {
    time_ += remainder;
  }
  const std::size_t cycleIndex = frameAt(cumulative, time_);
  frameIndex_ = mode_ == PlaybackMode::Loop ? cycleIndex : pingPongFrames_[cycleIndex];
}

void SpriteAnimation::pause() noexcept {
  if (!finished_) {
    playing_ = false;
  }
}

void SpriteAnimation::resume() noexcept {
  if (!finished_) {
    playing_ = true;
  }
}

void SpriteAnimation::restart() noexcept {
  time_ = 0.0;
  frameIndex_ = 0;
  finished_ = false;
  playing_ = true;
}

std::size_t SpriteAnimation::frameIndex() const noexcept { return frameIndex_; }

const Rect& SpriteAnimation::currentFrame() const noexcept { return clip_.frames_[frameIndex_]; }

bool SpriteAnimation::isPlaying() const noexcept { return playing_; }

bool SpriteAnimation::isFinished() const noexcept { return finished_; }

}  // namespace wyrm::render2d
