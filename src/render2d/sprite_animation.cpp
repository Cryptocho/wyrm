#include <wyrm/render2d/sprite_animation.hpp>

#include <algorithm>
#include <cmath>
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

long double halfSpacing(double seconds) {
  return (seconds - std::nextafter(seconds, 0.0)) * 0.5L;
}

}  // namespace

void SpriteClip::Time::add(long double delta) noexcept {
  // Keep the low part of the sum even where long double is just double.
  const long double sum = seconds + delta;
  const long double error = std::abs(seconds) >= std::abs(delta)
                                ? (seconds - sum) + delta
                                : (delta - sum) + seconds;
  const long double low = correction + error;
  seconds = sum + low;
  correction = (sum - seconds) + low;
}

void SpriteClip::Time::append(double duration) noexcept {
  add(duration);
  uncertainty += halfSpacing(duration);
}

bool SpriteClip::Time::atBoundary(double minimumDuration) const noexcept {
  // Each input can be rounded by half a spacing. Require strict overlap
  // (adjacent doubles merely touch). Only bridge a shortfall: a positive
  // remainder belongs to the next frame, no matter how small.
  return seconds == 0.0L ||
         (seconds < 0.0L && uncertainty < minimumDuration * 0.5L && -seconds < uncertainty);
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

  minimumDuration_ = frameDurations_.front();
  for (std::size_t index = 0; index < frames_.size(); ++index) {
    validateFrame(frames_[index]);
    const double duration = frameDurations_[index];
    if (!std::isfinite(duration) || duration <= 0.0) {
      throw std::invalid_argument("sprite frame durations must be finite and positive");
    }
    minimumDuration_ = std::min(minimumDuration_, duration);
    duration_.append(duration);
    if (!std::isfinite(duration_.seconds)) {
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
    : clip_(std::move(clip)), mode_(mode), cycle_(clip_.duration_) {
  if (mode_ != PlaybackMode::Once && mode_ != PlaybackMode::Loop &&
      mode_ != PlaybackMode::PingPong) {
    throw std::invalid_argument("unknown sprite playback mode");
  }
  if (mode_ == PlaybackMode::PingPong) {
    for (std::size_t index = clip_.frames_.size() - 1; index > 1; --index) {
      cycle_.append(clip_.frameDurations_[index - 1]);
    }
    if (!std::isfinite(cycle_.seconds)) {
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

  if (mode_ != PlaybackMode::Once && clip_.frames_.size() == 1) {
    return;
  }

  SpriteClip::Time step{elapsedSeconds, 0.0L, halfSpacing(elapsedSeconds)};
  if (mode_ != PlaybackMode::Once && step.seconds >= cycle_.seconds) {
    // Binary division skips whole cycles without rounding the quotient or
    // dropping the cycle's low part. This takes one pass per quotient bit.
    const int shift = std::ilogb(step.seconds) - std::ilogb(cycle_.seconds);
    for (int bit = shift; bit >= 0; --bit) {
      const auto high = std::ldexp(cycle_.seconds, bit);
      const auto low = std::ldexp(cycle_.correction, bit);
      if (step.seconds < high || (step.seconds == high && step.correction < low)) {
        continue;
      }
      step.add(-high);
      step.add(-low);
      step.uncertainty += std::ldexp(cycle_.uncertainty, bit);
      if (step.seconds == 0.0L) {
        return;
      }
    }
  }

  // Track time relative to the current frame: its duration need not be
  // representable as an increment to the time since the clip started.
  auto pending = frameTime_;
  pending.add(step.correction);
  pending.uncertainty += step.uncertainty;
  long double elapsed = step.seconds;
  for (;;) {
    const double duration = clip_.frameDurations_[frameIndex_];
    auto remainder = pending;
    remainder.add(-duration);
    remainder.add(elapsed);
    remainder.uncertainty += halfSpacing(duration);

    if (remainder.atBoundary(clip_.minimumDuration_)) {
      advanceFrame();
      frameTime_ = {};
      return;
    }
    if (remainder.seconds < 0.0L) {
      pending.add(elapsed);
      frameTime_ = pending;
      return;
    }

    advanceFrame();
    if (finished_) {
      return;
    }
    pending = remainder;
    elapsed = 0.0L;
  }
}

void SpriteAnimation::advanceFrame() noexcept {
  if (mode_ == PlaybackMode::PingPong) {
    if (frameIndex_ == 0) {
      reversing_ = false;
    } else if (frameIndex_ == clip_.frames_.size() - 1) {
      reversing_ = true;
    }
    frameIndex_ = reversing_ ? frameIndex_ - 1 : frameIndex_ + 1;
  } else if (frameIndex_ + 1 < clip_.frames_.size()) {
    ++frameIndex_;
  } else if (mode_ == PlaybackMode::Once) {
    finished_ = true;
    playing_ = false;
  } else {
    frameIndex_ = 0;
  }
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
  frameTime_ = {};
  frameIndex_ = 0;
  reversing_ = false;
  finished_ = false;
  playing_ = true;
}

std::size_t SpriteAnimation::frameIndex() const noexcept { return frameIndex_; }

const Rect& SpriteAnimation::currentFrame() const noexcept { return clip_.frames_[frameIndex_]; }

bool SpriteAnimation::isPlaying() const noexcept { return playing_; }

bool SpriteAnimation::isFinished() const noexcept { return finished_; }

}  // namespace wyrm::render2d
