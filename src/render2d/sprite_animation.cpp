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

long double addRoundingError(long double previousError, double previousSum, double duration) {
  const double sum = previousSum + duration;
  if (!std::isfinite(sum)) {
    return 0.0L;
  }

  // Error-free TwoSum residual for the rounded double addition. Keeping this
  // bound separately also works where long double has no extra precision.
  const double virtualDuration = sum - previousSum;
  const double error =
      (previousSum - (sum - virtualDuration)) + (duration - virtualDuration);
  const long double result = previousError + std::abs(static_cast<long double>(error));
  return std::isfinite(result) ? result : 0.0L;
}

bool reachesBoundary(long double time, long double boundary, long double tolerance) {
  return time >= boundary || (tolerance > 0.0L && boundary - time <= tolerance);
}

}  // namespace

void SpriteClip::Timeline::reserve(std::size_t boundaryCount) {
  cumulative.reserve(boundaryCount);
  roundingErrors.reserve(boundaryCount);
}

void SpriteClip::Timeline::append(double frameDuration) {
  cumulative.push_back(cumulative.back() + frameDuration);
  roundingErrors.push_back(addRoundingError(
      roundingErrors.back(), static_cast<double>(cumulative[cumulative.size() - 2]), frameDuration));
  minimumDuration =
      minimumDuration == 0.0L ? static_cast<long double>(frameDuration)
                              : std::min(minimumDuration, static_cast<long double>(frameDuration));
}

long double SpriteClip::Timeline::duration() const noexcept { return cumulative.back(); }

long double SpriteClip::Timeline::tolerance(long double cycleCount) const noexcept {
  // Boundaries with no measured duration-sum loss get no slack. Otherwise the
  // factor of two covers rounding on both the boundary and update sides.
  const long double value = 2.0L * roundingErrors.back() * cycleCount;
  return std::isfinite(value) ? value : 0.0L;
}

std::size_t SpriteClip::Timeline::frameAt(long double& time,
                                          long double extraTolerance) const noexcept {
  const auto next = std::upper_bound(cumulative.begin() + 1, cumulative.end(), time);
  if (next == cumulative.end()) {
    return cumulative.size() - 2;
  }
  const auto boundaryIndex = static_cast<std::size_t>(next - cumulative.begin());
  const long double localTolerance = 2.0L * roundingErrors[boundaryIndex];
  if (reachesBoundary(time, *next, localTolerance + extraTolerance)) {
    if (time < *next) {
      time = *next;
    }
    return std::min(boundaryIndex, cumulative.size() - 2);
  }
  return boundaryIndex - 1;
}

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

  timeline_.reserve(frames_.size() + 1);
  for (std::size_t index = 0; index < frames_.size(); ++index) {
    validateFrame(frames_[index]);
    const double duration = frameDurations_[index];
    if (!std::isfinite(duration) || duration <= 0.0) {
      throw std::invalid_argument("sprite frame durations must be finite and positive");
    }
    timeline_.append(duration);
    if (!std::isfinite(timeline_.duration())) {
      throw std::invalid_argument("sprite clip duration is too large");
    }
  }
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
    pingPongTimeline_.reserve(frameCount * 2 - 1);
    for (std::size_t index = 0; index < frameCount; ++index) {
      pingPongFrames_.push_back(index);
      pingPongTimeline_.append(clip_.frameDurations_[index]);
    }
    for (std::size_t index = frameCount - 1; index > 1; --index) {
      const std::size_t frame = index - 1;
      pingPongFrames_.push_back(frame);
      pingPongTimeline_.append(clip_.frameDurations_[frame]);
    }
    if (!std::isfinite(pingPongTimeline_.duration())) {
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
    const long double duration = clip_.timeline_.duration();
    const long double elapsed = elapsedSeconds;
    const long double nextTime = time_ + elapsed;
    const long double remaining = duration - time_;
    if (elapsed >= remaining ||
        reachesBoundary(nextTime, duration, clip_.timeline_.tolerance())) {
      time_ = duration;
      frameIndex_ = clip_.frames_.size() - 1;
      finished_ = true;
      playing_ = false;
      return;
    }
    time_ = nextTime;
    frameIndex_ = clip_.timeline_.frameAt(time_);
    return;
  }

  if (clip_.frames_.size() == 1) {
    return;
  }
  const auto& timeline =
      mode_ == PlaybackMode::Loop ? clip_.timeline_ : pingPongTimeline_;
  const long double cycleDuration = timeline.duration();
  const long double remainder = std::fmod(static_cast<long double>(elapsedSeconds), cycleDuration);
  if (remainder == 0.0L) {
    return;
  }
  const long double quotient = static_cast<long double>(elapsedSeconds) / cycleDuration;
  const long double cycleCount =
      std::isfinite(quotient) ? std::max(1.0L, std::floor(quotient) + 1.0L) : 1.0L;
  // Reduction error accumulates with removed cycles; cap the slack to a few
  // double ULPs and less than a quarter of the shortest frame.
  const long double cycleTolerance = std::min(
      timeline.tolerance(cycleCount),
      std::min(4.0L * std::numeric_limits<double>::epsilon() * cycleDuration,
               timeline.minimumDuration * 0.25L));
  if (cycleDuration <= std::numeric_limits<long double>::max() * 0.5L) {
    time_ = std::fmod(time_ + remainder, cycleDuration);
  } else if (time_ >= cycleDuration - remainder) {
    time_ -= cycleDuration - remainder;
  } else {
    time_ += remainder;
  }
  if (reachesBoundary(time_, cycleDuration, cycleTolerance)) {
    time_ = 0.0L;
  }
  std::size_t cycleIndex = timeline.frameAt(time_, cycleTolerance);
  if (time_ >= cycleDuration) {
    time_ = 0.0L;
    cycleIndex = 0;
  }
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
